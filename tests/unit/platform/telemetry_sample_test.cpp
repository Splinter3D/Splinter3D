#include "platform/telemetry/sample.hpp"

#include <catch2/catch_test_macros.hpp>
#include <chrono>

using namespace std::chrono_literals;
using platform::telemetry::annotate;
using platform::telemetry::AnnotationScope;
using platform::telemetry::Attributes;
using platform::telemetry::Sample;

TEST_CASE("TelemetrySample: toJson writes the wire format, set fields only", "[platform][telemetry]")
{
    Sample sample;
    sample.operation         = "model.import";
    sample.at                = std::chrono::system_clock::time_point{2h + 59min + 59s};
    sample.report.time       = platform::benchmark::Duration{12.5};
    sample.report.pageFaults = 3;
    sample.attributes        = {{"triangles", 100.0}};

    const auto json = platform::telemetry::toJson(sample);

    CHECK(json == nlohmann::json{{"operation", "model.import"},
                                 {"at", "1970-01-01T02:00:00Z"}, // to the hour: the exact time is not needed
                                 {"wall_ms", 12.5},
                                 {"page_faults", 3},
                                 {"attributes", {{"triangles", 100.0}}}});
}

TEST_CASE("TelemetrySample: toJson names every metric", "[platform][telemetry]")
{
    Sample sample;
    sample.operation                         = "op";
    sample.report.time                       = platform::benchmark::Duration{1};
    sample.report.cpuTime                    = platform::benchmark::Duration{2};
    sample.report.cpuCores                   = 3.0;
    sample.report.ramBytes                   = -4;
    sample.report.longestFrame               = platform::benchmark::Duration{5};
    sample.report.pageFaults                 = 6;
    sample.report.minorPageFaults            = 7;
    sample.report.majorPageFaults            = 8;
    sample.report.voluntaryContextSwitches   = 9;
    sample.report.involuntaryContextSwitches = 10;
    sample.report.gpu                        = 50.0; // not part of the wire format

    const auto json = platform::telemetry::toJson(sample);

    CHECK(json.at("wall_ms") == 1.0);
    CHECK(json.at("cpu_ms") == 2.0);
    CHECK(json.at("cores") == 3.0);
    CHECK(json.at("ram_delta_bytes") == -4);
    CHECK(json.at("longest_frame_ms") == 5.0);
    CHECK(json.at("page_faults") == 6);
    CHECK(json.at("minor_page_faults") == 7);
    CHECK(json.at("major_page_faults") == 8);
    CHECK(json.at("voluntary_ctx_switches") == 9);
    CHECK(json.at("involuntary_ctx_switches") == 10);
    CHECK_FALSE(json.contains("gpu"));
    CHECK_FALSE(json.contains("attributes"));
}

TEST_CASE("TelemetrySample: annotate without a scope is a no-op", "[platform][telemetry]")
{
    annotate("orphan", 1.0); // must not crash or leak into a later scope
    AnnotationScope scope;
    CHECK(scope.take().empty());
}

TEST_CASE("TelemetrySample: nested scopes, annotate goes to the innermost", "[platform][telemetry]")
{
    AnnotationScope outer;
    annotate("a", 1.0);
    {
        AnnotationScope inner;
        annotate("b", 2.0);
        CHECK(inner.take() == Attributes{{"b", 2.0}});
        CHECK(inner.take().empty()); // take() clears
    }
    annotate("c", 3.0);
    CHECK(outer.take() == Attributes{{"a", 1.0}, {"c", 3.0}});
}

TEST_CASE("TelemetrySample: annotate replaces an existing key", "[platform][telemetry]")
{
    AnnotationScope scope;
    annotate("n", 1.0);
    annotate("n", 2.0);
    CHECK(scope.take() == Attributes{{"n", 2.0}});
}

TEST_CASE("TelemetrySample: annotate ignores keys the server would refuse", "[platform][telemetry]")
{
    AnnotationScope scope;
    annotate("", 1.0);
    annotate("Bad Key", 2.0);
    annotate("way_too_long_key_for_the_server_x", 3.0); // 33 characters
    annotate("ok_key_1", 4.0);
    CHECK(scope.take() == Attributes{{"ok_key_1", 4.0}});
}
