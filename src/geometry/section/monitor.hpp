#pragma once

#include "geometry/occt/parallel_for.hpp"

#include <algorithm>
#include <cstddef>
#include <functional>
#include <stdexcept>

namespace geometry::section
{
    /** @brief Thrown by sectioning when Monitor::cancelled returns true. */
    class Cancelled : public std::runtime_error
    {
      public:
        Cancelled()
            : std::runtime_error("Sectioning cancelled")
        { }
    };

    class Accelerator; // see direction_scan.hpp
    class Watcher;     // see watcher.hpp

    /**
     * @brief How a long operation spreads its work, tells how far it is and
     * learns it should stop. Every member may be left empty.
     *
     * geometry/ knows neither the task manager nor the thread pool: the
     * sectioning task passes both through this.
     */
    struct Monitor
    {
        occt::ParallelFor           parallelFor;
        std::function<void(double)> progress;              // fraction done, [0, 1]; called on the thread running the operation
        std::function<bool()>       cancelled;             // called from any thread
        Accelerator*                accelerator = nullptr; // a GPU to help; may be shared with others
        Watcher*                    watcher     = nullptr; // told what a split does

        void report(double fraction) const
        {
            if (progress)
                progress(std::clamp(fraction, 0.0, 1.0));
        }

        /** @throws Cancelled if asked to stop. */
        void check() const
        {
            if (cancelled && cancelled())
                throw Cancelled();
        }

        /** @brief body(i) for each i in [0, count), on several threads if it can, stopping early once cancelled. */
        void forEach(std::size_t count, const std::function<void(std::size_t)>& body) const
        {
            occt::runParallel(parallelFor, 0, count, [&](std::size_t i) {
                check();
                body(i);
            });
        }

        /** @brief The same, reporting [from, to] of this one as its whole. */
        [[nodiscard]] Monitor part(double from, double to) const
        {
            Monitor result = *this;
            if (progress)
                result.progress = [whole = progress, from, to](double fraction) { whole(from + (to - from) * fraction); };
            return result;
        }
    };
} // namespace geometry::section
