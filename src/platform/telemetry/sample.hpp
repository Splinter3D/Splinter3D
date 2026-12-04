#pragma once

#include "platform/benchmark/benchmark.hpp"

#include <chrono>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace platform::telemetry
{
    /**
     * @brief Sizes of what an operation worked on (e.g. {"triangles", 120000}),
     * so its cost can be compared between inputs. Keys: [a-z0-9_]{1,32}.
     */
    using Attributes = std::vector<std::pair<std::string, double>>;

    /** @brief One measured operation, as telemetry stores and sends it. */
    struct Sample
    {
        std::string                           operation; // e.g. "model.import": a code constant, never user data
        std::chrono::system_clock::time_point at;        // when it ended (sent to the hour)
        benchmark::Report                     report;
        Attributes                            attributes;
    };

    /**
     * @brief The sample as one entry of the wire format's "samples": durations
     * in ms, `at` as UTC "YYYY-MM-DDTHH:MM:SSZ", unset metrics and empty
     * attributes left out (gpu is not sent).
     */
    [[nodiscard]] nlohmann::json toJson(const Sample& sample);

    /**
     * @brief Collects the annotate() calls made on this thread while it is
     * alive; scopes nest, the innermost one collects. The Dispatcher opens one
     * per run, so code inside a run can describe its input. Not copyable or
     * movable: it is a stack frame.
     */
    class AnnotationScope
    {
      public:
        AnnotationScope();
        ~AnnotationScope();
        AnnotationScope(const AnnotationScope&)            = delete;
        AnnotationScope& operator=(const AnnotationScope&) = delete;
        AnnotationScope(AnnotationScope&&)                 = delete;
        AnnotationScope& operator=(AnnotationScope&&)      = delete;

        /** @brief What was annotated so far, in first-annotation order; clears it. */
        [[nodiscard]] Attributes take();

      private:
        friend void annotate(std::string_view key, double value) noexcept;

        Attributes       _attributes;
        AnnotationScope* _outer;
    };

    /**
     * @brief Records key = value in this thread's innermost AnnotationScope,
     * replacing an earlier value of key; does nothing outside any scope, or
     * when key is not [a-z0-9_]{1,32} (what the server accepts).
     */
    void annotate(std::string_view key, double value) noexcept;
} // namespace platform::telemetry
