#pragma once

#include "platform/telemetry/telemetry.hpp"
#include "support/temp_dir.hpp"

#include <atomic>
#include <chrono>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace tests::support
{
    /**
     * @brief Turns telemetry on for one test, with a sender that keeps what it
     * is given instead of sending it; resets telemetry when going out of scope.
     */
    class TelemetryCapture
    {
      public:
        TelemetryCapture()
        {
            platform::telemetry::Config config;
            config.directory    = _dir.path();
            config.endpoint     = "http://telemetry.invalid/v1/reports";
            config.appVersion   = "1.0.0";
            config.channel      = "dev";
            config.flushOnStart = false;
            config.interval     = std::chrono::hours(1);
            config.sender       = [this](const std::string&, const std::string& body, const std::atomic<bool>&) {
                _bodies.push_back(nlohmann::json::parse(body));
                return platform::telemetry::SendResult::Sent;
            };
            auto& telemetry = platform::telemetry::Telemetry::getInstance();
            telemetry.reset();
            telemetry.configure(std::move(config));
            telemetry.setEnabled(true);
        }

        ~TelemetryCapture()
        {
            platform::telemetry::Telemetry::getInstance().reset();
        }

        TelemetryCapture(const TelemetryCapture&)            = delete;
        TelemetryCapture& operator=(const TelemetryCapture&) = delete;
        TelemetryCapture(TelemetryCapture&&)                 = delete;
        TelemetryCapture& operator=(TelemetryCapture&&)      = delete;

        /** @brief Every sample recorded so far (sent now), in order. */
        std::vector<nlohmann::json> samples()
        {
            platform::telemetry::Telemetry::getInstance().flush();
            std::vector<nlohmann::json> all;
            for (const auto& body : _bodies)
                for (const auto& sample : body.at("samples"))
                    all.push_back(sample);
            return all;
        }

        /** @brief The samples of one operation, in order. */
        std::vector<nlohmann::json> samples(std::string_view operation)
        {
            std::vector<nlohmann::json> matching;
            for (auto& sample : samples())
                if (sample.at("operation").get<std::string>() == operation)
                    matching.push_back(std::move(sample));
            return matching;
        }

      private:
        TempDir                     _dir;
        std::vector<nlohmann::json> _bodies;
    };
} // namespace tests::support
