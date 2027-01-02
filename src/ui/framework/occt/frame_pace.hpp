#pragma once

#include <algorithm>
#include <utility>

namespace ui::framework::occt
{
    /**
     * @brief How far to take an animation with each picture.
     *
     * Pictures reach the screen at a steady pace, but the moments they are
     * asked for wander by a millisecond or two: shown as they come, what
     * moves evenly trembles. This evens them out, and never drifts away from
     * the clock.
     */
    class FramePace
    {
      public:
        /** @brief The time that goes by on screen, for what went by since the last picture; seconds. */
        [[nodiscard]] double next(double passed)
        {
            constexpr double kStall = 1.6; // times the usual: a picture was missed, go straight to where it should be
            constexpr double kLearn = 0.1;
            constexpr int    kFirst = 4; // pictures to learn what is usual from: getting started takes longer
            owed_ += passed;
            if (seen_ < kFirst || passed > kStall * usual_)
            {
                usual_ = seen_ == 0 ? passed : std::min(usual_, passed);
                seen_  = std::min(seen_ + 1, kFirst);
                return std::exchange(owed_, 0.0);
            }
            usual_ += kLearn * (passed - usual_);
            const double step = std::clamp(usual_ + kLearn * (owed_ - usual_), 0.0, std::max(owed_, usual_));
            owed_ -= step;
            return step;
        }

      private:
        int    seen_  = 0;
        double usual_ = 0.0;
        double owed_  = 0.0; // gone by, not shown yet; less than nothing if shown ahead
    };
} // namespace ui::framework::occt
