#include "application/service/section_accelerator.hpp"
#include "geometry/section/direction_scan.hpp"
#include "geometry/section/orientation.hpp"
#include "platform/gpu/device.hpp"
#include "platform/settings/settings_registry.hpp"
#include "support/meshes.hpp"

#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstddef>
#include <thread>
#include <vector>

using application::service::SectionAccelerator;
using namespace geometry::section;

namespace
{
    // As many directions as asked for, all around.
    std::vector<ScanDirection> directionsAround(std::size_t count)
    {
        std::vector<ScanDirection> directions;
        for (std::size_t i = 0; i < count; ++i)
        {
            const double z      = 1.0 - (2.0 * static_cast<double>(i) + 1.0) / static_cast<double>(count);
            const double around = 2.4 * static_cast<double>(i);
            const double radius = std::sqrt(1.0 - z * z);
            directions.push_back(ScanDirection::of({radius * std::cos(around), radius * std::sin(around), z}));
        }
        return directions;
    }

    void checkSame(const std::vector<ScanResult>& found, const std::vector<ScanResult>& expected)
    {
        REQUIRE(found.size() == expected.size());
        for (std::size_t d = 0; d < found.size(); ++d)
        {
            INFO("direction " << d);
            REQUIRE(found[d].low == expected[d].low);
            REQUIRE(found[d].high == expected[d].high);
            REQUIRE(found[d].volume == expected[d].volume);
            REQUIRE(found[d].area == expected[d].area);
            REQUIRE(found[d].contact == expected[d].contact);
        }
    }
} // namespace

TEST_CASE("Section accelerator: declines until prepared, and what is too small", "[application][section][gpu]")
{
    const auto              small      = ScanSurface::of(tests::support::makeBox({0, 0, 0}, {10, 20, 30}));
    const auto              directions = directionsAround(8);
    const auto              limits     = ScanLimits::of(small, 45.0, 0.3);
    std::vector<ScanResult> results(directions.size());

    SectionAccelerator accelerator;
    CHECK_FALSE(accelerator.scan(small, directions, limits, results));
    CHECK(accelerator.devices().empty());
    accelerator.prepare();
    CHECK_FALSE(accelerator.scan(small, directions, limits, results));
}

TEST_CASE("Section accelerator: does without devices", "[application][section][gpu]")
{
    const auto ball       = ScanSurface::of(tests::support::makeSphere({}, 50.0, 6));
    const auto directions = directionsAround(8);
    const auto limits     = ScanLimits::of(ball, 45.0, 0.3);
    for (const char* only : {"off", "no device has such a name"})
    {
        SectionAccelerator accelerator(only);
        accelerator.prepare();
        CHECK(accelerator.devices().empty());
        Monitor monitor;
        monitor.accelerator = &accelerator;
        checkSame(scan(ball, directions, limits, monitor), scanOnProcessor(ball, directions, limits));
    }
}

TEST_CASE("Section accelerator: every GPU finds what the processor does, to the last bit", "[application][section][gpu]")
{
    const auto devices = platform::gpu::findDevices();
    if (devices.empty())
        SKIP("no GPU");
    const auto ball = ScanSurface::of(tests::support::makeSphere({}, 50.0, 6));
    REQUIRE(ball.triangleCount() > 20'000);
    const auto limits = ScanLimits::of(ball, 45.0, 0.3);
    for (const auto& info : devices)
    {
        SectionAccelerator accelerator(info.name);
        accelerator.prepare();
        INFO(info.name);
        REQUIRE_FALSE(accelerator.devices().empty());
        // Fewer directions than a group has threads, and more.
        for (const std::size_t count : {std::size_t{1}, std::size_t{122}, std::size_t{300}})
        {
            const auto              directions = directionsAround(count);
            std::vector<ScanResult> results(count);
            REQUIRE(accelerator.scan(ball, directions, limits, results));
            checkSame(results, scanOnProcessor(ball, directions, limits));
        }
        // From several threads at once.
        const auto                           directions = directionsAround(64);
        const auto                           expected   = scanOnProcessor(ball, directions, limits);
        std::vector<std::vector<ScanResult>> found(6, std::vector<ScanResult>(directions.size()));
        std::vector<char>                    done(found.size(), 0);
        {
            std::vector<std::jthread> threads;
            for (std::size_t i = 0; i < found.size(); ++i)
                threads.emplace_back([&, i] { done[i] = accelerator.scan(ball, directions, limits, found[i]) ? 1 : 0; });
        }
        for (std::size_t i = 0; i < found.size(); ++i)
        {
            REQUIRE(done[i] == 1);
            checkSame(found[i], expected);
        }
    }
}

TEST_CASE("Section accelerator: the setting turns it off", "[application][section][gpu]")
{
    auto& settings = platform::settings::SettingsRegistry::getInstance();
    settings.clear();
    CHECK(SectionAccelerator::isWanted()); // batch mode declares no setting
    SectionAccelerator::useSettings(settings);
    CHECK(SectionAccelerator::isWanted());
    settings.set(SectionAccelerator::kSetting, "0");
    CHECK_FALSE(SectionAccelerator::isWanted());
    settings.clear();
}
