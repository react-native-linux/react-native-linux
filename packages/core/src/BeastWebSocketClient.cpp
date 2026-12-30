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
    void close(const std::string& reason, std::chrono::milliseconds grace);

    void close(const std::string& reason) { close(reason, handshakeTimeout_); }

    void send(const std::string& message);
    void ping();
    static void closeAll(const std::string& reason);
    static std::shared_ptr<Connection> lock(const std::weak_ptr<Connection>& connection);

private:
    class IoThreads;

    void run();
    void prepareTls();
    void beginClose();
    void shortenCloseDeadline(std::chrono::milliseconds grace);
    void onResolved(const boost::system::error_code& error,
                    const boost::asio::ip::tcp::resolver::results_type& results);
    void onConnected(const boost::system::error_code& error);
    void startWebSocketHandshake(const boost::system::error_code& error);
    void onHandshake(const boost::system::error_code& error);
    void readNext();
    void writeNext();
    void reportConnect(bool isConnected, const std::string& message);
    void reportMessage(const std::string& message);
    void reportClosed(const std::string& reason);

    const std::chrono::milliseconds handshakeTimeout_;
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
        auto& ioThread = started.emplace_back(IoThread{.connection = connection, .thread = {}, .isFinished = false});
        const std::scoped_lock lock{mutex_};
        joinFinished();
        ioThread.thread = std::thread([this, &ioThread]() {
            ioThread.connection->run();
            finish(ioThread);
        });
        ioThreads_.splice(ioThreads_.end(), started);
    }

    void closeAll(const std::string& reason) {
        for (const auto& connection : liveConnections()) {
            connection->close(reason, kTeardownGrace);
        }
    }

    /**
     * A failed `weak_ptr::lock` synchronizes with nothing. Taking the mutex `release` takes orders every callback of a
     * connection that has already ended before the caller goes on.
     */
    std::shared_ptr<Connection> lock(const std::weak_ptr<Connection>& connection) {
        const std::scoped_lock lock{mutex_};
        return connection.lock();
    }

private:
    struct IoThread {
        std::shared_ptr<Connection> connection;
        std::thread thread;
        bool isFinished{false};
    };

    IoThreads() { OPENSSL_init_ssl(0, nullptr); }

    /** Destroying a connection joins Asio's resolver thread, so the record is marked only afterwards. */
    void finish(IoThread& ioThread) {
        release(ioThread).reset();
        const std::scoped_lock lock{mutex_};
        ioThread.isFinished = true;
    }

    std::shared_ptr<Connection> release(IoThread& ioThread) {
        const std::scoped_lock lock{mutex_};
        return std::exchange(ioThread.connection, nullptr);
    }

    void joinFinished() {
        ioThreads_.remove_if([](IoThread& ioThread) {
            if (ioThread.isFinished) {
                ioThread.thread.join();
            }
            return ioThread.isFinished;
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
        reportConnect(false, "Invalid WebSocket URL");
        return;
    }
    endpoint_ = std::move(*endpoint);
    IoThreads::instance().start(shared_from_this());
}

void BeastWebSocketClient::Connection::closeAll(const std::string& reason) { IoThreads::instance().closeAll(reason); }

std::shared_ptr<BeastWebSocketClient::Connection>
BeastWebSocketClient::Connection::lock(const std::weak_ptr<Connection>& connection) {
    return IoThreads::instance().lock(connection);
}

void BeastWebSocketClient::Connection::run() {
    if (endpoint_.secure) {
        try {
            prepareTls();
        } catch (const std::exception& error) {
            stream_.emplace<PlainStream>(tcp_);
            reportConnect(false, error.what());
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
    closeTimer_.expires_at({});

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

// Beast can park close and read on each other's locks with no socket I/O left to abort.
// https://github.com/boostorg/beast/blob/boost-1.83.0/include/boost/beast/websocket/impl/close.hpp#L143-L161
void BeastWebSocketClient::Connection::beginClose() {
    if (!isOpen_) {
        return;
    }

    isOpen_ = false;
    closeTimer_.expires_at(std::chrono::steady_clock::time_point::max());
    shortenCloseDeadline(handshakeTimeout_);
}

/** Does nothing without a close under way: the timer's expiry is then in the past. */
void BeastWebSocketClient::Connection::shortenCloseDeadline(std::chrono::milliseconds grace) {
    const auto deadline = std::chrono::steady_clock::now() + grace;
    if (deadline >= closeTimer_.expiry()) {
        return;
    }

    closeTimer_.expires_at(deadline);
    closeTimer_.async_wait([this](const boost::system::error_code& error) {
        if (!error) {
            reportClosed("WebSocket close timed out");
            ioContext_.stop();
        }
    });
}

void BeastWebSocketClient::Connection::close(const std::string& reason, std::chrono::milliseconds grace) {
    {
        const std::scoped_lock lock{callbackMutex_};
        reportClosed(reason);
        reportConnect(false, "WebSocket closed");
    }

    boost::asio::post(ioContext_, [this, grace]() {
        if (!std::exchange(isClosing_, true)) {
            resolver_.cancel();
            // After a malformed frame Beast has left the open state and only waits for the peer to drop TCP.
            if (isOpen_ && std::visit([](const auto& stream) { return stream.is_open(); }, stream_)) {
                beginClose();
                writeNext();
            } else {
                tcp_.close();
            }
        }
        shortenCloseDeadline(grace);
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
        reportConnect(false, isClosing_ ? "WebSocket closed" : error.message());
        return;
    }

    tcp_.expires_after(handshakeTimeout_);
    tcp_.async_connect(results, [this](const boost::system::error_code& connectError,
                                       const boost::asio::ip::tcp::endpoint&) { onConnected(connectError); });
}

void BeastWebSocketClient::Connection::onConnected(const boost::system::error_code& error) {
    if (error) {
        reportConnect(false, error.message());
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
        reportConnect(false, error.message());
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
        reportConnect(false, isClosing_ ? "WebSocket closed" : error.message());
        return;
    }

    isOpen_ = true;
    reportConnect(true, "Connected");
    readNext();
    writeNext();
}

void BeastWebSocketClient::Connection::readNext() {
    auto onRead = [this](const boost::system::error_code& error, std::size_t) {
        if (error) {
            closeTimer_.expires_at({});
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
    const auto onWrite = [this](const boost::system::error_code& error, std::size_t) {
        if (error) {
            pendingWrites_.clear();
            return;
        }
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

void BeastWebSocketClient::Connection::reportConnect(bool isConnected, const std::string& message) {
    const std::scoped_lock lock{callbackMutex_};
    hasReportedClose_ = hasReportedClose_ || !isConnected;
    if (const auto onConnect = std::exchange(onConnect_, nullptr)) {
        onConnect(isConnected, message);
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
    : unstarted_(std::make_shared<Connection>(handshakeTimeout)), connection_(unstarted_) {}

BeastWebSocketClient::~BeastWebSocketClient() { close("the WebSocket client was destroyed"); }

void BeastWebSocketClient::setOnClosedCallback(OnClosedCallback&& callback) noexcept {
    unstarted_->setOnClosedCallback(std::move(callback));
}

void BeastWebSocketClient::setOnMessageCallback(OnMessageCallback&& callback) noexcept {
    unstarted_->setOnMessageCallback(std::move(callback));
}

void BeastWebSocketClient::connect(const std::string& url, OnConnectCallback&& onConnect) {
    const auto connection = std::exchange(unstarted_, nullptr);
    connection->connect(url, std::move(onConnect));
}

void BeastWebSocketClient::closeAll(const std::string& reason) { Connection::closeAll(reason); }

void BeastWebSocketClient::close(const std::string& reason) {
    if (const auto connection = Connection::lock(connection_)) {
        connection->close(reason);
    }
}

void BeastWebSocketClient::send(const std::string& message) {
    if (const auto connection = Connection::lock(connection_)) {
        connection->send(message);
    }
}

void BeastWebSocketClient::ping() {
    if (const auto connection = Connection::lock(connection_)) {
        connection->ping();
    }
}

} // namespace react_native_linux
