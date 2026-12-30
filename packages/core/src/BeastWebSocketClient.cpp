#include "BeastWebSocketClient.h"

#include <algorithm>
#include <boost/asio/bind_cancellation_slot.hpp>
#include <boost/asio/cancellation_signal.hpp>
#include <boost/asio/connect.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/ssl/host_name_verification.hpp>
#include <boost/asio/ssl/stream.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/beast/core/buffers_to_string.hpp>
#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/core/tcp_stream.hpp>
#include <boost/beast/websocket.hpp>
#include <boost/beast/websocket/ssl.hpp>
#include <cstddef>
#include <deque>
#include <folly/Uri.h>
#include <list>
#include <memory>
#include <mutex>
#include <openssl/ssl.h>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

namespace react_native_linux {

namespace ssl = boost::asio::ssl;
namespace websocket = boost::beast::websocket;

std::optional<WebSocketEndpoint> parseWebSocketUrl(const std::string& url) {
    if (std::ranges::any_of(url, [](unsigned char byte) { return byte <= 0x20 || byte == 0x7f; })) {
        return std::nullopt;
    }

    const auto uri = folly::Uri::tryFromString(url);
    if (!uri.hasValue()) {
        return std::nullopt;
    }

    auto hostname = uri->hostname();
    if (hostname.empty() || hostname.starts_with('.')) {
        return std::nullopt;
    }

    const bool secure = uri->scheme() == "wss" || uri->scheme() == "https";
    if (!secure && uri->scheme() != "ws" && uri->scheme() != "http") {
        return std::nullopt;
    }

    const bool namesPort = uri->port() != 0;
    const std::string port = namesPort ? std::to_string(uri->port()) : (secure ? "443" : "80");

    return WebSocketEndpoint{
        .hostname = std::move(hostname),
        .port = port,
        .hostHeader = namesPort ? uri->host() + ":" + port : uri->host(),
        .resource = (uri->path().empty() ? "/" : uri->path()) + (uri->query().empty() ? "" : "?" + uri->query()),
        .secure = secure,
    };
}

class BeastWebSocketClient::Connection final : public std::enable_shared_from_this<Connection> {
public:
    explicit Connection(std::chrono::milliseconds handshakeTimeout);
    Connection(const Connection&) = delete;
    Connection(Connection&&) = delete;
    Connection& operator=(const Connection&) = delete;
    Connection& operator=(Connection&&) = delete;
    ~Connection() = default;

    void setOnClosedCallback(OnClosedCallback&& callback) noexcept;
    void setOnMessageCallback(OnMessageCallback&& callback) noexcept;
    void connect(const std::string& url, OnConnectCallback&& onConnect);
    void close(const std::string& reason);
    void send(const std::string& message);
    void ping();
    static void closeAll(const std::string& reason);

private:
    class IoThreads;

    void run();
    void limitClose(std::chrono::milliseconds grace);
    void watchPeer();
    void prepareTls();
    bool beginClose();
    void onResolved(const boost::system::error_code& error,
                    const boost::asio::ip::tcp::resolver::results_type& results);
    void onConnected(const boost::system::error_code& error);
    void startWebSocketHandshake(const boost::system::error_code& error);
    void onHandshake(const boost::system::error_code& error);
    void readNext();
    void writeNext();
    void reportConnected();
    void reportFailed(const std::string& reason);
    void reportMessage(const std::string& message);
    void reportClosed(const std::string& reason);

    std::chrono::milliseconds handshakeTimeout_;
    std::recursive_mutex callbackMutex_;
    OnConnectCallback onConnect_;
    OnClosedCallback onClosed_;
    OnMessageCallback onMessage_;
    WebSocketEndpoint endpoint_;
    boost::asio::io_context ioContext_;
    boost::asio::ip::tcp::resolver resolver_{ioContext_};
    using PlainStream = boost::beast::websocket::stream<boost::beast::tcp_stream&>;
    using SecureStream = boost::beast::websocket::stream<boost::asio::ssl::stream<boost::beast::tcp_stream&>>;
    boost::beast::tcp_stream tcp_{ioContext_};
    boost::asio::steady_timer closeTimer_{ioContext_};
    boost::asio::cancellation_signal cancelRead_;
    boost::asio::cancellation_signal cancelClose_;
    boost::asio::cancellation_signal cancelWrite_;
    boost::asio::cancellation_signal cancelPing_;
    std::variant<PlainStream, SecureStream> stream_{std::in_place_type<PlainStream>, tcp_};
    boost::beast::flat_buffer readBuffer_;
    std::deque<std::string> pendingWrites_;
    bool isOpen_{false};
    bool isWriting_{false};
    bool isPinging_{false};
    bool isClosing_{false};
    bool hasReportedClose_{false};
};

/**
 * The I/O threads, each joined by the next connect after it finishes or at process exit. Constructed after OpenSSL, so
 * that its destructor runs before OpenSSL cleans up at exit.
 */
class BeastWebSocketClient::Connection::IoThreads final {
public:
    static IoThreads& instance() {
        static IoThreads threads;
        return threads;
    }

    IoThreads(const IoThreads&) = delete;
    IoThreads(IoThreads&&) = delete;
    IoThreads& operator=(const IoThreads&) = delete;
    IoThreads& operator=(IoThreads&&) = delete;

    ~IoThreads() {
        closeAll("the process is exiting");
        for (auto& ioThread : ioThreads_) {
            ioThread.thread.join();
        }
    }

    void start(const std::shared_ptr<Connection>& connection) {
        std::list<IoThread> started;
        auto& ioThread = started.emplace_back(IoThread{.connection = connection, .thread = {}});
        const std::scoped_lock lock{mutex_};
        joinFinished();
        ioThread.thread = std::thread([this, &ioThread]() {
            ioThread.connection->run();
            const auto finished = release(ioThread);
        });
        ioThreads_.splice(ioThreads_.end(), started);
    }

    void closeAll(const std::string& reason) {
        for (const auto& connection : liveConnections()) {
            connection->close(reason);
            connection->limitClose(kTeardownGrace);
        }
    }

private:
    /** Without a connection the thread has finished its work and is about to exit. */
    struct IoThread {
        std::shared_ptr<Connection> connection;
        std::thread thread;
    };

    IoThreads() { OPENSSL_init_ssl(0, nullptr); }

    std::shared_ptr<Connection> release(IoThread& ioThread) {
        const std::scoped_lock lock{mutex_};
        return std::exchange(ioThread.connection, nullptr);
    }

    void joinFinished() {
        ioThreads_.remove_if([](IoThread& ioThread) {
            if (ioThread.connection) {
                return false;
            }
            ioThread.thread.join();
            return true;
        });
    }

    std::vector<std::shared_ptr<Connection>> liveConnections() {
        std::vector<std::shared_ptr<Connection>> connections;
        const std::scoped_lock lock{mutex_};
        for (const auto& ioThread : ioThreads_) {
            if (ioThread.connection) {
                connections.push_back(ioThread.connection);
            }
        }
        return connections;
    }

    std::mutex mutex_;
    std::list<IoThread> ioThreads_;
};

BeastWebSocketClient::Connection::Connection(std::chrono::milliseconds handshakeTimeout)
    : handshakeTimeout_(handshakeTimeout), onClosed_([](const std::string&) {}), onMessage_([](const std::string&) {}) {
}

void BeastWebSocketClient::Connection::setOnClosedCallback(OnClosedCallback&& callback) noexcept {
    onClosed_ = std::move(callback);
}

void BeastWebSocketClient::Connection::setOnMessageCallback(OnMessageCallback&& callback) noexcept {
    onMessage_ = std::move(callback);
}

void BeastWebSocketClient::Connection::connect(const std::string& url, OnConnectCallback&& onConnect) {
    onConnect_ = std::move(onConnect);
    auto endpoint = parseWebSocketUrl(url);
    if (!endpoint) {
        reportFailed("Invalid WebSocket URL");
        return;
    }
    endpoint_ = std::move(*endpoint);
    IoThreads::instance().start(shared_from_this());
}

void BeastWebSocketClient::Connection::closeAll(const std::string& reason) { IoThreads::instance().closeAll(reason); }

void BeastWebSocketClient::Connection::run() {
    if (endpoint_.secure) {
        try {
            prepareTls();
        } catch (const std::exception& error) {
            stream_.emplace<PlainStream>(tcp_);
            reportFailed(error.what());
            return;
        }
    }

    resolver_.async_resolve(
        endpoint_.hostname, endpoint_.port,
        [this](const boost::system::error_code& error, const boost::asio::ip::tcp::resolver::results_type& results) {
            onResolved(error, results);
        });
    ioContext_.run();
    tcp_.close();

    // A buffered control frame can post a read that parks on Beast's write lock. Poll before
    // cancelling so that queued operations reach their locks, then drain their completions.
    // https://github.com/boostorg/beast/blob/boost-1.83.0/include/boost/beast/websocket/impl/read.hpp#L359-L372
    // https://github.com/boostorg/beast/blob/boost-1.83.0/include/boost/beast/websocket/impl/read.hpp#L629-L642
    ioContext_.restart();
    ioContext_.poll();
    while (!ioContext_.stopped()) {
        cancelPing_.emit(boost::asio::cancellation_type::terminal);
        cancelWrite_.emit(boost::asio::cancellation_type::terminal);
        cancelClose_.emit(boost::asio::cancellation_type::terminal);
        cancelRead_.emit(boost::asio::cancellation_type::terminal);
        ioContext_.poll();
    }

    pendingWrites_.clear();
    stream_.emplace<PlainStream>(tcp_);
}

namespace {

void requireSetting(long result, const char* message) {
    if (result != 1) {
        throw std::runtime_error(message);
    }
}

} // namespace

ssl::context makeWebSocketTlsContext() {
    // Asio's tls_client constructor overwrites OpenSSL's system minimum with TLS 1.0.
    // https://github.com/boostorg/asio/blob/boost-1.83.0/include/boost/asio/ssl/impl/context.ipp#L328-L332
    ssl::context context{SSL_CTX_new(TLS_client_method())};
    const auto minimum = std::max<long>(TLS1_2_VERSION, SSL_CTX_get_min_proto_version(context.native_handle()));
    requireSetting(SSL_CTX_set_min_proto_version(context.native_handle(), minimum), "Cannot set minimum TLS version");
    context.set_default_verify_paths();
    context.set_verify_mode(ssl::verify_peer);
    return context;
}

void BeastWebSocketClient::Connection::prepareTls() {
    auto context = makeWebSocketTlsContext();
    auto& tls = stream_.emplace<SecureStream>(tcp_, context).next_layer();
    tls.set_verify_callback(ssl::host_name_verification(endpoint_.hostname));

    // RFC 6066 §3 excludes literal IP addresses from the server_name extension.
    boost::system::error_code addressError;
    boost::asio::ip::make_address(endpoint_.hostname, addressError);
    if (addressError) {
        requireSetting(SSL_set_tlsext_host_name(tls.native_handle(), endpoint_.hostname.c_str()),
                       "Invalid TLS server name");
    }
}

// Beast can park close and read on each other's locks with no socket I/O left to abort. It also answers a malformed
// frame and then waits for the peer to drop TCP without completing the read or calling the control callback.
// https://github.com/boostorg/beast/blob/boost-1.83.0/include/boost/beast/websocket/impl/close.hpp#L143-L161
// https://github.com/boostorg/beast/blob/boost-1.83.0/include/boost/beast/websocket/impl/read.hpp#L628-L698
void BeastWebSocketClient::Connection::watchPeer() {
    closeTimer_.expires_after(handshakeTimeout_);
    closeTimer_.async_wait([this](const boost::system::error_code& error) {
        if (error) {
            return;
        }
        if (isOpen_ && std::visit([](const auto& stream) { return stream.is_open(); }, stream_)) {
            watchPeer();
            return;
        }
        isOpen_ = false;
        reportClosed("WebSocket close timed out");
        ioContext_.stop();
    });
}

bool BeastWebSocketClient::Connection::beginClose() {
    if (!isOpen_) {
        return false;
    }

    isOpen_ = false;
    watchPeer();
    return true;
}

void BeastWebSocketClient::Connection::close(const std::string& reason) {
    {
        const std::scoped_lock lock{callbackMutex_};
        reportClosed(reason);
        reportFailed("WebSocket closed");
    }

    boost::asio::post(ioContext_, [this]() {
        if (std::exchange(isClosing_, true)) {
            return;
        }
        resolver_.cancel();

        if (beginClose()) {
            writeNext();
        } else {
            tcp_.close();
        }
    });
}

void BeastWebSocketClient::Connection::limitClose(std::chrono::milliseconds grace) {
    boost::asio::post(ioContext_, [this, grace]() {
        handshakeTimeout_ = grace;
        if (closeTimer_.cancel() != 0) {
            watchPeer();
        }
    });
}

void BeastWebSocketClient::Connection::send(const std::string& message) {
    boost::asio::post(ioContext_, [this, message]() {
        if (!isClosing_) {
            pendingWrites_.push_back(message);
            writeNext();
        }
    });
}

void BeastWebSocketClient::Connection::ping() {
    boost::asio::post(ioContext_, [this]() {
        if (!isOpen_ || isPinging_) {
            return;
        }

        isPinging_ = true;
        auto onPing =
            boost::asio::bind_cancellation_slot(cancelPing_.slot(), [this](const auto&) { isPinging_ = false; });
        std::visit([&](auto& stream) { stream.async_ping({}, onPing); }, stream_);
    });
}

void BeastWebSocketClient::Connection::onResolved(const boost::system::error_code& error,
                                                  const boost::asio::ip::tcp::resolver::results_type& results) {
    if (isClosing_ || error) {
        reportFailed(isClosing_ ? "WebSocket closed" : error.message());
        return;
    }

    tcp_.expires_after(handshakeTimeout_);
    tcp_.async_connect(results, [this](const boost::system::error_code& connectError,
                                       const boost::asio::ip::tcp::endpoint&) { onConnected(connectError); });
}

void BeastWebSocketClient::Connection::onConnected(const boost::system::error_code& error) {
    if (error) {
        reportFailed(error.message());
        return;
    }

    if (auto* secure = std::get_if<SecureStream>(&stream_)) {
        secure->next_layer().async_handshake(ssl::stream_base::client, [this](const boost::system::error_code& result) {
            startWebSocketHandshake(result);
        });
        return;
    }
    startWebSocketHandshake({});
}

void BeastWebSocketClient::Connection::startWebSocketHandshake(const boost::system::error_code& error) {
    if (error) {
        reportFailed(error.message());
        return;
    }

    const auto onControl = [this](websocket::frame_type type, boost::beast::string_view) {
        if (type == websocket::frame_type::close) {
            beginClose();
        }
    };
    std::visit(
        [this, &onControl](auto& stream) {
            stream.control_callback(onControl);
            stream.async_handshake(endpoint_.hostHeader, endpoint_.resource,
                                   [this](const boost::system::error_code& result) { onHandshake(result); });
        },
        stream_);
}

void BeastWebSocketClient::Connection::onHandshake(const boost::system::error_code& error) {
    tcp_.expires_never();

    if (isClosing_ || error) {
        reportFailed(isClosing_ ? "WebSocket closed" : error.message());
        return;
    }

    isOpen_ = true;
    watchPeer();
    reportConnected();
    readNext();
    writeNext();
}

void BeastWebSocketClient::Connection::readNext() {
    auto onRead = [this](const boost::system::error_code& error, std::size_t) {
        if (error) {
            closeTimer_.cancel();
            tcp_.close();
            isOpen_ = false;
            reportClosed(error.message());
            return;
        }

        reportMessage(boost::beast::buffers_to_string(readBuffer_.data()));
        readBuffer_.consume(readBuffer_.size());
        readNext();
    };
    std::visit(
        [&](auto& stream) {
            stream.async_read(readBuffer_, boost::asio::bind_cancellation_slot(cancelRead_.slot(), onRead));
        },
        stream_);
}

void BeastWebSocketClient::Connection::writeNext() {
    if (isWriting_ || (!isOpen_ && !isClosing_)) {
        return;
    }
    if (pendingWrites_.empty()) {
        if (isClosing_) {
            auto onClose =
                boost::asio::bind_cancellation_slot(cancelClose_.slot(), [this](const auto&) { tcp_.close(); });
            std::visit([&](auto& stream) { stream.async_close(websocket::close_code::normal, onClose); }, stream_);
        }
        return;
    }

    isWriting_ = true;
    const auto onWrite = [this](const boost::system::error_code&, std::size_t) {
        pendingWrites_.pop_front();
        isWriting_ = false;
        writeNext();
    };
    std::visit(
        [this, &onWrite](auto& stream) {
            stream.text(true);
            stream.async_write(boost::asio::buffer(pendingWrites_.front()),
                               boost::asio::bind_cancellation_slot(cancelWrite_.slot(), onWrite));
        },
        stream_);
}

void BeastWebSocketClient::Connection::reportConnected() {
    const std::scoped_lock lock{callbackMutex_};
    if (const auto onConnect = std::exchange(onConnect_, nullptr)) {
        onConnect(true, "Connected");
    }
}

void BeastWebSocketClient::Connection::reportFailed(const std::string& reason) {
    const std::scoped_lock lock{callbackMutex_};
    if (const auto onConnect = std::exchange(onConnect_, nullptr)) {
        onConnect(false, reason);
    }
}

void BeastWebSocketClient::Connection::reportMessage(const std::string& message) {
    const std::scoped_lock lock{callbackMutex_};
    if (!hasReportedClose_) {
        onMessage_(message);
    }
}

void BeastWebSocketClient::Connection::reportClosed(const std::string& reason) {
    const std::scoped_lock lock{callbackMutex_};
    if (!std::exchange(hasReportedClose_, true)) {
        onClosed_(reason);
    }
}

BeastWebSocketClient::BeastWebSocketClient(std::chrono::milliseconds handshakeTimeout)
    : connection_(std::make_shared<Connection>(handshakeTimeout)) {}

BeastWebSocketClient::~BeastWebSocketClient() { connection_->close("the WebSocket client was destroyed"); }

void BeastWebSocketClient::setOnClosedCallback(OnClosedCallback&& callback) noexcept {
    connection_->setOnClosedCallback(std::move(callback));
}

void BeastWebSocketClient::setOnMessageCallback(OnMessageCallback&& callback) noexcept {
    connection_->setOnMessageCallback(std::move(callback));
}

void BeastWebSocketClient::connect(const std::string& url, OnConnectCallback&& onConnect) {
    connection_->connect(url, std::move(onConnect));
}

void BeastWebSocketClient::closeAll(const std::string& reason) { Connection::closeAll(reason); }

void BeastWebSocketClient::close(const std::string& reason) { connection_->close(reason); }

void BeastWebSocketClient::send(const std::string& message) { connection_->send(message); }

void BeastWebSocketClient::ping() { connection_->ping(); }

} // namespace react_native_linux
