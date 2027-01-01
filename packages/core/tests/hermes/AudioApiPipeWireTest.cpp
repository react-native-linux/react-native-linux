#include "../ScopedEnvironment.h"
#include "AudioApiProbe.h"

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <iterator>
#include <memory>
#include <spawn.h>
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
    explicit Daemon(std::vector<std::string> command) {
        std::vector<char*> arguments;
        for (std::string& argument : command) {
            arguments.push_back(argument.data());
        }
        arguments.push_back(nullptr);

        posix_spawn_file_actions_t actions;
        ::posix_spawn_file_actions_init(&actions);
        ::posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
        EXPECT_EQ(::posix_spawnp(&process_, arguments[0], &actions, nullptr, arguments.data(), environ), 0);
        ::posix_spawn_file_actions_destroy(&actions);
    }

    Daemon(const Daemon&) = delete;
    Daemon(Daemon&&) = delete;
    Daemon& operator=(const Daemon&) = delete;
    Daemon& operator=(Daemon&&) = delete;

    ~Daemon() {
        if (process_ > 0) {
            ::kill(process_, SIGTERM);
            ::waitpid(process_, nullptr, 0);
        }
    }

private:
    pid_t process_{0};
};

/** A private PipeWire with WirePlumber, which quits without a session bus, and two sinks nobody hears. The application
 * gets no help after it started. */
class AudioApiPipeWireTest : public ::testing::Test {
protected:
    void SetUp() override {
        if (std::system("for tool in dbus-daemon pipewire wireplumber pw-record pw-cli pw-metadata; do "
                        "command -v $tool > /dev/null || exit 1; done") != 0) {
            GTEST_SKIP() << "dbus-daemon, pipewire, wireplumber and their tools are not installed";
        }
        std::string pattern = (std::filesystem::temp_directory_path() / "rnl-audio-XXXXXX").string();
        ASSERT_NE(::mkdtemp(pattern.data()), nullptr);
        directory_ = pattern;
        for (const char* name : {"XDG_RUNTIME_DIR", "PIPEWIRE_RUNTIME_DIR", "XDG_CONFIG_HOME", "XDG_STATE_HOME"}) {
            environment_.emplace_back(name, directory_.c_str());
        }
        for (const char* name : {"PIPEWIRE_REMOTE", "PIPEWIRE_CORE", "PIPEWIRE_CONFIG_DIR"}) {
            environment_.emplace_back(name, nullptr);
        }
        std::filesystem::create_directories(directory_ / "pipewire/pipewire.conf.d");
        std::ofstream(directory_ / "pipewire/pipewire.conf.d/sinks.conf")
            << "context.objects = [" << sink("one", 1000) << sink("two", 500) << "]\n";
        const std::string bus = "unix:path=" + (directory_ / "bus").string();
        environment_.emplace_back("DBUS_SESSION_BUS_ADDRESS", bus.c_str());
        bus_ = std::make_unique<Daemon>(std::vector<std::string>{"dbus-daemon", "--session", "--address=" + bus});
        ASSERT_TRUE(appears("bus"));
        host_ = std::make_unique<ReactHost>();
    }

    void TearDown() override {
        host_.reset();
        sessionManager_.reset();
        server_.reset();
        bus_.reset();
        if (!directory_.empty()) {
            std::filesystem::remove_all(directory_);
        }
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

    bool appears(const char* socket) {
        for (int attempt = 0; attempt < 500 && !std::filesystem::exists(directory_ / socket); ++attempt) {
            std::this_thread::sleep_for(10ms);
        }
        return std::filesystem::exists(directory_ / socket);
    }

    bool startServer() {
        server_ = std::make_unique<Daemon>(std::vector<std::string>{"pipewire"});
        return appears("pipewire-0");
    }

    void startSessionManager() { sessionManager_ = std::make_unique<Daemon>(std::vector<std::string>{"wireplumber"}); }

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

    std::string settle(const std::string& operation) {
        loadAudioProbe(*host_, "trace = undefined; report(async () => settled(context." + operation +
                                   "()).then(() => context.state));");
        return awaitGlobalString(*host_, "trace");
    }

    std::filesystem::path directory_;
    std::deque<ScopedEnvironment> environment_;
    std::unique_ptr<Daemon> bus_;
    std::unique_ptr<Daemon> server_;
    std::unique_ptr<Daemon> sessionManager_;
    std::unique_ptr<ReactHost> host_;
};

TEST_F(AudioApiPipeWireTest, RejectsWithoutAServer) {
    EXPECT_EQ(start(), "\"rejected: Failed to resume audio context.\"");
}

TEST_F(AudioApiPipeWireTest, FollowsTheDefaultSinkAndWaitsForANewOne) {
    ASSERT_TRUE(startServer());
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
    ASSERT_TRUE(startServer());
    startSessionManager();
    ASSERT_EQ(start(), "\"resumed\"");
    EXPECT_TRUE(hears("one"));

    stopServer();
    std::this_thread::sleep_for(3s);
    ASSERT_TRUE(startServer());
    std::this_thread::sleep_for(1500ms);
    startSessionManager();
    EXPECT_TRUE(hears("one"));
}

TEST_F(AudioApiPipeWireTest, ResumesAtOnceWhenTheServerWentWhileSuspended) {
    ASSERT_TRUE(startServer());
    startSessionManager();
    ASSERT_EQ(start(), "\"resumed\"");
    EXPECT_TRUE(hears("one"));
    ASSERT_EQ(settle("suspend"), "\"suspended\"");

    stopServer();
    ASSERT_TRUE(startServer());
    startSessionManager();
    EXPECT_EQ(settle("resume"), "\"running\"");
    EXPECT_TRUE(hears("one"));
}

TEST_F(AudioApiPipeWireTest, RejectsWithABrokenInstallationAndStartsOnceItWorks) {
    ASSERT_TRUE(startServer());
    startSessionManager();
    {
        const ScopedEnvironment noConfiguration("PIPEWIRE_CONFIG_DIR", (directory_ / "missing").c_str());
        EXPECT_EQ(start(), "\"rejected: Failed to resume audio context.\"");
    }
    EXPECT_EQ(settle("resume"), "\"running\"");
    EXPECT_TRUE(hears("one"));
}

TEST_F(AudioApiPipeWireTest, ClosesAndReloadsWhilePlaying) {
    ASSERT_TRUE(startServer());
    startSessionManager();
    ASSERT_EQ(start(), "\"resumed\"");
    EXPECT_TRUE(hears("one"));
    EXPECT_EQ(settle("close"), "\"closed\"");

    host_.reset();
    host_ = std::make_unique<ReactHost>();
    ASSERT_EQ(start(), "\"resumed\"");
    EXPECT_TRUE(hears("one"));
}

} // namespace
} // namespace react_native_linux
