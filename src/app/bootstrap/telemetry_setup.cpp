#include "telemetry_setup.hpp"

#include "core/utils/user_dirs.hpp"
#include "platform/logger/logger.hpp"

#include <utility>

namespace app
{
    std::filesystem::path resolveTelemetryDirectory(const std::filesystem::path& fallback)
    {
        auto directory = core::utils::environmentPath("SPLINTER3D_TELEMETRY_DIR");
        return directory.empty() ? fallback : directory;
    }

    std::string resolveTelemetryEndpoint()
    {
        const auto url = core::utils::environmentPath("SPLINTER3D_TELEMETRY_URL");
        return url.empty() ? std::string(kTelemetryEndpoint) : url.string();
    }

    platform::settings::Subscription setUpTelemetry(platform::settings::SettingsRegistry& settings,
                                                    const TelemetrySetup&                 setup)
    {
        auto& telemetry = platform::telemetry::Telemetry::getInstance();
        if (setup.directory.empty())
        {
            platform::logger::clog("[telemetry] no per-user folder: telemetry unavailable");
            return {};
        }

        platform::telemetry::Config config;
        config.directory  = setup.directory;
        config.endpoint   = setup.endpoint;
        config.appVersion = setup.appVersion;
        config.channel    = setup.channel;
        config.sender     = setup.sender;
        telemetry.configure(std::move(config));

        using platform::settings::Kind;
        auto subscription = settings.add(
            {kTelemetrySetting, "settings.section.privacy", "settings.telemetry.enabled", "settings.telemetry.note", Kind::Toggle, "0", {}},
            [](const std::string& value) {
                platform::telemetry::Telemetry::getInstance().setEnabled(value == "1");
                platform::logger::clog("[telemetry] ", value == "1" ? "on" : "off");
            });
        telemetry.setEnabled(settings.isOn(kTelemetrySetting));
        platform::logger::clog("[telemetry] ", telemetry.enabled() ? "on" : "off (opt-in in Settings > Privacy)");
        return subscription;
    }
} // namespace app
