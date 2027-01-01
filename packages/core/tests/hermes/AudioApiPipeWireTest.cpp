#include "AudioApiProbe.h"

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <iterator>
#include <memory>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace react_native_linux {
namespace {

using namespace std::chrono_literals;

/** A program of the test's own sound server, stopped with the object. */
class Daemon final {
public:
    explicit Daemon(const char* program, const char* argument = nullptr, const char* address = nullptr)
        : process_(::fork()) {
        if (process_ == 0) {
            std::freopen("/dev/null", "w", stderr);
            ::execlp(program, program, argument, address, nullptr);
            std::_Exit(127);
        }
    }

    Daemon(const Daemon&) = delete;
    Daemon(Daemon&&) = delete;
    Daemon& operator=(const Daemon&) = delete;
    Daemon& operator=(Daemon&&) = delete;

    ~Daemon() {
        ::kill(process_, SIGTERM);
        ::waitpid(process_, nullptr, 0);
    }

private:
    pid_t process_;
};

/** A private PipeWire with WirePlumber, which quits without a session bus, and two sinks nobody hears. The application
 * gets no help after it started. */
class AudioApiPipeWireTest : public ::testing::Test {
protected:
    void SetUp() override {
        if (std::system("command -v dbus-daemon pipewire wireplumber pw-record pw-cli > /dev/null") != 0) {
            GTEST_SKIP() << "dbus-daemon, pipewire, wireplumber and their tools are not installed";
        }
        std::string pattern = (std::filesystem::temp_directory_path() / "rnl-audio-XXXXXX").string();
        ASSERT_NE(::mkdtemp(pattern.data()), nullptr);
        directory_ = pattern;
        ::setenv("XDG_RUNTIME_DIR", directory_.c_str(), 1);
        ::setenv("XDG_CONFIG_HOME", directory_.c_str(), 1);
        ::setenv("XDG_STATE_HOME", directory_.c_str(), 1);
        std::filesystem::create_directories(directory_ / "pipewire/pipewire.conf.d");
        std::ofstream(directory_ / "pipewire/pipewire.conf.d/sinks.conf")
            << "context.objects = [" << sink("one", 1000) << sink("two", 500) << "]\n";
        const std::string bus = "unix:path=" + (directory_ / "bus").string();
        ::setenv("DBUS_SESSION_BUS_ADDRESS", bus.c_str(), 1);
        bus_ = std::make_unique<Daemon>("dbus-daemon", "--session", ("--address=" + bus).c_str());
        awaitSocket("bus");
        host_ = std::make_unique<ReactHost>();
    }

    void TearDown() override {
        host_.reset();
        sessionManager_.reset();
        server_.reset();
        bus_.reset();
        std::filesystem::remove_all(directory_);
    }

    static std::string sink(const std::string& name, int priority) {
        return "{ factory = adapter args = " + sinkProperties(name, priority) + " }\n";
    }

    static std::string sinkProperties(const std::string& name, int priority) {
        return "{ factory.name = support.null-audio-sink node.name = " + name +
               " media.class = Audio/Sink audio.position = [ FL FR ] object.linger = true priority.session = " +
               std::to_string(priority) + " }";
    }

    static void command(const std::string& line) { EXPECT_EQ(std::system((line + " > /dev/null").c_str()), 0) << line; }

    void awaitSocket(const char* name) {
        for (int attempt = 0; attempt < 500 && !std::filesystem::exists(directory_ / name); ++attempt) {
            std::this_thread::sleep_for(10ms);
        }
    }

    void startServer() {
        server_ = std::make_unique<Daemon>("pipewire");
        awaitSocket("pipewire-0");
    }

    void startSessionManager() { sessionManager_ = std::make_unique<Daemon>("wireplumber"); }

    void stopServer() {
        sessionManager_.reset();
        server_.reset();
    }

    /** What `name` plays, recorded for a moment, as the left channel. */
    std::vector<float> record(const std::string& name) {
        const std::string file = directory_ / "recording.wav";
        std::filesystem::remove(file);
        std::system(("timeout 1 pw-record --format f32 --rate 48000 --channels 2 -P '{ stream.capture.sink=true }' "
                     "--target " +
                     name + " " + file + " > /dev/null 2>&1")
                        .c_str());
        std::ifstream input(file, std::ios::binary);
        const std::string bytes{std::istreambuf_iterator<char>(input), {}};
        std::vector<float> samples(bytes.size() / sizeof(float));
        std::memcpy(samples.data(), bytes.data(), samples.size() * sizeof(float));
        return samples;
    }

    bool hears(const std::string& name) {
        for (int attempt = 0; attempt < 12; ++attempt) {
            const std::vector<float> samples = record(name);
            if (std::ranges::count(samples, 0.5F) > 4800) {
                return true;
            }
        }
        return false;
    }

    std::string start() {
        loadAudioProbe(*host_, R"JAVASCRIPT(
module.install();
globalThis.context = createAudioContext(48000);
constant(context, 0.5);
report(async () => settled(context.resume()).then((value) => value ?? 'resumed'));)JAVASCRIPT");
        return awaitGlobalString(*host_, "trace");
    }

    std::filesystem::path directory_;
    std::unique_ptr<Daemon> bus_;
    std::unique_ptr<Daemon> server_;
    std::unique_ptr<Daemon> sessionManager_;
    std::unique_ptr<ReactHost> host_;
};

TEST_F(AudioApiPipeWireTest, RejectsWithoutAServer) {
    EXPECT_EQ(start(), "\"rejected: Failed to resume audio context.\"");
}

TEST_F(AudioApiPipeWireTest, FollowsTheDefaultSinkAndWaitsForANewOne) {
    startServer();
    startSessionManager();
    ASSERT_EQ(start(), "\"resumed\"");
    EXPECT_TRUE(hears("one"));

    command("pw-metadata 0 default.configured.audio.sink '{ \"name\": \"two\" }' Spa:String:JSON");
    EXPECT_TRUE(hears("two"));

    command("pw-cli destroy one && pw-cli destroy two");
    std::this_thread::sleep_for(1500ms);
    command("pw-cli create-node adapter '" + sinkProperties("three", 1000) + "'");
    EXPECT_TRUE(hears("three"));
}

TEST_F(AudioApiPipeWireTest, ComesBackWithTheServerAndALateSessionManager) {
    startServer();
    startSessionManager();
    ASSERT_EQ(start(), "\"resumed\"");
    EXPECT_TRUE(hears("one"));

    stopServer();
    std::this_thread::sleep_for(3s);
    startServer();
    std::this_thread::sleep_for(1500ms);
    startSessionManager();
    EXPECT_TRUE(hears("one"));
}

} // namespace
} // namespace react_native_linux
