#include "application/service/section_accelerator.hpp"

#include "platform/logger/logger.hpp"
#include "platform/settings/settings_registry.hpp"
#include "platform/threading/dispatcher.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <numbers>
#include <string_view>
#include <utility>

namespace application::service
{
    namespace
    {
        namespace section = geometry::section;
        namespace gpu     = platform::gpu;
        using Clock       = std::chrono::steady_clock;

        // scanOnProcessor(), operation for operation (see direction_scan.hpp), for
        // OpenCL and Metal alike (see platform/gpu/device.hpp for the words in capitals).
        //
        // Each thread of a group has a direction of its own. Together they copy
        // a batch of items to the group's own memory, then each goes over all of
        // it. A group handles several batches, and writes its totals: the caller
        // puts those of all groups together.
        constexpr std::string_view kProgram = R"(
#define BATCH 512

typedef struct { float up[3]; float u[3]; float v[3]; } Direction;

// One operation a line: none may be fused with another, which rounds once instead of twice.
float dotted(float ax, float ay, float az, float bx, float by, float bz)
{
    const float x  = ax * bx;
    const float y  = ay * by;
    const float z  = az * bz;
    const float xy = x + y;
    return xy + z;
}

float crossed(float a, float b, float c, float d)
{
    const float ab = a * b;
    const float cd = c * d;
    return ab - cd;
}

KERNEL measureExtents(INPUT(float, points, 0), VALUE(uint, count, 1), TABLE(Direction, directions, 2), VALUE(uint, directionCount, 3),
                      VALUE(uint, firstDirection, 4), VALUE(uint, batches, 5), SHARED(float, own, 6), OUTPUT(float, results, 7) IDS)
{
    const uint direction = firstDirection + THREAD;
    const bool active    = direction < directionCount;
    const Direction d    = directions[active ? direction : 0];
    float low[3]  = {INFINITY, INFINITY, INFINITY};
    float high[3] = {-INFINITY, -INFINITY, -INFINITY};
    for (uint batch = 0; batch < batches; ++batch)
    {
        const uint first = (GROUP * batches + batch) * BATCH;
        const uint size  = first < count ? min(count - first, (uint)BATCH) : 0;
        for (uint i = THREAD; i < size; i += THREADS)
        {
            const float3 p = load3(first + i, points);
            own[i * 3]     = p.x;
            own[i * 3 + 1] = p.y;
            own[i * 3 + 2] = p.z;
        }
        BARRIER;
        if (active)
            for (uint i = 0; i < size; ++i)
            {
                const float x      = own[i * 3];
                const float y      = own[i * 3 + 1];
                const float z      = own[i * 3 + 2];
                const float height = dotted(x, y, z, d.up[0], d.up[1], d.up[2]);
                const float across = dotted(x, y, z, d.u[0], d.u[1], d.u[2]);
                const float along  = dotted(x, y, z, d.v[0], d.v[1], d.v[2]);
                low[0]             = min(low[0], height);
                low[1]             = min(low[1], across);
                low[2]             = min(low[2], along);
                high[0]            = max(high[0], height);
                high[1]            = max(high[1], across);
                high[2]            = max(high[2], along);
            }
        BARRIER;
    }
    if (active)
        for (uint axis = 0; axis < 3; ++axis)
        {
            results[(GROUP * THREADS + THREAD) * 6 + axis]     = low[axis];
            results[(GROUP * THREADS + THREAD) * 6 + 3 + axis] = high[axis];
        }
}

KERNEL addTotals(INPUT(float, points, 0), INPUT(uint, triangles, 1), VALUE(uint, count, 2), TABLE(Direction, directions, 3), TABLE(float, beds, 4),
                 VALUE(uint, directionCount, 5), VALUE(uint, firstDirection, 6), VALUE(uint, batches, 7), VALUE(float, steepness, 8),
                 VALUE(float, firstLayers, 9), VALUE(float, areaUnits, 10), VALUE(float, volumeUnits, 11), SHARED(float, own, 12),
                 OUTPUT(long, results, 13) IDS)
{
    const uint direction = firstDirection + THREAD;
    const bool active    = direction < directionCount;
    float      ux        = 0.0f;
    float      uy        = 0.0f;
    float      uz        = 0.0f;
    float      bed       = 0.0f;
    if (active)
    {
        ux  = directions[direction].up[0];
        uy  = directions[direction].up[1];
        uz  = directions[direction].up[2];
        bed = beds[direction];
    }
    long volume  = 0;
    long area    = 0;
    long contact = 0;
    for (uint batch = 0; batch < batches; ++batch)
    {
        const uint first = (GROUP * batches + batch) * BATCH;
        const uint size  = first < count ? min(count - first, (uint)BATCH) : 0;
        for (uint i = THREAD; i < size; i += THREADS)
        {
            const uint3  corner = load3(first + i, triangles);
            const float3 a      = load3(corner.x, points);
            const float3 b      = load3(corner.y, points);
            const float3 c      = load3(corner.z, points);
            const float3 p      = b - a;
            const float3 q      = c - a;
            const float  x      = crossed(p.y, q.z, p.z, q.y);
            const float  y      = crossed(p.z, q.x, p.x, q.z);
            const float  z      = crossed(p.x, q.y, p.y, q.x);
            LOCAL float* to     = own + i * 7;
            to[0]               = x;
            to[1]               = y;
            to[2]               = z;
            to[3]               = steepness * dotted(x, y, z, x, y, z);
            to[4]               = a.x + b.x + c.x;
            to[5]               = a.y + b.y + c.y;
            to[6]               = a.z + b.z + c.z;
        }
        BARRIER;
        if (active)
            for (uint i = 0; i < size; ++i)
            {
                LOCAL const float* t      = own + i * 7;
                const float        facing = dotted(t[0], t[1], t[2], ux, uy, uz);
                if (!(facing < 0.0f && facing * facing > t[3]))
                    continue;
                const float height = dotted(t[4], t[5], t[6], ux, uy, uz);
                const float down   = -facing;
                const float over   = height - bed;
                const long  size2  = (long)(down * areaUnits);
                if (over <= firstLayers)
                    contact += size2;
                else
                {
                    area += size2;
                    volume += (long)(down * over * volumeUnits);
                }
            }
        BARRIER;
    }
    if (active)
    {
        results[(GROUP * THREADS + THREAD) * 3]     = volume;
        results[(GROUP * THREADS + THREAD) * 3 + 1] = area;
        results[(GROUP * THREADS + THREAD) * 3 + 2] = contact;
    }
}
)";

        constexpr std::size_t kBatch      = 512;    // BATCH above
        constexpr std::size_t kBatches    = 16;     // per group
        constexpr std::size_t kThreads    = 128;    // per group, at most: about as many as there are directions
        constexpr std::size_t kFewest     = 20'000; // triangles: fewer are done before a device has even started
        constexpr double      kLongestRun = 0.05;   // seconds, expected: the display may be waiting

        static_assert(sizeof(section::ScanDirection) == 9 * sizeof(float), "as Direction above");

        // How many threads a device must be worth to be given a part. Several parts are looked at at once, and threads
        // done with theirs help with the others: a device slower than a good share of them only makes them wait.
        double fairShare(std::size_t threads)
        {
            return std::max(static_cast<double>(threads) / 4.0, 2.0);
        }

        std::string lowercase(std::string text)
        {
            std::ranges::transform(text, text.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
            return text;
        }

        double secondsSince(Clock::time_point start)
        {
            return std::chrono::duration<double>(Clock::now() - start).count();
        }

        // Something to time devices on: a bumpy ball, seen from as many directions as a part.
        struct Trial
        {
            section::ScanSurface                surface;
            std::vector<section::ScanDirection> directions;
            section::ScanLimits                 limits;

            Trial()
            {
                constexpr std::uint32_t kRings    = 200;
                constexpr std::uint32_t kSegments = 400;
                section::Mesh           mesh;
                for (std::uint32_t r = 0; r <= kRings; ++r)
                    for (std::uint32_t s = 0; s < kSegments; ++s)
                    {
                        const double polar  = std::numbers::pi * r / kRings;
                        const double around = 2.0 * std::numbers::pi * s / kSegments;
                        const double radius = 50.0 + 3.0 * std::sin(9.0 * around) * std::sin(7.0 * polar);
                        mesh.vertices.push_back(section::Vec3{std::sin(polar) * std::cos(around), std::sin(polar) * std::sin(around), std::cos(polar)} *
                                                radius);
                    }
                for (std::uint32_t r = 0; r < kRings; ++r)
                    for (std::uint32_t s = 0; s < kSegments; ++s)
                    {
                        const std::uint32_t a = r * kSegments + s;
                        const std::uint32_t b = r * kSegments + (s + 1) % kSegments;
                        section::Triangle   t;
                        t.v = {a, a + kSegments, b};
                        mesh.triangles.push_back(t);
                        t.v = {b, a + kSegments, b + kSegments};
                        mesh.triangles.push_back(t);
                    }
                surface = section::ScanSurface::of(mesh);
                for (int i = 0; i < 120; ++i)
                {
                    const double z      = 1.0 - (2.0 * i + 1.0) / 120.0;
                    const double around = 2.4 * i;
                    const double radius = std::sqrt(1.0 - z * z);
                    directions.push_back(section::ScanDirection::of({radius * std::cos(around), radius * std::sin(around), z}));
                }
                limits = section::ScanLimits::of(surface, 45.0, 0.3);
            }

            [[nodiscard]] double work() const
            {
                return static_cast<double>(surface.triangleCount()) * static_cast<double>(directions.size());
            }
        };
    } // namespace

    /** @brief One device. */
    class SectionAccelerator::Worker
    {
      public:
        // Throws gpu::Error if it can't be used.
        explicit Worker(gpu::DeviceInfo info)
            : device_(std::move(info))
        {
            if (device_.info().localMemory < kBatch * 7 * sizeof(float))
                throw gpu::Error("too little local memory");
            device_.load(kProgram);
            extents_ = device_.makeKernel("measureExtents");
            totals_  = device_.makeKernel("addTotals");
            threads_ = std::clamp<std::size_t>(std::min(device_.largestGroup(extents_), device_.largestGroup(totals_)), 1, kThreads);
        }

        [[nodiscard]] const gpu::DeviceInfo& info() const noexcept
        {
            return device_.info();
        }

        // Checks that it finds what the processor does (throws gpu::Error if not), and measures the seconds it
        // takes per triangle and direction, transfers included. Of this kind of part: a guess for others.
        void tryOut(const Trial& trial, std::span<const section::ScanResult> expected)
        {
            std::vector<section::ScanResult> results(trial.directions.size());
            scan(trial.surface, trial.directions, trial.limits, results); // the first one takes longer
            if (!std::ranges::equal(results, expected))
                throw gpu::Error("it does not find what the processor does");
            const auto    start = Clock::now();
            constexpr int kRuns = 3;
            for (int i = 0; i < kRuns; ++i)
            {
                std::ranges::fill(results, section::ScanResult{});
                scan(trial.surface, trial.directions, trial.limits, results);
            }
            pace_ = secondsSince(start) / (trial.work() * kRuns);
        }

        [[nodiscard]] double pace() const noexcept
        {
            return pace_;
        }

        [[nodiscard]] bool isBroken() const noexcept
        {
            return broken_;
        }

        [[nodiscard]] bool hasRoomFor(const section::ScanSurface& surface) const
        {
            const std::uint64_t points    = surface.points.size() * sizeof(float);
            const std::uint64_t triangles = surface.triangles.size() * sizeof(std::uint32_t);
            return std::max(points, triangles) <= device_.info().largestBuffer && points + triangles <= device_.info().memory / 2;
        }

        // Seconds until it is done with what it already has to do.
        [[nodiscard]] double backlog() const noexcept
        {
            return static_cast<double>(backlog_.load()) * 1e-9;
        }

        // Scans, after those already waiting. False if the device failed.
        bool take(const section::ScanSurface& surface, std::span<const section::ScanDirection> directions, const section::ScanLimits& limits,
                  std::span<section::ScanResult> results, double expected)
        {
            const auto expectedTime = static_cast<std::int64_t>(expected * 1e9);
            backlog_ += expectedTime;
            const std::scoped_lock lock(busy_);
            bool                   done = false;
            if (!broken_)
                try
                {
                    const auto start = Clock::now();
                    scan(surface, directions, limits, results);
                    done = true;
                    // The trial tells little of an integrated one, which first has to speed up.
                    const double work = static_cast<double>(surface.triangleCount()) * static_cast<double>(directions.size());
                    pace_             = 0.5 * pace_ + 0.5 * secondsSince(start) / work;
                }
                catch (const std::exception& error)
                {
                    broken_ = true;
                    platform::logger::cerr("[section] ", info().name, " is not used any more: ", error.what());
                }
            backlog_ -= expectedTime;
            return done;
        }

      private:
        void scan(const section::ScanSurface& surface, std::span<const section::ScanDirection> directions, const section::ScanLimits& limits,
                  std::span<section::ScanResult> results)
        {
            const auto directionCount = static_cast<std::uint32_t>(directions.size());
            const auto points         = device_.upload(surface.points);
            const auto triangles      = device_.upload(surface.triangles);
            const auto looks          = device_.upload(directions.data(), directions.size_bytes());

            extents_.set(0, points);
            extents_.set(1, static_cast<std::uint32_t>(surface.pointCount()));
            extents_.set(2, looks);
            extents_.set(3, directionCount);
            extents_.set(5, static_cast<std::uint32_t>(kBatches));
            extents_.setLocal(6, kBatch * 3 * sizeof(float));
            overGroups<float>(extents_, {.first = 4, .output = 7, .items = surface.pointCount(), .directions = directions.size(), .numbers = 6}, [&](std::size_t d, const float* found) {
                for (std::size_t axis = 0; axis < 3; ++axis)
                {
                    results[d].low[axis]  = std::min(results[d].low[axis], found[axis]);
                    results[d].high[axis] = std::max(results[d].high[axis], found[3 + axis]);
                }
            });

            std::vector<float> beds(directions.size());
            std::ranges::transform(results, beds.begin(), [](const section::ScanResult& r) { return 3.0F * r.low[0]; });
            const auto levels = device_.upload(beds);
            totals_.set(0, points);
            totals_.set(1, triangles);
            totals_.set(2, static_cast<std::uint32_t>(surface.triangleCount()));
            totals_.set(3, looks);
            totals_.set(4, levels);
            totals_.set(5, directionCount);
            totals_.set(7, static_cast<std::uint32_t>(kBatches));
            totals_.set(8, limits.steepness);
            totals_.set(9, limits.firstLayers);
            totals_.set(10, limits.areaUnits);
            totals_.set(11, limits.volumeUnits);
            totals_.setLocal(12, kBatch * 7 * sizeof(float));
            overGroups<std::int64_t>(totals_, {.first = 6, .output = 13, .items = surface.triangleCount(), .directions = directions.size(), .numbers = 3}, [&](std::size_t d, const std::int64_t* found) {
                results[d].volume += found[0];
                results[d].area += found[1];
                results[d].contact += found[2];
            });
        }

        struct Pass
        {
            std::uint32_t first;      // the function's argument for the first direction
            std::uint32_t output;     // that for the results
            std::size_t   items;      // to go over
            std::size_t   directions; // for each of them
            std::size_t   numbers;    // found by a group for a direction
        };

        // Runs a function over all items and directions, then add(direction, what a group found) for each group.
        template <typename T, typename Add>
        void overGroups(gpu::Kernel& kernel, const Pass& pass, const Add& add)
        {
            const std::size_t perGroup = kBatch * kBatches;
            const std::size_t groups   = (pass.items + perGroup - 1) / perGroup;
            const std::size_t atOnce   = groupsPerRun();
            std::vector<T>    found(groups * threads_ * pass.numbers);
            const auto        buffer = device_.allocate(found.size() * sizeof(T));
            kernel.set(pass.output, buffer);
            for (std::size_t from = 0; from < pass.directions; from += threads_)
            {
                kernel.set(pass.first, static_cast<std::uint32_t>(from));
                for (std::size_t group = 0; group < groups; group += atOnce)
                    device_.run(kernel, std::min(atOnce, groups - group), threads_, group);
                device_.read(buffer, found.data(), found.size() * sizeof(T));
                for (std::size_t group = 0; group < groups; ++group)
                    for (std::size_t thread = 0; thread < threads_ && from + thread < pass.directions; ++thread)
                        add(from + thread, found.data() + (group * threads_ + thread) * pass.numbers);
            }
        }

        [[nodiscard]] std::size_t groupsPerRun() const
        {
            if (pace_ <= 0.0)
                return 64;
            const double perGroup = pace_ * static_cast<double>(kBatch * kBatches * threads_);
            return static_cast<std::size_t>(std::clamp(kLongestRun / perGroup, 16.0, 1e6));
        }

        gpu::Device               device_;
        gpu::Kernel               extents_;
        gpu::Kernel               totals_;
        std::size_t               threads_ = 1; // per group
        std::atomic<double>       pace_{0.0};
        std::atomic<bool>         broken_{false};
        std::atomic<std::int64_t> backlog_{0}; // nanoseconds
        std::mutex                busy_;
    };

    SectionAccelerator& SectionAccelerator::getInstance()
    {
        // Never destroyed: by the time static objects are, a driver may be gone already.
        static SectionAccelerator* const instance = [] {
            const char* const only = std::getenv(kVariable);
            return new SectionAccelerator(only != nullptr ? only : "");
        }();
        return *instance;
    }

    SectionAccelerator::SectionAccelerator(std::string only)
        : only_(lowercase(std::move(only)))
    { }

    SectionAccelerator::~SectionAccelerator() = default;

    void SectionAccelerator::useSettings(platform::settings::SettingsRegistry& settings)
    {
        settings.add({.key          = kSetting,
                      .section      = "settings.section.split",
                      .label        = "settings.split.gpu",
                      .note         = "settings.split.gpu_note",
                      .kind         = platform::settings::Kind::Toggle,
                      .defaultValue = "1",
                      .choices      = {}});
    }

    bool SectionAccelerator::isWanted()
    {
        const auto& settings = platform::settings::SettingsRegistry::getInstance();
        return settings.find(kSetting) == nullptr || settings.isOn(kSetting);
    }

    void SectionAccelerator::prepare()
    {
        std::call_once(prepared_, [this] {
            if (only_ == "off")
                return;
            try
            {
                findWorkers();
            }
            catch (const std::exception& error)
            {
                platform::logger::cerr("[section] no GPU is used: ", error.what());
            }
        });
    }

    void SectionAccelerator::findWorkers()
    {
        std::vector<gpu::DeviceInfo> found = gpu::findDevices();
        if (!only_.empty())
            std::erase_if(found, [&](const gpu::DeviceInfo& info) { return !lowercase(info.name).contains(only_); });
        if (found.empty())
        {
            platform::logger::clog("[section] no GPU to help");
            return;
        }
        const Trial  trial;
        const auto   start    = Clock::now();
        const auto   expected = section::scanOnProcessor(trial.surface, trial.directions, trial.limits);
        const double thread   = secondsSince(start) / trial.work();
        processor_            = thread / fairShare(platform::threading::Dispatcher::getInstance().total());
        for (auto& info : found) // discrete ones first
        {
            const std::string name = info.name;
            if (only_.empty() && info.integrated && std::ranges::any_of(workers_, [](const auto& w) { return !w->info().integrated; }))
                continue;
            try
            {
                auto worker = std::make_unique<Worker>(std::move(info));
                worker->tryOut(trial, expected);
                platform::logger::clog("[section] ", name, " is worth ", thread / worker->pace(), " threads of the processor");
                workers_.push_back(std::move(worker));
            }
            catch (const gpu::Error& error)
            {
                platform::logger::cerr("[section] ", name, " is not used: ", error.what());
            }
        }
        ready_ = true;
    }

    std::vector<gpu::DeviceInfo> SectionAccelerator::devices() const
    {
        std::vector<gpu::DeviceInfo> used;
        if (ready_)
            for (const auto& worker : workers_)
                if (!worker->isBroken())
                    used.push_back(worker->info());
        return used;
    }

    bool SectionAccelerator::scan(const section::ScanSurface& surface, std::span<const section::ScanDirection> directions, const section::ScanLimits& limits,
                                  std::span<section::ScanResult> results)
    {
        if (!ready_ || surface.triangleCount() < kFewest || directions.empty())
            return false;

        // The device expected to be done first, if that is before the processor would be.
        const double work    = static_cast<double>(surface.triangleCount()) * static_cast<double>(directions.size());
        double       soonest = only_.empty() ? work * processor_ : std::numeric_limits<double>::infinity();
        Worker*      best    = nullptr;
        for (const auto& worker : workers_)
        {
            const double done = worker->backlog() + work * worker->pace();
            if (!worker->isBroken() && done < soonest && worker->hasRoomFor(surface))
            {
                soonest = done;
                best    = worker.get();
            }
        }
        if (best == nullptr)
            return false;
        std::ranges::fill(results, section::ScanResult{});
        return best->take(surface, directions, limits, results, work * best->pace());
    }
} // namespace application::service
