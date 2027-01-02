#include "benchmark.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// psapi.h needs <windows.h>'s types (BOOL, DWORD, WINAPI) declared first.
// clang-format off
#include <psapi.h>
// clang-format on
#else
#include <sys/resource.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <mach/mach.h>
#endif
#endif

namespace platform::benchmark
{
    namespace
    {
        constexpr std::size_t kFrameHistory = 4096;

        std::array<std::atomic<std::int64_t>, kFrameHistory> g_frameTimes{};
        std::atomic<std::uint64_t>                           g_frameCount{0};

        std::int64_t toNanoseconds(FrameClock::Clock::time_point time) noexcept
        {
            return std::chrono::duration_cast<std::chrono::nanoseconds>(time.time_since_epoch()).count();
        }
    } // namespace

    void FrameClock::tick() noexcept
    {
        const std::uint64_t index = g_frameCount.load(std::memory_order_relaxed);
        g_frameTimes[index % kFrameHistory].store(toNanoseconds(Clock::now()), std::memory_order_relaxed);
        g_frameCount.store(index + 1, std::memory_order_release);
    }

    bool FrameClock::running() noexcept
    {
        return g_frameCount.load(std::memory_order_acquire) != 0;
    }

    FrameClock::Window FrameClock::between(Clock::time_point start, Clock::time_point end) noexcept
    {
        const std::uint64_t count = g_frameCount.load(std::memory_order_acquire);
        const std::int64_t  from  = toNanoseconds(start);
        const std::int64_t  to    = toNanoseconds(end);

        // Walk from the newest frame back to start, measuring each gap.
        Window        window;
        std::int64_t  newer       = to;
        bool          reachedFrom = false;
        std::uint64_t index       = count;
        for (; index > 0 && count - index < kFrameHistory; --index)
        {
            const std::int64_t time = g_frameTimes[(index - 1) % kFrameHistory].load(std::memory_order_relaxed);
            if (time > to)
                continue;
            if (time < from)
            {
                reachedFrom = true;
                break;
            }
            ++window.frames;
            window.longestGap = std::max(window.longestGap, std::chrono::nanoseconds(newer - time));
            newer             = time;
        }
        if (reachedFrom || index == 0)
            window.longestGap = std::max(window.longestGap, std::chrono::nanoseconds(newer - from));
        return window;
    }

#if defined(_WIN32)
#if defined(_M_X64)
    namespace
    {
        // Threads are charged processor cycles at a constant rate, whatever their clock speed: that of the time stamp counter.
        double cyclesPerMillisecond() noexcept
        {
            using Clock              = std::chrono::steady_clock;
            static const double rate = [] {
                double best = 0.0;
                for (int attempt = 0; attempt < 5; ++attempt) // the thread may be interrupted: the time then goes by without cycles
                {
                    ULONG64    before = 0;
                    ULONG64    after  = 0;
                    const auto start  = Clock::now();
                    if (!QueryThreadCycleTime(GetCurrentThread(), &before))
                        return 0.0;
                    while (Clock::now() - start < std::chrono::microseconds(300))
                    {
                    }
                    if (!QueryThreadCycleTime(GetCurrentThread(), &after))
                        return 0.0;
                    best = std::max(best, static_cast<double>(after - before) / Duration(Clock::now() - start).count());
                }
                return best;
            }();
            return rate;
        }
    } // namespace
#endif

    std::optional<Duration> detail::processCpuTime() noexcept
    {
#if defined(_M_X64)
        // GetProcessTimes() counts by ticks of 15.6 ms, and misses most of the
        // threads that work for less: a run of 25 ms reports about a quarter of
        // what it used, which looks like threads that had nothing to do.
        if (ULONG64 cycles = 0; cyclesPerMillisecond() > 0.0 && QueryProcessCycleTime(GetCurrentProcess(), &cycles) != 0)
            return Duration(static_cast<double>(cycles) / cyclesPerMillisecond());
#endif
        FILETIME creation, exit, kernel, user;
        if (!GetProcessTimes(GetCurrentProcess(), &creation, &exit, &kernel, &user))
            return std::nullopt;
        const auto ticks = [](const FILETIME& time) {
            return (static_cast<std::uint64_t>(time.dwHighDateTime) << 32) | time.dwLowDateTime;
        };
        return Duration(static_cast<double>(ticks(kernel) + ticks(user)) / 10'000.0);
    }

    std::optional<std::int64_t> detail::residentMemoryBytes() noexcept
    {
        PROCESS_MEMORY_COUNTERS counters{};
        if (!GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)))
            return std::nullopt;
        return static_cast<std::int64_t>(counters.WorkingSetSize);
    }

    detail::OsCounters detail::osCounters() noexcept
    {
        // Windows counts soft and hard faults together, and has no per-process context switch count.
        OsCounters              result;
        PROCESS_MEMORY_COUNTERS counters{};
        if (GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)))
            result.pageFaults = static_cast<std::int64_t>(counters.PageFaultCount);
        return result;
    }
#else
    std::optional<Duration> detail::processCpuTime() noexcept
    {
        rusage usage{};
        if (getrusage(RUSAGE_SELF, &usage) != 0)
            return std::nullopt;
        const auto toMs = [](const timeval& time) {
            return static_cast<double>(time.tv_sec) * 1'000.0 + static_cast<double>(time.tv_usec) / 1'000.0;
        };
        return Duration(toMs(usage.ru_utime) + toMs(usage.ru_stime));
    }

    std::optional<std::int64_t> detail::residentMemoryBytes() noexcept
    {
#if defined(__APPLE__)
        // task_info() fills an array of integer_t; copied into the struct it holds.
        std::array<integer_t, MACH_TASK_BASIC_INFO_COUNT> raw{};
        mach_msg_type_number_t                            count = MACH_TASK_BASIC_INFO_COUNT;
        if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, raw.data(), &count) != KERN_SUCCESS)
            return std::nullopt;
        mach_task_basic_info_data_t info{};
        static_assert(sizeof(info) == sizeof(raw));
        std::memcpy(&info, raw.data(), sizeof(info));
        return static_cast<std::int64_t>(info.resident_size);
#else
        // Second field of /proc/self/statm: resident pages.
        std::FILE* file = std::fopen("/proc/self/statm", "r");
        if (file == nullptr)
            return std::nullopt;
        long long  size     = 0;
        long long  resident = 0;
        const bool parsed   = std::fscanf(file, "%lld %lld", &size, &resident) == 2;
        std::fclose(file);
        if (!parsed)
            return std::nullopt;
        return static_cast<std::int64_t>(resident) * sysconf(_SC_PAGESIZE);
#endif
    }

    detail::OsCounters detail::osCounters() noexcept
    {
        OsCounters result;
        rusage     usage{};
        if (getrusage(RUSAGE_SELF, &usage) != 0)
            return result;
        // glibc declares these fields as members of anonymous unions (with
        // fixed-width twins): reading them is all getrusage() offers.
        // NOLINTBEGIN(cppcoreguidelines-pro-type-union-access)
        result.minorPageFaults = static_cast<std::int64_t>(usage.ru_minflt);
        result.majorPageFaults = static_cast<std::int64_t>(usage.ru_majflt);
        result.pageFaults      = *result.minorPageFaults + *result.majorPageFaults;
#if !defined(__APPLE__)
        // Darwin leaves ru_nvcsw at 0 (only ru_nivcsw is filled in): no data, rather than a false 0.
        result.voluntaryContextSwitches = static_cast<std::int64_t>(usage.ru_nvcsw);
#endif
        result.involuntaryContextSwitches = static_cast<std::int64_t>(usage.ru_nivcsw);
        // NOLINTEND(cppcoreguidelines-pro-type-union-access)
        return result;
    }
#endif

    namespace
    {
        // stream, after ", " unless it is the first item.
        std::ostream& nextItem(std::ostream& stream, bool& first)
        {
            if (!first)
                stream << ", ";
            first = false;
            return stream;
        }
    } // namespace

    std::ostream& operator<<(std::ostream& stream, const Report& report)
    {
        const auto flags     = stream.flags();
        const auto precision = stream.precision();
        bool       first     = true;

        stream << std::fixed << std::setprecision(2);
        if (report.time)
            nextItem(stream, first) << "time " << report.time->count() << " ms";
        if (report.cpuTime)
            nextItem(stream, first) << "cpu " << report.cpuTime->count() << " ms";
        if (report.cpuCores)
            nextItem(stream, first) << "cores " << *report.cpuCores;
        if (report.ramBytes)
        {
            constexpr std::array units{"B", "KiB", "MiB", "GiB"};
            double               value = std::abs(static_cast<double>(*report.ramBytes));
            std::size_t          unit  = 0;
            for (; value >= 1024.0 && unit + 1 < units.size(); ++unit)
                value /= 1024.0;
            nextItem(stream, first) << "ram " << (*report.ramBytes < 0 ? '-' : '+') << value << ' ' << units[unit];
        }
        if (report.gpu)
            nextItem(stream, first) << "gpu " << *report.gpu << " %";
        if (report.longestFrame)
            nextItem(stream, first) << "longest frame " << report.longestFrame->count() << " ms";
        if (report.pageFaults)
            nextItem(stream, first) << "faults " << *report.pageFaults;
        if (report.voluntaryContextSwitches && report.involuntaryContextSwitches)
            nextItem(stream, first) << "ctx switches " << *report.voluntaryContextSwitches << '/' << *report.involuntaryContextSwitches;
        else if (report.involuntaryContextSwitches) // macOS has no voluntary count
            nextItem(stream, first) << "ctx switches " << *report.involuntaryContextSwitches << " involuntary";
        if (first)
            stream << "no metrics";

        stream.flags(flags);
        stream.precision(precision);
        return stream;
    }

    std::string formatReport(const Report& report)
    {
        std::ostringstream stream;
        stream << report;
        return stream.str();
    }
} // namespace platform::benchmark
