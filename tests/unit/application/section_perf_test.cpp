#include "application/service/section_accelerator.hpp"
#include "geometry/section/contact.hpp"
#include "geometry/section/cut.hpp"
#include "geometry/section/direction_scan.hpp"
#include "geometry/section/mesh.hpp"
#include "geometry/section/orientation.hpp"
#include "geometry/section/planner.hpp"
#include "geometry/section/sectioning.hpp"
#include "platform/gpu/device.hpp"
#include "platform/threading/dispatcher.hpp"
#include "platform/threading/execution_context.hpp"
#include "platform/threading/loop_team.hpp"
#include "support/meshes.hpp"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <functional>
#include <iomanip>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

// Hidden ([.]): how long each step of sectioning takes, on more and more threads, and
// on each GPU. Run it by hand, on an optimised build (--releasemode) and an idle machine:
//   build/bin/splinter3D_unit_tests "[section][perf]"
// The scenarios of benchmarks/ time the whole of it, on real models.

using application::service::SectionAccelerator;
using namespace geometry::section;

namespace
{
    // The median of a few runs is shown: this many, or fewer if they take long (they then vary little).
    constexpr std::size_t kMostRuns = 5;
    constexpr double      kEnough   = 2000.0; // ms

    // The median time body(state, monitor) takes on that many threads, in ms. prepare() makes each run its state, not timed.
    template <typename Prepare, typename Body>
    double medianTime(std::size_t threads, Accelerator* accelerator, const Prepare& prepare, const Body& body)
    {
        using platform::threading::ExecutionContext;
        using platform::threading::LoopTeam;
        std::vector<double>           times;
        const ExecutionContext::Scope scope(ExecutionContext{"perf.section", threads});
        LoopTeam::run(platform::threading::Dispatcher::getInstance(), [&](LoopTeam& team) {
            Monitor monitor;
            monitor.parallelFor = [&](std::size_t first, std::size_t last, const std::function<void(std::size_t)>& run) { team.parallelFor(first, last, run); };
            monitor.accelerator = accelerator;
            for (double spent = 0.0; times.size() < kMostRuns && spent < kEnough; spent += times.back())
            {
                auto       state = prepare();
                const auto start = std::chrono::steady_clock::now();
                body(state, monitor);
                times.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
            }
        });
        std::ranges::sort(times);
        return times[times.size() / 2];
    }

    // 1, 4, 16... threads, then all of them.
    std::vector<std::size_t> threadCounts()
    {
        const std::size_t        all = platform::threading::Dispatcher::getInstance().total();
        std::vector<std::size_t> counts;
        for (std::size_t n = 1; n < all; n *= 4)
            counts.push_back(n);
        counts.push_back(all);
        return counts;
    }

    template <typename Prepare, typename Body>
    void show(const std::string& step, const Prepare& prepare, const Body& body)
    {
        std::cout << "  " << std::left << std::setw(28) << step << std::right << std::fixed << std::setprecision(1);
        for (const std::size_t threads : threadCounts())
            std::cout << std::setw(10) << medianTime(threads, nullptr, prepare, body);
        std::cout << '\n';
    }

    // A way up in every direction, as many as a part is looked at from.
    std::vector<ScanDirection> directions()
    {
        constexpr std::size_t      kCount = 122;
        std::vector<ScanDirection> all;
        for (std::size_t i = 0; i < kCount; ++i)
        {
            const double z      = 1.0 - (2.0 * static_cast<double>(i) + 1.0) / static_cast<double>(kCount);
            const double around = 2.4 * static_cast<double>(i);
            const double radius = std::sqrt(1.0 - z * z);
            all.push_back(ScanDirection::of({radius * std::cos(around), radius * std::sin(around), z}));
        }
        return all;
    }
} // namespace

TEST_CASE("Performance: the steps of sectioning", "[.][perf][section]")
{
    const BuildVolume printer{.width = 220, .depth = 220, .height = 250};
    const auto        nothing = [] { return 0; };
    for (const int levels : {6, 8, 9})
    {
        const Mesh ball = tests::support::makeSphere({}, 250.0, levels);
        std::cout << "[perf] a ball of " << ball.triangles.size() << " triangles, 500 mm wide: ms on";
        for (const std::size_t threads : threadCounts())
            std::cout << ' ' << threads;
        std::cout << " thread(s)\n";

        show(
            "repair", [&] { return ball; }, [](Mesh& mesh, const Monitor& monitor) { (void) repair(mesh, monitor); });
        show("one cut", nothing, [&](int, const Monitor& monitor) { (void) split(ball, Plane{{0, 0, 1}, 0.1}, 0, monitor); });

        PlanSettings settings;
        settings.volume = printer;
        settings.joint  = jointTypes().front();
        show(
            "all the cuts", [&] { return ball; }, [&](Mesh& mesh, const Monitor& monitor) { (void) planCuts(std::move(mesh), settings, monitor); });

        const Plan            plan = planCuts(ball, settings);
        std::vector<Mesh>     parts;
        std::vector<CutFaces> faces;
        for (const auto& part : plan.parts)
        {
            parts.push_back(part.mesh);
            faces.emplace_back(part.mesh);
        }
        show("where parts touch", nothing, [&](int, const Monitor& monitor) { (void) findContacts(parts, faces, {}, plan.cuts.front(), 0, monitor); });

        const Mesh& largest = *std::ranges::max_element(parts, {}, [](const Mesh& m) { return m.triangles.size(); });
        show("one part's way up", nothing, [&](int, const Monitor& monitor) { (void) bestOrientation(largest, {}, {.volume = printer}, monitor); });

        const auto surface = ScanSurface::of(ball);
        const auto looks   = directions();
        const auto limits  = ScanLimits::of(surface, 45.0, 0.3);
        show("scan in 122 directions", nothing, [&](int, const Monitor& monitor) { (void) scan(surface, looks, limits, monitor); });

        const SectionSettings whole{.volume = printer};
        show(
            "everything", [&] { return ball; }, [&](Mesh& mesh, const Monitor& monitor) { (void) sectionMesh(std::move(mesh), whole, monitor); });

        const std::size_t all = platform::threading::Dispatcher::getInstance().total();
        for (const auto& info : platform::gpu::findDevices())
        {
            SectionAccelerator accelerator(info.name);
            accelerator.prepare();
            if (accelerator.devices().empty())
                continue;
            std::cout << "  with " << info.name << ": scan " << medianTime(all, &accelerator, nothing, [&](int, const Monitor& monitor) {
                (void) scan(surface, looks, limits, monitor);
            }) << ", everything "
                      << medianTime(all, &accelerator, [&] { return ball; }, [&](Mesh& mesh, const Monitor& monitor) { (void) sectionMesh(std::move(mesh), whole, monitor); }) << '\n';
        }
    }
}
