#pragma once

#include "platform/settings/settings_registry.hpp"
#include "platform/telemetry/telemetry.hpp"

#include <filesystem>
#include <string>

namespace app
{
    /** @brief The opt-in toggle (Settings > Privacy); off by default. */
    inline constexpr const char* kTelemetrySetting = "telemetry.enabled";
    /** @brief Where reports go unless $SPLINTER3D_TELEMETRY_URL says otherwise. */
    inline constexpr const char* kTelemetryEndpoint = "https://telemetry.splinter3d.com/v1/reports";
    /** @brief What users are told about telemetry (linked from the setting's note). */
    inline constexpr const char* kTelemetryPrivacyUrl = "https://perf.splinter3d.com/privacy";

    struct TelemetrySetup
    {
        std::filesystem::path       directory; // empty: no per-user folder, telemetry unavailable
        std::string                 endpoint;
        std::string                 appVersion;
        std::string                 channel; // "release" or "dev"
        platform::telemetry::Sender sender;  // tests only; empty: HTTPS
    };

    /** @brief $SPLINTER3D_TELEMETRY_DIR if set (tests), else fallback. */
    [[nodiscard]] std::filesystem::path resolveTelemetryDirectory(const std::filesystem::path& fallback);
    /** @brief $SPLINTER3D_TELEMETRY_URL if set (a local server), else kTelemetryEndpoint. */
    [[nodiscard]] std::string resolveTelemetryEndpoint();

    /**
     * @brief Configures platform::telemetry::Telemetry, declares the
     * kTelemetrySetting toggle and makes Telemetry follow it, from its saved
     * value on. Keep the returned subscription for the app's lifetime. Without
     * a directory, declares nothing and leaves telemetry off.
     */
    [[nodiscard]] platform::settings::Subscription setUpTelemetry(platform::settings::SettingsRegistry& settings,
                                                                  const TelemetrySetup&                 setup);
} // namespace app
