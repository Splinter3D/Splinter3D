#include "platform/settings/settings_registry.hpp"
#include "platform/telemetry/telemetry.hpp"
#include "support/temp_dir.hpp"

#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <nlohmann/json.hpp>
#include <regex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace std::chrono_literals;
using platform::telemetry::Config;
using platform::telemetry::Telemetry;
using tests::support::TempDir;

namespace
{
    /** Captures what Telemetry sends; answers `ok`. */
    struct FakeServer
    {
        std::mutex                  mutex;
        std::vector<nlohmann::json> bodies;
        std::atomic<bool>           ok{true};

        platform::telemetry::Sender sender()
        {
            return [this](const std::string&, const std::string& body, const std::atomic<bool>&) {
                const std::lock_guard lock(mutex);
                bodies.push_back(nlohmann::json::parse(body));
                return ok.load() ? platform::telemetry::SendResult::Sent : platform::telemetry::SendResult::Retry;
            };
        }

        std::size_t sampleCount()
        {
            const std::lock_guard lock(mutex);
            std::size_t           count = 0;
            for (const auto& body : bodies)
                count += body.at("samples").size();
            return count;
        }
    };

    /** A fresh, configured (not enabled) Telemetry for each test; forgets it afterwards. */
    struct Fixture
    {
        TempDir    dir;
        FakeServer server;
        Telemetry& telemetry = Telemetry::getInstance();

        Fixture()
        {
            telemetry.reset();
            telemetry.configure(config("1.0.0"));
        }

        ~Fixture()
        {
            telemetry.reset();
        }

        Config config(std::string version, platform::telemetry::Sender sender = {})
        {
            Config config;
            config.directory        = dir.path();
            config.endpoint         = "http://telemetry.invalid/v1/reports";
            config.appVersion       = std::move(version);
            config.channel          = "dev";
            config.interval         = 1h;
            config.flushOnStart     = false;
            config.maxSamplesPerDay = 1'000'000; // tests that need the daily cap set it
            config.sender           = sender ? std::move(sender) : server.sender();
            return config;
        }

        [[nodiscard]] std::filesystem::path spool() const
        {
            return dir.path() / Telemetry::kSpoolFile;
        }

        static platform::benchmark::Report report(double ms = 1.0)
        {
            platform::benchmark::Report report;
            report.time = platform::benchmark::Duration{ms};
            return report;
        }
    };

    std::size_t lineCount(const std::filesystem::path& path)
    {
        std::ifstream file(path);
        std::size_t   count = 0;
        for (std::string line; std::getline(file, line);)
            count += !line.empty();
        return count;
    }
} // namespace

TEST_CASE("Telemetry: disabled by default, record writes nothing", "[platform][telemetry]")
{
    Fixture f;

    CHECK_FALSE(f.telemetry.enabled());
    f.telemetry.record("test.op", Fixture::report());

    CHECK_FALSE(std::filesystem::exists(f.spool()));
    CHECK(f.telemetry.flush());
    CHECK(f.server.bodies.empty());
}

TEST_CASE("Telemetry: nothing that identifies the install is stored or sent", "[platform][telemetry]")
{
    Fixture f;
    std::ofstream(f.dir.path() / "telemetry.id") << "8c0c6c1e-3b9e-4c55-9d7c-2f4a8f7e1b2a\n"; // left by an earlier build

    f.telemetry.setEnabled(true);
    f.telemetry.record("test.op", Fixture::report());
    CHECK(f.telemetry.flush());

    CHECK_FALSE(std::filesystem::exists(f.dir.path() / "telemetry.id")); // the old id is deleted
    REQUIRE(f.server.bodies.size() == 1);
    CHECK_FALSE(f.server.bodies.front().contains("install_id"));
    for (const auto& entry : std::filesystem::directory_iterator(f.dir.path()))
        CHECK(entry.path().filename() == Telemetry::kSpoolFile); // nothing else is kept
}

TEST_CASE("Telemetry: at most maxSamplesPerDay samples are recorded", "[platform][telemetry]")
{
    Fixture f;
    auto    config          = f.config("1.0.0");
    config.maxSamplesPerDay = 5;
    f.telemetry.configure(config);
    f.telemetry.setEnabled(true);

    for (int i = 0; i < 8; ++i)
        f.telemetry.record("test.op", Fixture::report());

    CHECK(lineCount(f.spool()) == 5); // one heavy user does not outweigh everyone else
}

TEST_CASE("Telemetry: record then flush sends the wire format", "[platform][telemetry]")
{
    Fixture f;
    f.telemetry.setEnabled(true);

    f.telemetry.record("test.op", Fixture::report(12.5), {{"triangles", 42.0}});
    CHECK(lineCount(f.spool()) == 1);
    CHECK(f.telemetry.flush());

    REQUIRE(f.server.bodies.size() == 1);
    const auto& body = f.server.bodies.front();
    CHECK(body.at("schema") == 1);
    CHECK_FALSE(body.contains("install_id"));
    CHECK(body.at("app") == nlohmann::json{{"version", "1.0.0"}, {"channel", "dev"}});
    CHECK_FALSE(body.at("machine").at("cpu_model").get<std::string>().empty());
    REQUIRE(body.at("samples").size() == 1);
    CHECK(body.at("samples")[0].at("operation") == "test.op");
    CHECK(body.at("samples")[0].at("wall_ms") == 12.5);
    CHECK(body.at("samples")[0].at("attributes").at("triangles") == 42.0);
    CHECK(lineCount(f.spool()) == 0);
}

TEST_CASE("Telemetry: a failed send keeps the spool for next time", "[platform][telemetry]")
{
    Fixture f;
    f.telemetry.setEnabled(true);
    f.telemetry.record("test.op", Fixture::report());

    f.server.ok = false;
    CHECK_FALSE(f.telemetry.flush());
    CHECK(lineCount(f.spool()) == 1);

    f.server.ok = true;
    CHECK(f.telemetry.flush());
    CHECK(f.server.bodies.size() == 2); // the failed attempt, then the successful one
    CHECK(lineCount(f.spool()) == 0);
}

TEST_CASE("Telemetry: samples are split by 500 and by app version", "[platform][telemetry]")
{
    Fixture f;
    f.telemetry.setEnabled(true);
    for (int i = 0; i < 1001; ++i)
        f.telemetry.record("test.op", Fixture::report());
    f.telemetry.configure(f.config("2.0.0"));
    f.telemetry.record("test.op", Fixture::report());

    CHECK(f.telemetry.flush());

    REQUIRE(f.server.bodies.size() == 4);
    std::vector<std::pair<std::string, std::size_t>> sent;
    for (const auto& body : f.server.bodies)
        sent.emplace_back(body.at("app").at("version").get<std::string>(), body.at("samples").size());
    CHECK(sent == std::vector<std::pair<std::string, std::size_t>>{
                      {"1.0.0", 500}, {"1.0.0", 500}, {"1.0.0", 1}, {"2.0.0", 1}});
}

TEST_CASE("Telemetry: corrupt spool lines are skipped", "[platform][telemetry]")
{
    Fixture f;
    f.telemetry.setEnabled(true);
    f.telemetry.record("first", Fixture::report());
    {
        std::ofstream spool(f.spool(), std::ios::app);
        spool << "{garbage\n";
        spool << R"({"app":{"version":"1.0.0"},"sample":{}})" << '\n'; // valid JSON, wrong shape
    }
    f.telemetry.record("second", Fixture::report());
    {
        std::ofstream spool(f.spool(), std::ios::app);
        spool << R"({"app":{"version":"1.0.0","channel":"dev"},"sample":{"operation":"tru)"; // killed mid-write
    }

    CHECK(f.telemetry.flush());

    REQUIRE(f.server.bodies.size() == 1);
    const auto& samples = f.server.bodies.front().at("samples");
    REQUIRE(samples.size() == 2);
    CHECK(samples[0].at("operation") == "first");
    CHECK(samples[1].at("operation") == "second");
}

TEST_CASE("Telemetry: the spool is capped, oldest samples dropped first", "[platform][telemetry]")
{
    Fixture f;
    f.telemetry.setEnabled(true);
    // Each line is ~100 bytes: well past kMaxSpoolBytes in total.
    int i = 0;
    for (; i < 20000; ++i)
        f.telemetry.record("op." + std::to_string(i), Fixture::report());
    const std::string newest = "op." + std::to_string(i - 1);

    CHECK(std::filesystem::file_size(f.spool()) <= Telemetry::kMaxSpoolBytes);
    std::ifstream     spool(f.spool());
    std::stringstream content;
    content << spool.rdbuf();
    CHECK(content.str().find("\"" + newest + "\"") != std::string::npos);
    CHECK(content.str().find("\"op.0\"") == std::string::npos);
}

TEST_CASE("Telemetry: disabling deletes unsent samples", "[platform][telemetry]")
{
    Fixture f;
    f.telemetry.setEnabled(true);
    f.telemetry.record("test.op", Fixture::report());

    f.telemetry.setEnabled(false);

    CHECK_FALSE(std::filesystem::exists(f.spool()));
    f.telemetry.record("test.op", Fixture::report());
    CHECK_FALSE(std::filesystem::exists(f.spool()));
}

TEST_CASE("Telemetry: disable during send drops the batch", "[platform][telemetry]")
{
    Fixture    f;
    Telemetry& telemetry = f.telemetry;
    f.telemetry.configure(f.config("1.0.0", [&telemetry](const std::string&, const std::string&, const std::atomic<bool>&) {
        std::thread([&telemetry] { telemetry.setEnabled(false); }).join(); // the user unticks it meanwhile
        return platform::telemetry::SendResult::Retry;
    }));
    f.telemetry.setEnabled(true);
    f.telemetry.record("test.op", Fixture::report());

    f.telemetry.flush();

    CHECK_FALSE(f.telemetry.enabled());
    CHECK_FALSE(std::filesystem::exists(f.spool()));
    CHECK_FALSE(std::filesystem::exists(f.dir.path() / Telemetry::kSendingFile));
}

TEST_CASE("Telemetry: shutdown respects its budget when the server hangs", "[platform][telemetry]")
{
    Fixture f;
    f.telemetry.configure(f.config("1.0.0", [](const std::string&, const std::string&, const std::atomic<bool>&) {
        std::this_thread::sleep_for(3s);
        return platform::telemetry::SendResult::Retry;
    }));
    f.telemetry.setEnabled(true);
    f.telemetry.record("test.op", Fixture::report());

    const auto start = std::chrono::steady_clock::now();
    f.telemetry.shutdown(200ms);
    // This server even ignores the abort: shutdown still returns after budget + grace.
    CHECK(std::chrono::steady_clock::now() - start < 200ms + Telemetry::kAbortGrace + 500ms);
    CHECK_FALSE(f.telemetry.enabled()); // nothing is recorded after shutdown
}

TEST_CASE("Telemetry: the background thread sends at start", "[platform][telemetry]")
{
    Fixture f;
    f.telemetry.setEnabled(true);
    f.telemetry.record("left.from.last.session", Fixture::report());
    f.telemetry.reset();

    Config config       = f.config("1.0.0");
    config.flushOnStart = true;
    f.telemetry.configure(std::move(config));
    f.telemetry.setEnabled(true);

    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (f.server.sampleCount() == 0 && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(10ms);
    CHECK(f.server.sampleCount() == 1);
}

TEST_CASE("Telemetry: record is thread-safe", "[platform][telemetry]")
{
    Fixture f;
    f.telemetry.setEnabled(true);

    std::vector<std::thread> threads;
    for (int t = 0; t < 8; ++t)
        threads.emplace_back([&] {
            for (int i = 0; i < 200; ++i)
                f.telemetry.record("test.op", Fixture::report());
        });
    for (auto& thread : threads)
        thread.join();

    CHECK(f.telemetry.flush());
    CHECK(f.server.sampleCount() == 1600);
}

TEST_CASE("Telemetry: enabling without configure does nothing", "[platform][telemetry]")
{
    Telemetry& telemetry = Telemetry::getInstance();
    telemetry.reset();

    telemetry.setEnabled(true);

    CHECK_FALSE(telemetry.enabled());
}

TEST_CASE("Telemetry: a slow server at exit keeps the spool", "[platform][telemetry]")
{
    Fixture f;
    f.telemetry.configure(
        f.config("1.0.0", [](const std::string&, const std::string&, const std::atomic<bool>& abort) {
            for (int i = 0; i < 40 && !abort; ++i) // answers after 400 ms unless aborted
                std::this_thread::sleep_for(10ms);
            return platform::telemetry::SendResult::Retry;
        }));
    f.telemetry.setEnabled(true);
    f.telemetry.record("test.op", Fixture::report());

    f.telemetry.shutdown(50ms);
    std::this_thread::sleep_for(1500ms); // whatever was still sending has finished by now

    CHECK(lineCount(f.spool()) == 1);
}

TEST_CASE("Telemetry: shutdown aborts a send still in flight", "[platform][telemetry]")
{
    Fixture           f;
    std::atomic<bool> sawAbort{false};
    std::atomic<bool> finished{false};
    f.telemetry.configure(f.config(
        "1.0.0", [&sawAbort, &finished](const std::string&, const std::string&, const std::atomic<bool>& abort) {
            for (int i = 0; i < 500 && !abort; ++i) // a server that never answers (5 s)
                std::this_thread::sleep_for(10ms);
            sawAbort = abort.load();
            finished = true;
            return platform::telemetry::SendResult::Retry;
        }));
    f.telemetry.setEnabled(true);
    f.telemetry.record("test.op", Fixture::report());

    const auto start = std::chrono::steady_clock::now();
    f.telemetry.shutdown(100ms);
    const auto took = std::chrono::steady_clock::now() - start;
    for (int i = 0; i < 500 && !finished; ++i)
        std::this_thread::sleep_for(10ms);

    CHECK(took < 100ms + Telemetry::kAbortGrace + 500ms);
    CHECK(finished);
    CHECK(sawAbort);
}

TEST_CASE("Telemetry: turning it off and on during a send drops the old batch", "[platform][telemetry]")
{
    Fixture          f;
    Telemetry&       telemetry = f.telemetry;
    std::atomic<int> calls{0};
    f.telemetry.configure(f.config(
        "1.0.0", [&telemetry, &calls](const std::string&, const std::string&, const std::atomic<bool>&) {
            if (calls++ == 0)
                std::thread([&telemetry] {
                    telemetry.setEnabled(false); // the user unticks the box...
                    telemetry.setEnabled(true);  // ...and ticks it again
                }).join();
            return platform::telemetry::SendResult::Retry;
        }));
    f.telemetry.setEnabled(true);
    for (int i = 0; i < 600; ++i) // two batches
        f.telemetry.record("test.op", Fixture::report());

    f.telemetry.flush();

    CHECK(calls == 1);                // the second batch of the old data is not sent
    CHECK(lineCount(f.spool()) == 0); // nor written back: turning it off deleted it
}

TEST_CASE("Telemetry: a rejected batch is dropped and the next ones are sent", "[platform][telemetry]")
{
    Fixture                  f;
    std::vector<std::string> versions;
    f.telemetry.configure(f.config("1.0.0", [&versions](const std::string&, const std::string& body,
                                                        const std::atomic<bool>&) {
        const std::string version = nlohmann::json::parse(body).at("app").at("version");
        versions.push_back(version);
        return version == "1.0.0" ? platform::telemetry::SendResult::Rejected
                                  : platform::telemetry::SendResult::Sent;
    }));
    f.telemetry.setEnabled(true);
    f.telemetry.record("test.op", Fixture::report());
    f.telemetry.configure(f.config("2.0.0", [&versions](const std::string&, const std::string& body,
                                                        const std::atomic<bool>&) {
        const std::string version = nlohmann::json::parse(body).at("app").at("version");
        versions.push_back(version);
        return version == "1.0.0" ? platform::telemetry::SendResult::Rejected
                                  : platform::telemetry::SendResult::Sent;
    }));
    f.telemetry.record("test.op", Fixture::report());

    CHECK(f.telemetry.flush());

    CHECK(versions == std::vector<std::string>{"1.0.0", "2.0.0"});
    CHECK(lineCount(f.spool()) == 0);
}

TEST_CASE("Telemetry: a line cut short by a crash does not swallow the next sample", "[platform][telemetry]")
{
    Fixture f;
    f.telemetry.setEnabled(true);
    {
        std::ofstream spool(f.spool(), std::ios::binary);
        spool << R"({"app":{"version":"1.0.0","chan)"; // the process died mid-write: no '\n'
    }
    f.telemetry.record("test.op", Fixture::report());

    CHECK(f.telemetry.flush());

    CHECK(f.server.sampleCount() == 1);
}

TEST_CASE("Telemetry: the spool is kept when the batch cannot be set aside", "[platform][telemetry]")
{
    Fixture f;
    f.telemetry.setEnabled(true);
    f.telemetry.record("test.op", Fixture::report());
    // Writing the sending file fails (as on a full disk): here it cannot be created at all.
    std::filesystem::create_directory(f.dir.path() / Telemetry::kSendingFile);

    CHECK_FALSE(f.telemetry.flush());

    CHECK(f.server.bodies.empty());
    CHECK(lineCount(f.spool()) == 1);
}

TEST_CASE("Telemetry: each sample carries its own id, kept when it is sent again", "[platform][telemetry]")
{
    Fixture f;
    f.telemetry.setEnabled(true);
    f.telemetry.record("test.op", Fixture::report());
    f.telemetry.record("test.op", Fixture::report());
    f.server.ok = false;
    CHECK_FALSE(f.telemetry.flush());
    f.server.ok = true;
    CHECK(f.telemetry.flush());

    REQUIRE(f.server.bodies.size() == 2);
    const auto& first  = f.server.bodies[0].at("samples");
    const auto& second = f.server.bodies[1].at("samples");
    REQUIRE(first.size() == 2);
    REQUIRE(second.size() == 2);
    const std::string a = first[0].at("id");
    const std::string b = first[1].at("id");
    CHECK(a.size() == 36);
    CHECK(a[14] == '4'); // UUID v4
    CHECK(a != b);
    CHECK(second[0].at("id") == a); // the server can tell a resend from a new sample
    CHECK(second[1].at("id") == b);
}

namespace
{
    /** Fixture plus a clean SettingsRegistry, for the opt-in toggle. */
    struct SettingsFixture : Fixture
    {
        platform::settings::SettingsRegistry& settings = platform::settings::SettingsRegistry::getInstance();

        SettingsFixture()
        {
            settings.clear();
        }

        ~SettingsFixture()
        {
            telemetry.reset(); // drops its subscription before the registry forgets it
            settings.clear();
        }
    };
} // namespace

TEST_CASE_METHOD(SettingsFixture, "Telemetry: an off-by-default toggle in the Privacy section", "[platform][telemetry]")
{
    telemetry.useSettings(settings);

    const auto* setting = settings.find(platform::telemetry::kEnabledSetting);
    REQUIRE(setting != nullptr);
    CHECK(setting->kind == platform::settings::Kind::Toggle);
    CHECK(setting->defaultValue == "0");
    CHECK(setting->section == "settings.section.privacy");
    CHECK(setting->label == "settings.telemetry.enabled");
    CHECK(setting->note == "settings.telemetry.note");
    CHECK_FALSE(telemetry.enabled());
}

TEST_CASE_METHOD(SettingsFixture, "Telemetry: the toggle turns it on and off", "[platform][telemetry]")
{
    telemetry.useSettings(settings);

    settings.set(platform::telemetry::kEnabledSetting, "1");
    CHECK(telemetry.enabled());
    telemetry.record("test.op", report());
    CHECK(std::filesystem::exists(spool()));

    settings.set(platform::telemetry::kEnabledSetting, "0");
    CHECK_FALSE(telemetry.enabled());
    CHECK_FALSE(std::filesystem::exists(spool()));
}

TEST_CASE_METHOD(SettingsFixture, "Telemetry: a saved opt-in is honoured at startup", "[platform][telemetry]")
{
    const auto file = dir.path() / "settings.cfg";
    std::ofstream(file) << platform::telemetry::kEnabledSetting << " 1\n";
    settings.load(file);

    telemetry.useSettings(settings);

    CHECK(telemetry.enabled());
}

TEST_CASE_METHOD(SettingsFixture, "Telemetry: without a folder there is no toggle and nothing is recorded",
                 "[platform][telemetry]")
{
    telemetry.reset(); // not configured

    telemetry.useSettings(settings);

    CHECK(settings.find(platform::telemetry::kEnabledSetting) == nullptr);
    CHECK_FALSE(telemetry.enabled());
}
