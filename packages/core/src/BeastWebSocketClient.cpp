#include "BeastWebSocketClient.h"

#include <algorithm>
#include <boost/asio/bind_cancellation_slot.hpp>
#include <boost/asio/connect.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/ssl/host_name_verification.hpp>
#include <boost/beast/core/buffers_to_string.hpp>
#include <boost/beast/websocket.hpp>
#include <boost/beast/websocket/ssl.hpp>
#include <cstddef>
#include <folly/Uri.h>
#include <openssl/ssl.h>
#include <stdexcept>
#include <string>
#include <utility>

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

BeastWebSocketClient::BeastWebSocketClient(std::chrono::milliseconds handshakeTimeout)
    : handshakeTimeout_(handshakeTimeout), onConnect_([](bool, const std::string&) {}),
      onClosed_([](const std::string&) {}), onMessage_([](const std::string&) {}) {}

BeastWebSocketClient::~BeastWebSocketClient() { close("the WebSocket client was destroyed"); }

void BeastWebSocketClient::setOnClosedCallback(OnClosedCallback&& callback) noexcept {
    onClosed_ = std::move(callback);
}

void BeastWebSocketClient::setOnMessageCallback(OnMessageCallback&& callback) noexcept {
    onMessage_ = std::move(callback);
}

void BeastWebSocketClient::connect(const std::string& url, OnConnectCallback&& onConnect) {
    if (onConnect) {
        onConnect_ = std::move(onConnect);
    }

    ioThread_ = std::thread([this, url]() {
        auto endpoint = parseWebSocketUrl(url);
        if (!endpoint) {
            onConnect_(false, "Invalid WebSocket URL");
            return;
        }
        endpoint_ = std::move(*endpoint);
        if (endpoint_.secure) {
            try {
                prepareTls();
            } catch (const std::exception& error) {
                stream_.emplace<PlainStream>(tcp_);
                onConnect_(false, error.what());
                return;
            }
        }

        resolver_.async_resolve(
            endpoint_.hostname, endpoint_.port,
            [this](const boost::system::error_code& error,
                   const boost::asio::ip::tcp::resolver::results_type& results) { onResolved(error, results); });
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
    });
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

void BeastWebSocketClient::prepareTls() {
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
bool BeastWebSocketClient::beginClose() {
    if (!isOpen_) {
        return false;
    }

    isOpen_ = false;
    closeTimer_.expires_after(handshakeTimeout_);
    closeTimer_.async_wait([this](const boost::system::error_code& error) {
        if (!error) {
            reportClosed("WebSocket close timed out");
            ioContext_.stop();
        }
    });
    return true;
}

void BeastWebSocketClient::close(const std::string& reason) {
    boost::asio::post(ioContext_, [this, reason]() {
        reportClosed(reason);
        resolver_.cancel();

        if (beginClose()) {
            auto onClose =
                boost::asio::bind_cancellation_slot(cancelClose_.slot(), [this](const auto&) { tcp_.close(); });
            std::visit([&](auto& stream) { stream.async_close(websocket::close_code::normal, onClose); }, stream_);
        } else {
            tcp_.close();
        }
    });

    if (ioThread_.joinable()) {
        ioThread_.join();
    }
    reportClosed(reason);
}

void BeastWebSocketClient::send(const std::string& message) {
    boost::asio::post(ioContext_, [this, message]() {
        pendingWrites_.push_back(message);
        writeNext();
    });
}

void BeastWebSocketClient::ping() {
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

void BeastWebSocketClient::onResolved(const boost::system::error_code& error,
                                      const boost::asio::ip::tcp::resolver::results_type& results) {
    if (hasReportedClose_ || error) {
        onConnect_(false, hasReportedClose_ ? "WebSocket closed" : error.message());
        return;
    }

    tcp_.expires_after(handshakeTimeout_);
    tcp_.async_connect(results, [this](const boost::system::error_code& connectError,
                                       const boost::asio::ip::tcp::endpoint&) { onConnected(connectError); });
}

void BeastWebSocketClient::onConnected(const boost::system::error_code& error) {
    if (error) {
        onConnect_(false, error.message());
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

void BeastWebSocketClient::startWebSocketHandshake(const boost::system::error_code& error) {
    if (error) {
        onConnect_(false, error.message());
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

void BeastWebSocketClient::onHandshake(const boost::system::error_code& error) {
    tcp_.expires_never();

    if (hasReportedClose_ || error) {
        onConnect_(false, hasReportedClose_ ? "WebSocket closed" : error.message());
        return;
    }

    isOpen_ = true;
    onConnect_(true, "Connected");
    readNext();
    writeNext();
}

void BeastWebSocketClient::readNext() {
    auto onRead = [this](const boost::system::error_code& error, std::size_t) {
        if (error) {
            closeTimer_.cancel();
            tcp_.close();
            isOpen_ = false;
            reportClosed(error.message());
            return;
        }

        if (!hasReportedClose_) {
            onMessage_(boost::beast::buffers_to_string(readBuffer_.data()));
        }
        readBuffer_.consume(readBuffer_.size());
        readNext();
    };
    std::visit(
        [&](auto& stream) {
            stream.async_read(readBuffer_, boost::asio::bind_cancellation_slot(cancelRead_.slot(), onRead));
        },
        stream_);
}

void BeastWebSocketClient::writeNext() {
    if (!isOpen_ || isWriting_ || pendingWrites_.empty()) {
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

void BeastWebSocketClient::reportClosed(const std::string& reason) {
    if (!std::exchange(hasReportedClose_, true)) {
        onClosed_(reason);
    }
}

} // namespace react_native_linux
