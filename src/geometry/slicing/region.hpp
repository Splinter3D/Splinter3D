#pragma once

#include "geometry/section/math.hpp"

#include <clipper2/clipper.h>
#include <vector>

/**
 * @file region.hpp
 * @brief What a layer covers, and the few operations slicing needs on it. Only
 * included by geometry/slicing/: others see toolpaths.hpp.
 */

namespace geometry::slicing
{
    /** @brief Outlines in thousandths of a millimeter: counter-clockwise ones, and holes clockwise. */
    using Region = Clipper2Lib::Paths64;

    inline constexpr double kUnits = 1000.0; ///< in a millimeter

    [[nodiscard]] Clipper2Lib::Point64 toUnits(const section::Vec2& point);
    [[nodiscard]] section::Vec2        toMillimeters(const Clipper2Lib::Point64& point);

    /** @brief The region with its edge that far out, or in if negative, mm. */
    [[nodiscard]] Region grown(const Region& region, double by);
    /** @brief Without what is narrower than that, mm. */
    [[nodiscard]] Region opened(const Region& region, double width);

    [[nodiscard]] Region united(const Region& a, const Region& b);
    [[nodiscard]] Region without(const Region& region, const Region& removed);
    [[nodiscard]] Region shared(const Region& a, const Region& b);

    /** @brief In mm2. */
    [[nodiscard]] double areaOf(const Region& region);

    /** @brief Each connected piece, with its holes. */
    [[nodiscard]] std::vector<Region> piecesOf(const Region& region);

    /** @brief The parts of lines that are in a region. */
    [[nodiscard]] Region within(const Region& lines, const Region& region);

    /** @brief Those, and the parts that are not. */
    struct CutLines
    {
        Region inside;
        Region outside;
    };

    [[nodiscard]] CutLines cutLines(const Region& lines, const Region& region);
} // namespace geometry::slicing
