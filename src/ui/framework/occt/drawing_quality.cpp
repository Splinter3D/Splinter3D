#include "drawing_quality.hpp"

#include <algorithm>

namespace ui::framework::occt
{
    const DrawingQuality::Level& DrawingQuality::level() const
    {
        return kLevels.at(level_);
    }

    bool DrawingQuality::drawn(double milliseconds)
    {
        constexpr double kWorthIt = 0.85; // a level has to save that much to be kept
        if (isSettled_)
            return false;
        recent_.push_back(milliseconds);
        if (recent_.size() < kSample)
            return false;
        // The one in the middle: a picture that waited for something else does not count.
        const auto middle = recent_.begin() + static_cast<std::ptrdiff_t>(kSample / 2);
        std::ranges::nth_element(recent_, middle);
        const double usual = *middle;
        recent_.clear();

        if (before_ > 0.0 && usual > before_ * kWorthIt)
        {
            isSettled_ = true;
            --level_;
            return true;
        }
        before_ = 0.0;
        if (usual <= kSlow || level_ + 1 == kLevels.size())
            return false;
        before_ = usual;
        ++level_;
        return true;
    }

    void DrawingQuality::reset()
    {
        *this = {};
    }
} // namespace ui::framework::occt
