#pragma once

#include <boost/asio/ssl/context.hpp>
#include <chrono>
#include <memory>
#include <optional>
#include <string>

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
    class Connection;

    std::unique_ptr<Connection> connection_;
};

} // namespace react_native_linux
