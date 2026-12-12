#include "sample.hpp"

#include <algorithm>
#include <array>
#include <ctime>

namespace platform::telemetry
{
    namespace
    {
        thread_local AnnotationScope* t_innermost = nullptr;

        std::string utcTimestamp(std::chrono::system_clock::time_point time)
        {
            const std::time_t seconds = std::chrono::system_clock::to_time_t(time);
            std::tm           utc{};
#if defined(_WIN32)
            gmtime_s(&utc, &seconds);
#else
            gmtime_r(&seconds, &utc);
#endif
            std::array<char, 32> buffer{};
            const std::size_t    length = std::strftime(buffer.data(), buffer.size(), "%Y-%m-%dT%H:%M:%SZ", &utc);
            return {buffer.data(), length};
        }
    } // namespace

    nlohmann::json toJson(const Sample& sample)
    {
        const benchmark::Report& report = sample.report;

        // To the hour: enough to chart versions over time, and less to tell about when someone works.
        const auto     hour = std::chrono::floor<std::chrono::hours>(sample.at);
        nlohmann::json json{{"operation", sample.operation}, {"at", utcTimestamp(hour)}};
        const auto     put = [&](const char* key, const auto& value) {
            if (value)
            {
                if constexpr (std::is_same_v<std::decay_t<decltype(*value)>, benchmark::Duration>)
                    json[key] = value->count();
                else
                    json[key] = *value;
            }
        };
        put("wall_ms", report.time);
        put("cpu_ms", report.cpuTime);
        put("cores", report.cpuCores);
        put("ram_delta_bytes", report.ramBytes);
        put("longest_frame_ms", report.longestFrame);
        put("page_faults", report.pageFaults);
        put("minor_page_faults", report.minorPageFaults);
        put("major_page_faults", report.majorPageFaults);
        put("voluntary_ctx_switches", report.voluntaryContextSwitches);
        put("involuntary_ctx_switches", report.involuntaryContextSwitches);
        if (!sample.attributes.empty())
        {
            nlohmann::json attributes = nlohmann::json::object();
            for (const auto& [key, value] : sample.attributes)
                attributes[key] = value;
            json["attributes"] = std::move(attributes);
        }
        return json;
    }

    AnnotationScope::AnnotationScope()
        : _outer(t_innermost)
    {
        t_innermost = this;
    }

    AnnotationScope::~AnnotationScope()
    {
        t_innermost = _outer;
    }

    Attributes AnnotationScope::take()
    {
        return std::exchange(_attributes, {});
    }

    void annotate(std::string_view key, double value) noexcept
    {
        // The server refuses other keys, and a refused batch is dropped whole.
        const auto valid = [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; };
        if (key.empty() || key.size() > 32 || !std::ranges::all_of(key, valid))
            return;
        AnnotationScope* scope = t_innermost;
        if (scope == nullptr)
            return;
        try
        {
            auto&      attributes = scope->_attributes;
            const auto existing   = std::ranges::find_if(attributes,
                                                         [&](const auto& entry) { return entry.first == key; });
            if (existing != attributes.end())
                existing->second = value;
            else
                attributes.emplace_back(std::string(key), value);
        }
        catch (...) // NOLINT(bugprone-empty-catch): out of memory, see below
        {
            // Out of memory: the annotation is lost, the operation is not.
        }
    }
} // namespace platform::telemetry
