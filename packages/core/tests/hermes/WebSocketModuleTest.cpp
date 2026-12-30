#include "../LoopbackWebSocketServer.h"
#include "BeastWebSocketClient.h"
#include "ReactHost.h"

#include <ReactCommon/CallInvoker.h>
#include <chrono>
#include <cxxreact/JSBigString.h>
#include <future>
#include <gtest/gtest.h>
#include <hermes/hermes.h>
#include <jsi/jsi.h>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include <react/io/WebSocketModule.h>

// #79's WebSocket slice: the JS `WebSocket` reaches upstream's C++ WebSocket TurboModule, which runs over this
// platform's BeastWebSocketClient, against an echo server on loopback in this process. A bare script stands in for
// `WebSocket.js` the way networking.js stands in for XMLHttpRequest: it calls the module and listens on the device
// event emitter, which is all `WebSocket.js` does underneath.

namespace react_native_linux {
namespace {

constexpr std::chrono::milliseconds kQuiescenceBudget{5000};

// `afterOpen` decides what the open socket does next; every event is appended to `events`, and the interval only
// keeps the host from reaching quiescence while the socket is on the network, because a socket is not a timer.
std::string scriptConnectingTo(const std::string& url, const std::string& afterOpen) {
    return R"JAVASCRIPT(
const turboModuleProxy = globalThis.__turboModuleProxy;
const webSocket =
  typeof turboModuleProxy === 'function'
    ? turboModuleProxy('WebSocketModule')
    : globalThis.nativeModuleProxy.WebSocketModule;
const socketId = 7;
const keepAlive = setInterval(() => {}, 10);
const settle = () => clearInterval(keepAlive);

globalThis.events = [];
globalThis.__rctDeviceEventEmitter = {
  emit: (eventName, payload) => {
    if (eventName === 'websocketOpen') {
      events.push('open');
      )JAVASCRIPT" +
           afterOpen + R"JAVASCRIPT(
    } else if (eventName === 'websocketMessage') {
      events.push(`message ${payload.data}`);
      webSocket.close(1000, 'done', socketId);
    } else if (eventName === 'websocketClosed') {
      events.push('closed');
      settle();
    } else if (eventName === 'websocketFailed') {
      events.push('failed');
      settle();
    }
  },
};

webSocket.connect(')JAVASCRIPT" +
           url + R"JAVASCRIPT(', null, {}, socketId);
)JAVASCRIPT";
}

std::string recordedEvents(ReactHost& reactHost) {
    std::promise<std::string> events;

    reactHost.reactInstance().getBufferedRuntimeExecutor()([&events](facebook::jsi::Runtime& runtime) {
        const facebook::jsi::Object array = runtime.global().getPropertyAsObject(runtime, "events");
        const facebook::jsi::Function join = array.getPropertyAsFunction(runtime, "join");

        events.set_value(join.callWithThis(runtime, array, ",").getString(runtime).utf8(runtime));
    });

    return events.get_future().get();
}

std::string runScript(ReactHost& reactHost, const std::string& script) {
    reactHost.loadScript(std::make_unique<facebook::react::JSBigStdString>(script), "WebSocketModuleTest.js");

    EXPECT_TRUE(reactHost.runUntilQuiescent(kQuiescenceBudget)) << "the socket never settled";

    return recordedEvents(reactHost);
}

TEST(WebSocketModuleTest, AMessageSentOnOpenIsEchoedBackAndTheClientCloseReachesTheServer) {
    LoopbackWebSocketServer server;

    {
        ReactHost reactHost;

        EXPECT_EQ(runScript(reactHost, scriptConnectingTo(server.url(), "webSocket.send('hello', socketId);")),
                  "open,message hello,closed");
    }

    EXPECT_TRUE(server.sessionEnd().closedByCloseFrame);
}

TEST(WebSocketModuleTest, ARefusedConnectionFails) {
    ReactHost reactHost;

    EXPECT_EQ(runScript(reactHost, scriptConnectingTo(refusedWebSocketUrl(), "")), "failed");
}

TEST(WebSocketModuleTest, DestroyingTheHostWithASocketOpenClosesIt) {
    LoopbackWebSocketServer server;

    {
        ReactHost reactHost;

        EXPECT_EQ(runScript(reactHost, scriptConnectingTo(server.url(), "settle();")), "open");
    }

    EXPECT_TRUE(server.sessionEnd().closedByCloseFrame);
}

TEST(WebSocketModuleTest, AResponsiveCloseReportsOneCloseEventWithItsCodeAndReason) {
    LoopbackWebSocketServer server;
    ReactHost reactHost;

    EXPECT_EQ(runScript(reactHost, scriptConnectingTo(server.url(), R"JAVASCRIPT(
      const emit = __rctDeviceEventEmitter.emit;
      __rctDeviceEventEmitter.emit = (eventName, payload) => {
        emit(eventName, payload);
        if (eventName === 'websocketClosed') {
          events.push(JSON.stringify(payload));
        }
      };
      webSocket.close(1000, 'done', socketId);
      events.push('close returned');
    )JAVASCRIPT")),
              R"(open,close returned,closed,{"id":7,"code":0,"reason":"closed"})");

    EXPECT_TRUE(server.sessionEnd().closedByCloseFrame);
    reactHost.drainJavaScriptThread();
    EXPECT_EQ(recordedEvents(reactHost), R"(open,close returned,closed,{"id":7,"code":0,"reason":"closed"})");
}

/** #739: a reload destroys the host and builds the next one while the old sockets' peers have gone silent. */
TEST(WebSocketModuleTest, AReloadNeitherWaitsForSilentPeersNorHearsFromTheirSockets) {
    LoopbackWebSocketServer firstServer;
    LoopbackWebSocketServer secondServer;
    std::chrono::steady_clock::time_point destroyStarted;

    {
        ReactHost reactHost;
        const std::string stall = "webSocket.send('stall', socketId);"
                                  "if (payload.id === socketId) webSocket.connect('" +
                                  secondServer.url() +
                                  "', null, {}, 8); else { webSocket.send('stall', 8); settle(); }";
        EXPECT_EQ(runScript(reactHost, scriptConnectingTo(firstServer.url(), stall)), "open,open");
        destroyStarted = std::chrono::steady_clock::now();
    }
    EXPECT_LT(std::chrono::steady_clock::now() - destroyStarted, BeastWebSocketClient::kTeardownGrace);

    ReactHost reloaded;
    reloaded.loadScript(std::make_unique<facebook::react::JSBigStdString>(
                            "globalThis.events = [];"
                            "globalThis.__rctDeviceEventEmitter = {emit: eventName => events.push(eventName)};"),
                        "reloaded.js");
    EXPECT_FALSE(firstServer.sessionEnd().closedByCloseFrame);
    EXPECT_FALSE(secondServer.sessionEnd().closedByCloseFrame);
    reloaded.drainJavaScriptThread();
    EXPECT_EQ(recordedEvents(reloaded), "");
}

TEST(WebSocketModuleTest, DestroyingTheHostClosesEveryLiveConnection) {
    LoopbackWebSocketServer server;
    std::promise<void> opened;
    std::promise<void> closed;
    BeastWebSocketClient client;
    client.setOnClosedCallback([&closed](const std::string&) { closed.set_value(); });
    client.connect(server.url(), [&opened](bool, const std::string&) { opened.set_value(); });
    opened.get_future().get();

    { const ReactHost reactHost; }

    EXPECT_EQ(closed.get_future().wait_for(std::chrono::seconds{0}), std::future_status::ready);
    EXPECT_TRUE(server.sessionEnd().closedByCloseFrame);
}

/** Holds the thread that posts an event, and with it the callback's reference to the module, until released. */
class HeldCallInvoker final : public facebook::react::CallInvoker {
public:
    void invokeAsync(facebook::react::CallFunc&&) noexcept override {
        if (!std::exchange(hasEntered_, true)) {
            entered.set_value();
            release_.wait();
        }
    }

    void invokeSync(facebook::react::CallFunc&&) override {}

    std::promise<void> entered;
    std::promise<void> release;

private:
    bool hasEntered_{false};
    std::future<void> release_{release.get_future()};
};

/** #739: a callback owns its module while it runs, and the module owns a `jsi` value that must not outlive JavaScript.
 */
TEST(WebSocketModuleTest, ClosingEveryConnectionTakesTheModuleBackFromTheIoThread) {
    LoopbackWebSocketServer server;
    const auto runtime = facebook::hermes::makeHermesRuntime();
    const auto invoker = std::make_shared<HeldCallInvoker>();
    auto module = std::make_shared<facebook::react::WebSocketModule>(
        invoker, []() { return std::make_unique<BeastWebSocketClient>(); });
    module->connect(*runtime, server.url(), std::nullopt, facebook::jsi::Object(*runtime), 7);
    invoker->entered.get_future().get();
    ASSERT_EQ(module.use_count(), 2) << "the I/O thread holds the module during its callback";

    auto closing = std::async(std::launch::async, []() { BeastWebSocketClient::closeAll("teardown"); });
    EXPECT_EQ(closing.wait_for(std::chrono::milliseconds{50}), std::future_status::timeout);
    invoker->release.set_value();
    closing.get();

    EXPECT_EQ(module.use_count(), 1) << "releasing the module would destroy it on the I/O thread";
    module.reset();
    EXPECT_TRUE(server.sessionEnd().closedByCloseFrame);
}

} // namespace
} // namespace react_native_linux
