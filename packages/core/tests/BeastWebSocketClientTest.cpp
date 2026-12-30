#include "BeastWebSocketClient.h"

#include "LoopbackWebSocketServer.h"
#include "ScopedEnvironment.h"

#include <array>
#include <atomic>
#include <boost/asio/buffer.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/read.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/asio/write.hpp>
#include <boost/beast/websocket/ssl.hpp>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdlib>
#include <dlfcn.h>
#include <filesystem>
#include <future>
#include <gtest/gtest.h>
#include <iterator>
#include <memory>
#include <mutex>
#include <netdb.h>
#include <openssl/ssl.h>
#include <optional>
#include <poll.h>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

// #79: the WebSocket client behind upstream's WebSocketModule, against a server on loopback in this process.

namespace {

constexpr std::string_view kSlowHost = "rnl-slow-lookup.invalid";

/** While it lives, holds a lookup of `kSlowHost` until released, the way an unreachable name server would. */
struct SlowLookup {
    SlowLookup() { active = this; }

    SlowLookup(const SlowLookup&) = delete;
    SlowLookup(SlowLookup&&) = delete;
    SlowLookup& operator=(const SlowLookup&) = delete;
    SlowLookup& operator=(SlowLookup&&) = delete;

    ~SlowLookup() { active = nullptr; }

    static inline std::atomic<SlowLookup*> active{nullptr};
    std::promise<void> started;
    std::promise<void> released;
};

} // namespace

/** Shadows libc's lookup in this binary. */
extern "C" int getaddrinfo(const char* node, const char* service, const addrinfo* hints, addrinfo** results) {
    if (auto* lookup = SlowLookup::active.load(); lookup != nullptr && node != nullptr && node == kSlowHost) {
        lookup->started.set_value();
        lookup->released.get_future().wait_for(std::chrono::seconds{5});
        return EAI_NONAME;
    }
    static const auto libcLookup = reinterpret_cast<decltype(&getaddrinfo)>(dlsym(RTLD_NEXT, "getaddrinfo"));
    return libcLookup(node, service, hints, results);
}

namespace react_native_linux {
namespace {

namespace ssl = boost::asio::ssl;
namespace websocket = boost::beast::websocket;
using boost::asio::ip::tcp;
using namespace std::chrono_literals;

constexpr std::chrono::seconds kEventBudget{10};

/** What a client reported, in order. */
class EventLog final {
public:
    void add(std::string event) {
        {
            const std::scoped_lock lock{mutex_};
            events_.push_back(std::move(event));
        }
        changed_.notify_all();
    }

    std::vector<std::string> waitFor(std::size_t count, std::chrono::milliseconds budget = kEventBudget) {
        std::unique_lock lock{mutex_};

        changed_.wait_for(lock, budget, [this, count]() { return events_.size() >= count; });

        return events_;
    }

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    std::vector<std::string> events_;
};

void connectRecording(BeastWebSocketClient& client, EventLog& log, const std::string& url) {
    client.setOnMessageCallback([&log](const std::string& message) { log.add("message " + message); });
    client.setOnClosedCallback([&log](const std::string&) { log.add("closed"); });
    client.connect(url, [&log](bool connected, const std::string&) { log.add(connected ? "open" : "failed"); });
}

using Events = std::vector<std::string>;

constexpr const char* kThreads = "/proc/self/task";
constexpr const char* kDescriptors = "/proc/self/fd";

std::ptrdiff_t countEntries(const char* directory) {
    return std::distance(std::filesystem::directory_iterator{directory}, std::filesystem::directory_iterator{});
}

/** Counted beside a second thread, because the first one makes ThreadSanitizer start its own, which never ends. */
std::ptrdiff_t countThreads() {
    return std::async(std::launch::async, []() { return countEntries(kThreads) - 1; }).get();
}

/** Whether the process gets back to `count` threads or descriptors, which a finished connection gives back. */
bool returnsTo(const char* directory, std::ptrdiff_t count, std::chrono::milliseconds budget = 2s) {
    const auto deadline = std::chrono::steady_clock::now() + budget;
    while (countEntries(directory) > count) {
        if (std::chrono::steady_clock::now() > deadline) {
            return false;
        }
        std::this_thread::sleep_for(5ms);
    }
    return true;
}

/** Sent from the open callback, both later messages reach the I/O thread while "early" is still being written. */
TEST(BeastWebSocketClientTest, MessagesSentBeforeTheOpenAndFromItsCallbackAreEchoedInOrder) {
    LoopbackWebSocketServer server;
    EventLog log;

    {
        BeastWebSocketClient client;

        client.send("early");
        client.setOnMessageCallback([&log](const std::string& message) { log.add("message " + message); });
        client.setOnClosedCallback([&log](const std::string&) { log.add("closed"); });
        client.connect(server.url(), [&client, &log](bool connected, const std::string&) {
            log.add(connected ? "open" : "failed");
            client.send("first");
            client.send("second");
        });

        EXPECT_EQ(log.waitFor(4), (Events{"open", "message early", "message first", "message second"}));

        client.close("done");
    }

    EXPECT_EQ(log.waitFor(5), (Events{"open", "message early", "message first", "message second", "closed"}));
    EXPECT_TRUE(server.sessionEnd().closedByCloseFrame);
}

TEST(BeastWebSocketClientTest, ACloseTheServerStartsIsReportedOnce) {
    LoopbackWebSocketServer server;
    EventLog log;

    {
        BeastWebSocketClient client;

        connectRecording(client, log, server.url());
        client.send(std::string{LoopbackWebSocketServer::kServerCloseRequest});

        EXPECT_EQ(log.waitFor(3), (Events{"open", "message close", "closed"}));
        EXPECT_TRUE(server.sessionEnd().closedByCloseFrame);
    }

    EXPECT_EQ(log.waitFor(3).size(), 3U) << "the destructor reported the close a second time";
}

TEST(BeastWebSocketClientTest, ACloseThePeerNeverAnswersReturnsWithinTheHandshakeTimeout) {
    LoopbackWebSocketServer server;
    EventLog log;
    BeastWebSocketClient client{200ms};

    connectRecording(client, log, server.url());

    ASSERT_EQ(log.waitFor(1).front(), "open");

    client.send(std::string{LoopbackWebSocketServer::kStallRequest});

    const auto closeStarted = std::chrono::steady_clock::now();

    client.close("done");

    EXPECT_LT(std::chrono::steady_clock::now() - closeStarted, 5s);
    EXPECT_FALSE(server.sessionEnd().closedByCloseFrame);
    EXPECT_EQ(log.waitFor(2), (Events{"open", "closed"}));
}

/** #739: `WebSocketModule` closes and then destroys a client on the JavaScript thread, whatever its peer does. */
TEST(BeastWebSocketClientTest, ClosingAndDestroyingAnOpenClientDoesNotWaitForASilentPeer) {
    LoopbackWebSocketServer server;
    EventLog log;
    std::chrono::steady_clock::time_point closeStarted;

    {
        BeastWebSocketClient client{1s};

        connectRecording(client, log, server.url());
        ASSERT_EQ(log.waitFor(1), Events{"open"});
        client.send(std::string{LoopbackWebSocketServer::kStallRequest});
        closeStarted = std::chrono::steady_clock::now();
        client.close("done");
    }

    EXPECT_LT(std::chrono::steady_clock::now() - closeStarted, 100ms);
    EXPECT_EQ(log.waitFor(2), (Events{"open", "closed"}));
    EXPECT_FALSE(server.sessionEnd().closedByCloseFrame);
    EXPECT_EQ(log.waitFor(2).size(), 2U) << "a callback ran after the client was destroyed";
}

TEST(BeastWebSocketClientTest, PingsBeforeOpenAreIgnoredAndSuccessivePingsReachThePeer) {
    LoopbackWebSocketServer server;
    EventLog log;

    {
        BeastWebSocketClient client;

        client.ping();
        connectRecording(client, log, server.url());

        ASSERT_EQ(log.waitFor(1), Events{"open"});

        client.ping();
        client.send("first");
        ASSERT_EQ(log.waitFor(2), (Events{"open", "message first"}));
        client.ping();
        client.send("second");
        EXPECT_EQ(log.waitFor(3), (Events{"open", "message first", "message second"}));
    }

    EXPECT_EQ(server.sessionEnd().pingCount, 2);
}

TEST(BeastWebSocketClientTest, DestroyingAnOpenClientClosesIt) {
    LoopbackWebSocketServer server;
    EventLog log;

    {
        BeastWebSocketClient client;

        connectRecording(client, log, server.url());

        ASSERT_EQ(log.waitFor(1).front(), "open");
    }

    EXPECT_TRUE(server.sessionEnd().closedByCloseFrame);
    EXPECT_EQ(log.waitFor(2), (Events{"open", "closed"}));
}

TEST(BeastWebSocketClientTest, AClientWithNoCallbacksRunsASessionToTheEnd) {
    LoopbackWebSocketServer server;
    BeastWebSocketClient client;

    client.connect(server.url(), nullptr);
    client.send(std::string{LoopbackWebSocketServer::kServerCloseRequest});

    EXPECT_TRUE(server.sessionEnd().closedByCloseFrame);
}

TEST(BeastWebSocketClientTest, ARefusedConnectionFails) {
    EventLog log;
    BeastWebSocketClient client;

    connectRecording(client, log, refusedWebSocketUrl());

    EXPECT_EQ(log.waitFor(1), (Events{"failed"}));
}

/** `WebSocketModule` keeps the client of a socket that failed, so the client must not keep the connection. */
TEST(BeastWebSocketClientTest, AFailedConnectionReleasesItsDescriptorsWhileTheClientLives) {
    const auto descriptors = countEntries(kDescriptors);
    EventLog log;
    BeastWebSocketClient client;

    connectRecording(client, log, refusedWebSocketUrl());

    EXPECT_EQ(log.waitFor(1), (Events{"failed"}));
    EXPECT_TRUE(returnsTo(kDescriptors, descriptors));
    client.send("late");
    client.ping();
    client.close("late");
    EXPECT_EQ(log.waitFor(1), (Events{"failed"}));
}

TEST(BeastWebSocketClientTest, AnInvalidUrlsCallbackMayDestroyTheClient) {
    auto client = std::make_unique<BeastWebSocketClient>();

    client->connect("ftp://127.0.0.1", [&client](bool, const std::string&) { client.reset(); });

    EXPECT_EQ(client, nullptr);
}

/** Neither `close` nor the join of finished threads in the next `connect` may wait for a lookup in flight. */
TEST(BeastWebSocketClientTest, ASlowLookupDelaysNeitherCloseNorTheNextConnect) {
    const auto threads = countThreads();
    const auto refusedUrl = refusedWebSocketUrl();
    SlowLookup lookup;
    EventLog slowLog;
    EventLog nextLog;
    auto slow = std::make_unique<BeastWebSocketClient>();
    BeastWebSocketClient next;
    connectRecording(*slow, slowLog, "ws://" + std::string{kSlowHost});
    lookup.started.get_future().get();

    const auto closeStarted = std::chrono::steady_clock::now();
    slow->close("unmounted");
    slow.reset();
    connectRecording(next, nextLog, refusedUrl);
    EXPECT_LT(std::chrono::steady_clock::now() - closeStarted, 100ms);

    EXPECT_EQ(nextLog.waitFor(1), Events{"failed"});
    EXPECT_EQ(slowLog.waitFor(2), (Events{"closed", "failed"}));
    lookup.released.set_value();
    EXPECT_TRUE(returnsTo(kThreads, threads));
}

TEST(BeastWebSocketClientTest, AnUnresolvableHostFails) {
    EventLog log;
    BeastWebSocketClient client;

    // RFC 6761 reserves `.invalid`: no resolver may answer for it.
    connectRecording(client, log, "ws://rnl-websocket-client-test.invalid/");

    EXPECT_EQ(log.waitFor(1), (Events{"failed"}));
}

TEST(BeastWebSocketClientTest, APeerThatDoesNotSpeakWebSocketFailsTheHandshake) {
    boost::asio::io_context ioContext;
    boost::asio::ip::tcp::acceptor acceptor{
        ioContext, boost::asio::ip::tcp::endpoint(boost::asio::ip::make_address("127.0.0.1"), 0)};
    std::thread peer([&acceptor, &ioContext]() {
        boost::asio::ip::tcp::socket socket{ioContext};

        acceptor.accept(socket);
    });
    EventLog log;
    BeastWebSocketClient client{200ms};

    connectRecording(client, log, "ws://127.0.0.1:" + std::to_string(acceptor.local_endpoint().port()));

    EXPECT_EQ(log.waitFor(1), (Events{"failed"}));

    peer.join();
}

/** Queued before the I/O thread exists, the close runs first once `connect` starts it, with the client not open. */
TEST(BeastWebSocketClientTest, ClosingBeforeConnectingStillReportsTheConnectsFailure) {
    EventLog log;
    BeastWebSocketClient client;

    client.close("closed first");
    connectRecording(client, log, refusedWebSocketUrl());

    EXPECT_EQ(log.waitFor(1), (Events{"failed"}));
}

TEST(BeastWebSocketClientTest, ClosingImmediatelyAfterConnectNeverOpensTheSocket) {
    boost::asio::io_context ioContext;
    tcp::acceptor listener{ioContext, {boost::asio::ip::address_v4::loopback(), 0}};
    EventLog log;
    BeastWebSocketClient client;

    connectRecording(client, log, "ws://localhost:" + std::to_string(listener.local_endpoint().port()));
    const auto closeStarted = std::chrono::steady_clock::now();
    client.close("unmounted");

    EXPECT_LT(std::chrono::steady_clock::now() - closeStarted, 2s);
    EXPECT_EQ(log.waitFor(2), (Events{"closed", "failed"}));
}

void acceptPeer(tcp::acceptor& acceptor, tcp::socket& peer) {
    pollfd listener{.fd = acceptor.native_handle(), .events = POLLIN, .revents = 0};
    ASSERT_EQ(::poll(&listener, 1, 5000), 1);
    acceptor.accept(peer);
}

void connectToPeer(BeastWebSocketClient& client, EventLog& log, tcp::socket& peer, const std::string& origin,
                   int receiveBufferSize = 0) {
    tcp::acceptor acceptor{peer.get_executor(), {boost::asio::ip::address_v4::loopback(), 0}};
    if (receiveBufferSize != 0) {
        acceptor.set_option(tcp::acceptor::receive_buffer_size{receiveBufferSize});
    }
    connectRecording(client, log, origin + ":" + std::to_string(acceptor.local_endpoint().port()));
    acceptPeer(acceptor, peer);
}

TEST(BeastWebSocketClientTest, PingsFromTheOpenCallbackDoNotBlockCloseAfterATcpDrop) {
    const auto threads = countThreads();
    boost::asio::io_context ioContext;
    tcp::acceptor acceptor{ioContext, {boost::asio::ip::address_v4::loopback(), 0}};
    EventLog log;
    BeastWebSocketClient client;
    websocket::stream<tcp::socket> peer{ioContext};
    auto& socket = peer.next_layer();
    client.setOnClosedCallback([&log](const std::string&) { log.add("closed"); });
    client.connect("ws://127.0.0.1:" + std::to_string(acceptor.local_endpoint().port()),
                   [&client, &log](bool connected, const std::string&) {
                       log.add(connected ? "open" : "failed");
                       for (int request = 0; request < 3; ++request) {
                           client.ping();
                       }
                   });
    ASSERT_NO_FATAL_FAILURE(acceptPeer(acceptor, socket));
    peer.accept();
    ASSERT_EQ(log.waitFor(1), Events{"open"});
    pollfd incoming{.fd = socket.native_handle(), .events = POLLIN, .revents = 0};
    ASSERT_EQ(::poll(&incoming, 1, 2000), 1);
    std::array<unsigned char, 6> ping{};
    boost::asio::read(socket, boost::asio::buffer(ping));
    EXPECT_EQ(ping.front(), 0x89);
    socket.close();
    EXPECT_EQ(log.waitFor(2, 2s), (Events{"open", "closed"}));

    client.close("done");
    EXPECT_TRUE(returnsTo(kThreads, threads));
    EXPECT_EQ(log.waitFor(2), (Events{"open", "closed"}));
}

/** Runs `close` once the client's write has filled the socket buffers, then expects the connection to end. */
void closeDuringStalledWrite(std::chrono::milliseconds timeout, auto close) {
    const auto threads = countThreads();
    boost::asio::io_context ioContext;
    EventLog log;
    BeastWebSocketClient client{timeout};
    websocket::stream<tcp::socket> peer{ioContext};
    auto& socket = peer.next_layer();
    ASSERT_NO_FATAL_FAILURE(connectToPeer(client, log, socket, "ws://127.0.0.1", 4096));
    peer.accept();
    ASSERT_EQ(log.waitFor(1), Events{"open"});

    client.send(std::string(8 * 1024 * 1024, 'x'));
    pollfd incoming{.fd = socket.native_handle(), .events = POLLIN, .revents = 0};
    ASSERT_EQ(::poll(&incoming, 1, 2000), 1);
    // Beast releases the write lock between fragments. Let the send buffer fill before requesting the lock.
    // https://github.com/boostorg/beast/blob/boost-1.83.0/include/boost/beast/websocket/impl/write.hpp#L440-L453
    const auto deadline = std::chrono::steady_clock::now() + 2s;
    std::size_t readable = 0;
    do {
        ASSERT_LT(std::chrono::steady_clock::now(), deadline);
        readable = socket.available();
        ASSERT_GT(readable, 0U);
        std::this_thread::sleep_for(50ms);
    } while (socket.available() > readable);

    client.ping();
    client.ping();
    close(client, peer);
    EXPECT_EQ(log.waitFor(2, 1s), (Events{"open", "closed"}));
    EXPECT_TRUE(returnsTo(kThreads, threads, 3s));
    EXPECT_EQ(log.waitFor(2), (Events{"open", "closed"}));
}

TEST(BeastWebSocketClientTest, OverlappingPingsBehindAStalledWriteDoNotBlockClose) {
    closeDuringStalledWrite(200ms, [](auto& client, auto&) { client.close("done"); });
}

TEST(BeastWebSocketClientTest, AHalfCloseDuringCloseAbortsAStalledWrite) {
    closeDuringStalledWrite(1min, [](auto& client, auto& peer) {
        client.close("done");
        boost::system::error_code error;
        peer.write(boost::asio::buffer(std::string{"late"}), error);
        EXPECT_FALSE(error);
        peer.next_layer().shutdown(tcp::socket::shutdown_send, error);
        EXPECT_FALSE(error);
    });
}

TEST(BeastWebSocketClientTest, ACloseFrameFromThePeerDoesNotExtendTheDeadlineOfACloseUnderWay) {
    closeDuringStalledWrite(1min, [](auto&, auto& peer) {
        BeastWebSocketClient::closeAll("teardown");
        constexpr std::array<unsigned char, 2> closeFrame{0x88, 0};
        boost::asio::write(peer.next_layer(), boost::asio::buffer(closeFrame));
    });
}

void closeDuringText(BeastWebSocketClient& client, EventLog& log, auto& transport, unsigned char payload,
                     std::ptrdiff_t threads) {
    ASSERT_EQ(log.waitFor(1), Events{"open"});
    // RFC 6455 §5.2: deliver "a" and the next text frame's header together so the read waits for its payload.
    constexpr std::array<unsigned char, 5> frames{0x81, 1, 'a', 0x81, 1};
    boost::asio::write(transport, boost::asio::buffer(frames));
    ASSERT_EQ(log.waitFor(2), (Events{"open", "message a"}));

    client.close("done");
    std::array<unsigned char, 8> closeFrame{};
    boost::asio::read(transport, boost::asio::buffer(closeFrame));
    EXPECT_EQ(closeFrame.front(), 0x88);
    EXPECT_EQ(log.waitFor(3), (Events{"open", "message a", "closed"}));
    boost::asio::write(transport, boost::asio::buffer(&payload, 1));

    EXPECT_TRUE(returnsTo(kThreads, threads));
    EXPECT_EQ(log.waitFor(3), (Events{"open", "message a", "closed"}));
}

void closeDuringPlainText(unsigned char payload) {
    const auto threads = countThreads();
    boost::asio::io_context ioContext;
    EventLog log;
    BeastWebSocketClient client{200ms};
    websocket::stream<tcp::socket> peer{ioContext};
    ASSERT_NO_FATAL_FAILURE(connectToPeer(client, log, peer.next_layer(), "ws://127.0.0.1"));
    peer.accept();
    closeDuringText(client, log, peer.next_layer(), payload, threads);
}

TEST(BeastWebSocketClientTest, ATextMessageCompletedAfterClosedIsNotDelivered) { closeDuringPlainText('b'); }

TEST(BeastWebSocketClientTest, InvalidTextDuringCloseCannotDeadlockTheReadAndClose) { closeDuringPlainText(0xff); }

class BeastWebSocketClientOpenTest : public testing::Test {
protected:
    void SetUp() override {
        ASSERT_NO_FATAL_FAILURE(connectToPeer(client_, log_, socket_, "ws://127.0.0.1"));
        peer_.accept();
        ASSERT_EQ(log_.waitFor(1), Events{"open"});
    }

    std::ptrdiff_t threads_{countThreads()};
    boost::asio::io_context ioContext_;
    EventLog log_;
    BeastWebSocketClient client_;
    websocket::stream<tcp::socket> peer_{ioContext_};
    tcp::socket& socket_{peer_.next_layer()};
};

TEST_F(BeastWebSocketClientOpenTest, DroppingTcpAfterTheCloseFrameDoesNotWaitForTheDeadline) {
    client_.close("done");
    pollfd incoming{.fd = socket_.native_handle(), .events = POLLIN, .revents = 0};
    EXPECT_EQ(::poll(&incoming, 1, 1000), 1);
    EXPECT_GT(socket_.available(), 0U);
    socket_.close();

    EXPECT_TRUE(returnsTo(kThreads, threads_));
    EXPECT_EQ(log_.waitFor(2), (Events{"open", "closed"}));
}

/** #739: Beast answers a malformed frame itself, then waits for the peer to drop TCP without telling its caller. */
TEST_F(BeastWebSocketClientOpenTest, ClosingAfterAMalformedFrameFromAPeerThatThenGoesSilentFinishesAtOnce) {
    // RFC 6455 §5.2 reserves opcode 3.
    constexpr std::array<unsigned char, 2> malformedFrame{0x83, 0};
    boost::asio::write(socket_, boost::asio::buffer(malformedFrame));
    std::array<unsigned char, 8> closeFrame{};
    boost::asio::read(socket_, boost::asio::buffer(closeFrame));
    EXPECT_EQ(closeFrame.front(), 0x88);
    client_.close("done");

    EXPECT_TRUE(returnsTo(kThreads, threads_));
    EXPECT_EQ(log_.waitFor(2), (Events{"open", "closed"}));
}

/** The first message fills the socket buffers, so the second and the close frame wait behind it with no owner left. */
TEST(BeastWebSocketClientTest, MessagesQueuedBeforeTheClientIsDestroyedReachAResponsivePeer) {
    boost::asio::io_context ioContext;
    EventLog log;
    auto client = std::make_unique<BeastWebSocketClient>();
    websocket::stream<tcp::socket> peer{ioContext};
    ASSERT_NO_FATAL_FAILURE(connectToPeer(*client, log, peer.next_layer(), "ws://127.0.0.1", 4096));
    peer.accept();
    ASSERT_EQ(log.waitFor(1), Events{"open"});

    const std::string large(8 * 1024 * 1024, 'x');
    client->send(large);
    client->send("last");
    client->close("done");
    client->send("sent after close");
    client.reset();

    boost::beast::flat_buffer buffer;
    peer.read(buffer);
    EXPECT_EQ(buffer.size(), large.size());
    buffer.clear();
    peer.read(buffer);
    EXPECT_EQ(boost::beast::buffers_to_string(buffer.data()), "last");
    boost::system::error_code error;
    peer.read(buffer, error);
    EXPECT_EQ(error, websocket::error::closed);
    EXPECT_EQ(peer.reason().code, websocket::close_code::normal);
    EXPECT_EQ(log.waitFor(2), (Events{"open", "closed"}));
}

TEST(BeastWebSocketClientTest, ClosingEveryConnectionReportsEachCloseOnce) {
    LoopbackWebSocketServer firstServer;
    LoopbackWebSocketServer secondServer;
    EventLog firstLog;
    EventLog secondLog;
    BeastWebSocketClient first;
    BeastWebSocketClient second;
    connectRecording(first, firstLog, firstServer.url());
    connectRecording(second, secondLog, secondServer.url());
    ASSERT_EQ(firstLog.waitFor(1), Events{"open"});
    ASSERT_EQ(secondLog.waitFor(1), Events{"open"});

    BeastWebSocketClient::closeAll("teardown");

    EXPECT_TRUE(firstServer.sessionEnd().closedByCloseFrame);
    EXPECT_TRUE(secondServer.sessionEnd().closedByCloseFrame);
    EXPECT_EQ(firstLog.waitFor(2), (Events{"open", "closed"}));
    EXPECT_EQ(secondLog.waitFor(2), (Events{"open", "closed"}));
}

/** The server is static so that exit joins its thread after the client's I/O thread has dropped the connection. */
[[noreturn]] void exitWithACloseInFlight() {
    static LoopbackWebSocketServer server;
    EventLog log;
    {
        BeastWebSocketClient client{1min};
        connectRecording(client, log, server.url());
        log.waitFor(1);
        client.send(std::string{LoopbackWebSocketServer::kStallRequest});
    }
    std::exit(EXIT_SUCCESS);
}

TEST(BeastWebSocketClientDeathTest, ProcessExitDoesNotWaitOutASilentPeer) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    const auto started = std::chrono::steady_clock::now();
    EXPECT_EXIT(exitWithACloseInFlight(), testing::ExitedWithCode(EXIT_SUCCESS), "");
    EXPECT_LT(std::chrono::steady_clock::now() - started, 30s);
}

/** #735: `WebSocketModule` closes and then destroys a client on the JavaScript thread, during a connect too. */
void closeDuringHandshake(const std::string& origin) {
    boost::asio::io_context ioContext;
    tcp::socket peer{ioContext};
    EventLog log;
    std::chrono::steady_clock::time_point closeStarted;

    {
        BeastWebSocketClient client;
        ASSERT_NO_FATAL_FAILURE(connectToPeer(client, log, peer, origin));
        std::array<char, 256> bytes{};
        ASSERT_GT(peer.read_some(boost::asio::buffer(bytes)), 0U);
        closeStarted = std::chrono::steady_clock::now();
        client.close("unmounted");
    }

    EXPECT_LT(std::chrono::steady_clock::now() - closeStarted, 1s);
    EXPECT_EQ(log.waitFor(2), (Events{"closed", "failed"}));
}

TEST(BeastWebSocketClientTest, ClosingAndDestroyingDuringTheHandshakeIsQuickAndFailsTheConnect) {
    closeDuringHandshake("ws://127.0.0.1");
}

TEST(BeastWebSocketClientTest, ClosingDuringTheTlsHandshakeCancelsTheConnect) {
    closeDuringHandshake("wss://127.0.0.1");
}

TEST(BeastWebSocketClientTest, APeerThatIgnoresTheClientHelloTimesOut) {
    boost::asio::io_context ioContext;
    tcp::socket peer{ioContext};
    EventLog log;
    BeastWebSocketClient client{200ms};

    ASSERT_NO_FATAL_FAILURE(connectToPeer(client, log, peer, "wss://127.0.0.1"));
    std::array<char, 256> bytes{};
    ASSERT_GT(peer.read_some(boost::asio::buffer(bytes)), 0U);
    EXPECT_EQ(log.waitFor(1, 2s), Events{"failed"});
}

TEST(BeastWebSocketClientTest, AnUnsupportedSchemeFailsWithoutDisclosingTheUrl) {
    EventLog log;
    BeastWebSocketClient client;

    client.connect("ftp://127.0.0.1:1/?token=private",
                   [&log](bool connected, const std::string& reason) { log.add(connected ? "open" : reason); });

    EXPECT_EQ(log.waitFor(1), Events{"Invalid WebSocket URL"});
}

TEST(BeastWebSocketClientTest, ClosingAClientThatNeverConnectedReportsTheCloseOnce) {
    EventLog log;
    BeastWebSocketClient client;

    client.setOnClosedCallback([&log](const std::string& reason) { log.add("closed " + reason); });
    client.close("never opened");
    client.close("again");

    EXPECT_EQ(log.waitFor(1), (Events{"closed never opened"}));
}

TEST(BeastWebSocketClientTest, AnEmptyHostIsInvalid) { EXPECT_FALSE(parseWebSocketUrl("ws:///path").has_value()); }

TEST(BeastWebSocketClientTest, APortAbove65535IsInvalid) { EXPECT_FALSE(parseWebSocketUrl("wss://localhost:65536")); }

TEST(BeastWebSocketClientTest, ALeadingDotCannotSelectAllSubdomains) {
    EXPECT_FALSE(parseWebSocketUrl("wss://.example.org/"));
    EXPECT_TRUE(parseWebSocketUrl("wss://example.org./"));
}

TEST(BeastWebSocketClientTest, SpacesAndControlCharactersMustBePercentEncoded) {
    EXPECT_FALSE(parseWebSocketUrl("wss://localhost/one two"));
    EXPECT_FALSE(parseWebSocketUrl("wss://localhost/?value=one\r\nX-Test: two"));
    EXPECT_FALSE(parseWebSocketUrl("ws://localhost/?value=one\n"));
    EXPECT_FALSE(parseWebSocketUrl("ws://localhost/?value=one\r"));
    EXPECT_FALSE(parseWebSocketUrl("ws://localhost/\x7f"));
    const auto endpoint = parseWebSocketUrl("wss://localhost/one%20two?value=one%0D%0Atwo");
    ASSERT_TRUE(endpoint.has_value());
    EXPECT_EQ(endpoint->resource, "/one%20two?value=one%0D%0Atwo");
}

TEST(BeastWebSocketClientTest, AUrlWithoutAPortResolvesPortEighty) {
    const std::optional<WebSocketEndpoint> endpoint = parseWebSocketUrl("ws://localhost");

    ASSERT_TRUE(endpoint.has_value());
    EXPECT_EQ(endpoint->hostname, "localhost");
    EXPECT_EQ(endpoint->port, "80");
    EXPECT_EQ(endpoint->hostHeader, "localhost");
    EXPECT_EQ(endpoint->resource, "/");
}

TEST(BeastWebSocketClientTest, AnExplicitPortPathAndQueryAreKept) {
    const std::optional<WebSocketEndpoint> endpoint = parseWebSocketUrl("ws://[::1]:8081/hot?bundleEntry=index");

    ASSERT_TRUE(endpoint.has_value());
    EXPECT_EQ(endpoint->hostname, "::1");
    EXPECT_EQ(endpoint->port, "8081");
    EXPECT_EQ(endpoint->hostHeader, "[::1]:8081");
    EXPECT_EQ(endpoint->resource, "/hot?bundleEntry=index");
}

TEST(BeastWebSocketClientTest, AnHttpUrlIsTheSameEndpointAsItsWsUrl) {
    const std::optional<WebSocketEndpoint> endpoint = parseWebSocketUrl("http://127.0.0.1:8081/hot");

    ASSERT_TRUE(endpoint.has_value());
    EXPECT_EQ(endpoint->port, "8081");
    EXPECT_EQ(endpoint->resource, "/hot");
}

TEST(BeastWebSocketClientTest, SecureWebSocketsAndHttpsDefaultToPort443) {
    for (const auto* url : {"wss://localhost/", "https://localhost/"}) {
        const auto endpoint = parseWebSocketUrl(url);
        ASSERT_TRUE(endpoint.has_value());
        EXPECT_EQ(endpoint->port, "443");
        EXPECT_EQ(endpoint->hostHeader, "localhost");
    }
    EXPECT_FALSE(parseWebSocketUrl("ftp://localhost/").has_value());
    EXPECT_FALSE(parseWebSocketUrl("not a url").has_value());
}

TEST(BeastWebSocketClientTest, AnOversizedServerNameFailsBeforeConnecting) {
    EventLog log;
    BeastWebSocketClient client;
    client.connect("wss://" + std::string(256, 'x'),
                   [&log](bool connected, const std::string& reason) { log.add(connected ? "open" : reason); });
    EXPECT_EQ(log.waitFor(1), Events{"Invalid TLS server name"});
}

class SecureWebSocketTest : public testing::Test {
protected:
    void SetUp() override {
        char directory[] = "/tmp/rnl-wss-XXXXXX";
        ASSERT_NE(mkdtemp(directory), nullptr);
        directory_ = directory;
        certificate_ = directory_ / "certificate.pem";
        const auto key = directory_ / "key.pem";
        const std::string command = "openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -noenc -days 1 "
                                    "-subj /CN=localhost -addext subjectAltName=DNS:localhost -keyout " +
                                    key.string() + " -out " + certificate_.string();
        ASSERT_EQ(std::system(command.c_str()), 0);
        context_.use_certificate_file(certificate_.string(), ssl::context::pem);
        context_.use_private_key_file(key.string(), ssl::context::pem);
        std::filesystem::remove(key);
        peer_.emplace(ioContext_, context_);
    }

    void TearDown() override { std::filesystem::remove_all(directory_); }

    void expectCertificateFailure(const std::string& host) {
        auto& socket = boost::beast::get_lowest_layer(*peer_);
        ASSERT_NO_FATAL_FAILURE(connectToPeer(client_, log_, socket, "wss://" + host));
        boost::system::error_code error;
        peer_->next_layer().handshake(ssl::stream_base::server, error);
        EXPECT_TRUE(error);
        EXPECT_EQ(log_.waitFor(1), Events{"failed"});

        pollfd connection{.fd = socket.native_handle(), .events = POLLRDHUP, .revents = 0};
        ASSERT_EQ(::poll(&connection, 1, 2000), 1);
        EXPECT_NE(connection.revents & POLLRDHUP, 0);
    }

    std::filesystem::path directory_;
    std::filesystem::path certificate_;
    boost::asio::io_context ioContext_;
    ssl::context context_{ssl::context::tls_server};
    std::optional<websocket::stream<ssl::stream<tcp::socket>>> peer_;
    EventLog log_;
    BeastWebSocketClient client_;
};

TEST_F(SecureWebSocketTest, TrustedHostReceivesSniExchangesMessagesAndClosesCleanly) {
    const ScopedEnvironment trust{"SSL_CERT_FILE", certificate_.c_str()};
    ASSERT_NO_FATAL_FAILURE(connectToPeer(client_, log_, boost::beast::get_lowest_layer(*peer_), "wss://localhost"));
    peer_->next_layer().handshake(ssl::stream_base::server);
    EXPECT_STREQ(SSL_get_servername(peer_->next_layer().native_handle(), TLSEXT_NAMETYPE_host_name), "localhost");
    peer_->accept();
    ASSERT_EQ(log_.waitFor(1), Events{"open"});
    client_.send("secure");
    boost::beast::flat_buffer buffer;
    peer_->read(buffer);
    EXPECT_EQ(boost::beast::buffers_to_string(buffer.data()), "secure");
    peer_->write(buffer.data());
    EXPECT_EQ(log_.waitFor(2), (Events{"open", "message secure"}));
    std::jthread closing([this]() { client_.close("done"); });
    boost::system::error_code error;
    peer_->read(buffer, error);
    EXPECT_EQ(error, websocket::error::closed);
    EXPECT_EQ(log_.waitFor(3), (Events{"open", "message secure", "closed"}));
}

TEST(BeastWebSocketClientTest, RequiresAtLeastTls12) {
    auto context = makeWebSocketTlsContext();
    EXPECT_GE(SSL_CTX_get_min_proto_version(context.native_handle()), TLS1_2_VERSION);
}

TEST_F(SecureWebSocketTest, RejectsAnUntrustedCertificate) { expectCertificateFailure("localhost"); }

TEST_F(SecureWebSocketTest, RejectsATrustedCertificateForAnotherHost) {
    const ScopedEnvironment trust{"SSL_CERT_FILE", certificate_.c_str()};
    expectCertificateFailure("127.0.0.1");
    EXPECT_EQ(SSL_get_servername(peer_->next_layer().native_handle(), TLSEXT_NAMETYPE_host_name), nullptr);
}

TEST_F(SecureWebSocketTest, InvalidTextDuringCloseCannotDeadlockTheReadAndClose) {
    const ScopedEnvironment trust{"SSL_CERT_FILE", certificate_.c_str()};
    const auto threads = countThreads();
    BeastWebSocketClient client{1s};
    ASSERT_NO_FATAL_FAILURE(connectToPeer(client, log_, boost::beast::get_lowest_layer(*peer_), "wss://localhost"));
    peer_->next_layer().handshake(ssl::stream_base::server);
    peer_->accept();
    closeDuringText(client, log_, peer_->next_layer(), 0xff, threads);
}

TEST_F(SecureWebSocketTest, AServerCloseWithoutTlsShutdownTimesOut) {
    const ScopedEnvironment trust{"SSL_CERT_FILE", certificate_.c_str()};
    BeastWebSocketClient client{1s};
    auto& socket = boost::beast::get_lowest_layer(*peer_);
    ASSERT_NO_FATAL_FAILURE(connectToPeer(client, log_, socket, "wss://localhost"));
    peer_->next_layer().handshake(ssl::stream_base::server);
    peer_->accept();
    ASSERT_EQ(log_.waitFor(1), Events{"open"});

    // RFC 6455 §5.5.1: send only the server close frame, without Beast's automatic TLS shutdown.
    constexpr std::array<unsigned char, 2> closeFrame{0x88, 0};
    boost::asio::write(peer_->next_layer(), boost::asio::buffer(closeFrame));
    EXPECT_EQ(log_.waitFor(2, 2s), (Events{"open", "closed"}));
    socket.close();
}

} // namespace
} // namespace react_native_linux
