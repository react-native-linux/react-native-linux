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
 * the end of an open connection reaches the closed callback once. A connect that fails reports only its failure.
 *
 * Threading contract: the owner sets callbacks before connecting, connects once, and calls every member from outside
 * the I/O thread, except that callbacks may call `send` and `ping`. This object is only a handle: from `connect` on,
 * the I/O thread owns the connection and frees it as soon as it ends; the handle holds it only for the length of a
 * call. `close` and the destructor, which closes, never wait for the peer or for a DNS lookup. `close` reports the
 * close, and the failure of a connect still in progress, on the caller's thread. The I/O thread then sends what was
 * queued and the close frame, and drops a peer that has not finished after `handshakeTimeout`.
 *
 * An open connection has no deadline, so a peer that vanishes without closing TCP is noticed only by the next `close`
 * or by the kernel. That includes a peer that goes silent after a malformed frame, which Beast answers by itself.
 *
 * One recursive lock per connection is held while a callback runs, so once `close` returns no callback is running or
 * will run. That makes two demands on callbacks. They may only post work, never wait for the thread that closes or own
 * a client; those `WebSocketModule` installs lock a weak reference and post through `CallInvoker::invokeAsync`. And
 * because such a callback briefly owns its module, the host calls `closeAll` before it releases its modules and
 * runtime; otherwise the I/O thread could be the one to destroy the module, after its runtime.
 *
 * At process exit a static destructor calls `closeAll` and joins every I/O thread before OpenSSL cleans up.
 * `kTeardownGrace` bounds that wait, except for a DNS lookup already in flight, which cannot be interrupted.
 */
class BeastWebSocketClient final : public facebook::react::IWebSocketClient {
public:
    static constexpr std::chrono::milliseconds kDefaultHandshakeTimeout{5000};

    /** How long the peers `closeAll` closes get to receive queued messages and to answer the close frame. */
    static constexpr std::chrono::milliseconds kTeardownGrace{1000};

    /** Closes every connection in the process, which hosts one `ReactHost` at a time. Never waits for a peer. */
    static void closeAll(const std::string& reason);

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

    std::shared_ptr<Connection> unstarted_;
    std::weak_ptr<Connection> connection_;
};

} // namespace react_native_linux
