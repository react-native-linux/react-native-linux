#pragma once

#include <boost/asio/cancellation_signal.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ssl/stream.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/core/tcp_stream.hpp>
#include <boost/beast/websocket/stream.hpp>
#include <chrono>
#include <deque>
#include <optional>
#include <string>
#include <thread>
#include <variant>

#include <react/http/IWebSocketClient.h>

namespace react_native_linux {

/** Where a WebSocket URL points, split the way the resolver and the opening handshake each need it. */
struct WebSocketEndpoint {
    std::string hostname;
    std::string port;
    std::string hostHeader;
    std::string resource;
    bool secure;
};

/** HTTP(S) aliases WS(S) for Metro. Ports default to 80 and 443 respectively (RFC 6455 §3). */
std::optional<WebSocketEndpoint> parseWebSocketUrl(const std::string& url);

boost::asio::ssl::context makeWebSocketTlsContext();

/**
 * `ReactCxxPlatform`'s `IWebSocketClient` over Boost.Beast, which is what makes upstream's `WebSocketModule` — and
 * so the JavaScript `WebSocket` — work on this platform (#79).
 *
 * It replaces upstream's own cxx `WebSocketClient`, which this platform shipped first and which has three defects
 * a Metro HMR socket hits: a URL without a port resolves port 0, a close handshake the peer never answers blocks
 * the closing thread forever, and a close the server starts is logged rather than reported. Here the port
 * defaults to 80 or 443, one `handshakeTimeout` covers the TCP connection, TLS and WebSocket upgrade, and
 * every ending reaches the closed callback exactly once.
 *
 * Threading contract: the owner sets callbacks before connecting and closes from outside the I/O thread.
 * The I/O thread owns the socket and serializes open and close notifications. If it has already stopped,
 * the caller reports the close after joining. The destructor closes, so no callback runs after it returns.
 */
class BeastWebSocketClient final : public facebook::react::IWebSocketClient {
public:
    static constexpr std::chrono::milliseconds kDefaultHandshakeTimeout{5000};

    explicit BeastWebSocketClient(std::chrono::milliseconds handshakeTimeout = kDefaultHandshakeTimeout);
    BeastWebSocketClient(const BeastWebSocketClient&) = delete;
    BeastWebSocketClient(BeastWebSocketClient&&) = delete;
    BeastWebSocketClient& operator=(const BeastWebSocketClient&) = delete;
    BeastWebSocketClient& operator=(BeastWebSocketClient&&) = delete;
    ~BeastWebSocketClient() override;

    void setOnClosedCallback(OnClosedCallback&& callback) noexcept override;
    void setOnMessageCallback(OnMessageCallback&& callback) noexcept override;
    void connect(const std::string& url, OnConnectCallback&& onConnect = nullptr) override;
    void close(const std::string& reason) override;
    void send(const std::string& message) override;
    void ping() override;

private:
    void prepareTls();
    bool beginClose();
    void onResolved(const boost::system::error_code& error,
                    const boost::asio::ip::tcp::resolver::results_type& results);
    void onConnected(const boost::system::error_code& error);
    void startWebSocketHandshake(const boost::system::error_code& error);
    void onHandshake(const boost::system::error_code& error);
    void readNext();
    void writeNext();
    void reportClosed(const std::string& reason);

    std::chrono::milliseconds handshakeTimeout_;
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
    bool hasReportedClose_{false};
    std::thread ioThread_;
};

} // namespace react_native_linux
