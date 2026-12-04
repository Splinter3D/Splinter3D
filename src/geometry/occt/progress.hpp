#pragma once

// Must come before any OCCT header (see the file).
#include "geometry/occt/windows_prelude.hpp"

#include <Message_ProgressIndicator.hxx>
#include <Message_ProgressRange.hxx>
#include <functional>

namespace geometry::occt
{
    /**
     * @brief What OCCT algorithms (Shape::fromSTL(), Shape::toBRep(),
     * writeSTL(), ...) report their progress to and check for cancellation.
     * A default-constructed range reports nowhere and is never cancelled.
     */
    using ProgressRange = Message_ProgressRange;

    /**
     * @brief Turns OCCT progress into plain callbacks, so layers above
     * geometry/ follow and cancel OCCT algorithms without knowing OCCT.
     *
     * Hand start() to an algorithm: each progress update calls onProgress
     * with the completed fraction ([0, 1]), and the algorithm stops at its
     * next check once cancelled returns true. Both are called on the thread
     * running the algorithm. The reporter must outlive the algorithm.
     */
    class ProgressReporter final
    {
      public:
        ProgressReporter(std::function<void(double)> onProgress, std::function<bool()> cancelled);
        ~ProgressReporter();

        ProgressReporter(const ProgressReporter&)            = delete;
        ProgressReporter& operator=(const ProgressReporter&) = delete;
        ProgressReporter(ProgressReporter&&)                 = delete;
        ProgressReporter& operator=(ProgressReporter&&)      = delete;

        /** @brief The root range of this reporter; call it once. */
        [[nodiscard]] ProgressRange start();

      private:
        class Indicator;

        occ::handle<Message_ProgressIndicator> _indicator;
    };
} // namespace geometry::occt
