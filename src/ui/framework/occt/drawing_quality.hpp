#pragma once

#include <array>
#include <cstddef>
#include <vector>

/**
 * @file drawing_quality.hpp
 * @brief How finely the workshop is drawn: as well as the computer keeps up with.
 */

namespace ui::framework::occt
{
    /**
     * @brief Goes down a level when drawing stays slow, and back up when that
     * did not help: a model with millions of triangles is as slow without
     * smooth edges, and would only look worse.
     */
    class DrawingQuality
    {
      public:
        struct Level
        {
            int   smoothing  = 0;    ///< points each pixel is made of along edges
            float resolution = 1.0F; ///< of the view, along each side

            friend bool operator==(const Level&, const Level&) = default;
        };

        static constexpr std::array<Level, 4> kLevels{{{4, 1.0F}, {0, 1.0F}, {0, 0.75F}, {0, 0.5F}}};
        static constexpr std::size_t          kSample = 9;    ///< pictures a decision is based on
        static constexpr double               kSlow   = 45.0; ///< ms: what feels slow

        [[nodiscard]] const Level& level() const;

        /** @brief Takes how long a picture took (ms). @return whether the level changed. */
        bool drawn(double milliseconds);

        /** @brief Starts over, at the finest: what is drawn, or its size, is another. */
        void reset();

      private:
        std::size_t         level_ = 0;
        std::vector<double> recent_;
        double              before_    = 0.0; // the usual time one level up; 0 once that is settled
        bool                isSettled_ = false;
    };
} // namespace ui::framework::occt
