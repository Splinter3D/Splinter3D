#include "app/bootstrap/telemetry_setup.hpp"
#include "platform/settings/settings_registry.hpp"
#include "platform/telemetry/telemetry.hpp"
#include "support/temp_dir.hpp"

#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

using platform::settings::Kind;
using platform::settings::SettingsRegistry;
using platform::telemetry::Telemetry;
using tests::support::TempDir;

namespace
{
    void setEnvironment(const char* name, const char* value)
    {
#if defined(_WIN32)
        _putenv_s(name, value != nullptr ? value : "");
#else
        if (value != nullptr)
            ::setenv(name, value, 1);
        else
            ::unsetenv(name);
#endif
    }

    struct Fixture
    {
        TempDir           dir;
        SettingsRegistry& settings  = SettingsRegistry::getInstance();
        Telemetry&        telemetry = Telemetry::getInstance();
        int               sends     = 0;

        Fixture()
        {
            settings.clear();
            telemetry.reset();
        }

        ~Fixture()
        {
            telemetry.reset();
            settings.clear();
            setEnvironment("SPLINTER3D_TELEMETRY_DIR", nullptr);
            setEnvironment("SPLINTER3D_TELEMETRY_URL", nullptr);
        }

        app::TelemetrySetup setup()
        {
            app::TelemetrySetup setup;
            setup.directory  = dir.path();
            setup.endpoint   = "http://telemetry.invalid/v1/reports";
            setup.appVersion = "1.0.0";
            setup.channel    = "dev";
            setup.sender     = [this](const std::string&, const std::string&, const std::atomic<bool>&) {
                ++sends;
                return platform::telemetry::SendResult::Sent;
            };
            return setup;
        }
    };
} // namespace

TEST_CASE_METHOD(Fixture, "Telemetry setup: an off-by-default toggle in the Privacy section", "[app][telemetry]")
{
    const auto subscription = app::setUpTelemetry(settings, setup());

    const auto* setting = settings.find(app::kTelemetrySetting);
    REQUIRE(setting != nullptr);
    CHECK(setting->kind == Kind::Toggle);
    CHECK(setting->defaultValue == "0");
    CHECK(setting->section == "settings.section.privacy");
    CHECK(setting->label == "settings.telemetry.enabled");
    CHECK(setting->note == "settings.telemetry.note");
    CHECK_FALSE(telemetry.enabled());
}

TEST_CASE_METHOD(Fixture, "Telemetry setup: the toggle turns telemetry on and off", "[app][telemetry]")
{
    const auto subscription = app::setUpTelemetry(settings, setup());

    settings.set(app::kTelemetrySetting, "1");
    CHECK(telemetry.enabled());
    telemetry.record("test.op", platform::benchmark::Report{});
    CHECK(std::filesystem::exists(dir.path() / Telemetry::kSpoolFile));

    settings.set(app::kTelemetrySetting, "0");
    CHECK_FALSE(telemetry.enabled());
    CHECK_FALSE(std::filesystem::exists(dir.path() / Telemetry::kSpoolFile));
}

TEST_CASE_METHOD(Fixture, "Telemetry setup: a saved opt-in is honoured at startup", "[app][telemetry]")
{
    const auto file = dir.path() / "settings.cfg";
    std::ofstream(file) << app::kTelemetrySetting << " 1\n";
    settings.load(file);

    const auto subscription = app::setUpTelemetry(settings, setup());

    CHECK(telemetry.enabled());
}

TEST_CASE_METHOD(Fixture, "Telemetry setup: without a folder there is no toggle and nothing is recorded",
                 "[app][telemetry]")
{
    auto noFolder = setup();
    noFolder.directory.clear();

    const auto subscription = app::setUpTelemetry(settings, noFolder);

    CHECK(settings.find(app::kTelemetrySetting) == nullptr);
    CHECK_FALSE(telemetry.enabled());
}

TEST_CASE_METHOD(Fixture, "Telemetry setup: environment overrides for the folder and the endpoint", "[app][telemetry]")
{
    CHECK(app::resolveTelemetryEndpoint() == app::kTelemetryEndpoint);
    CHECK(app::resolveTelemetryDirectory(dir.path()) == dir.path());

    setEnvironment("SPLINTER3D_TELEMETRY_URL", "http://127.0.0.1:8080/v1/reports");
    const auto other = dir.path() / "elsewhere";
    setEnvironment("SPLINTER3D_TELEMETRY_DIR", other.string().c_str());

    CHECK(app::resolveTelemetryEndpoint() == "http://127.0.0.1:8080/v1/reports");
    CHECK(app::resolveTelemetryDirectory(dir.path()) == other);
}

TEST_CASE("Telemetry setup: the default endpoint is the public server over HTTPS", "[app][telemetry]")
{
    CHECK(std::string(app::kTelemetryEndpoint) == "https://telemetry.splinter3d.com/v1/reports");
    CHECK(std::string(app::kTelemetryPrivacyUrl) == "https://perf.splinter3d.com/privacy");
}
