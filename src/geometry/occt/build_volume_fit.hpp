#pragma once

// Must come before any OCCT header (see the file).
#include "geometry/occt/windows_prelude.hpp"

#include <Bnd_OBB.hxx>

namespace geometry::occt
{
    /**
     * @brief Whether `box` fits inside a maxX x maxY x maxZ build volume
     * (mm): sorts both triples and compares them pairwise (the report's
     * section 1.2 "tester si une pièce rentre") - a fast, slightly
     * conservative test. It can say no to a box that would actually fit at
     * some in-between diagonal orientation, but never says yes to one that
     * doesn't fit at all.
     *
     * @throws std::invalid_argument if `maxX`, `maxY` or `maxZ` is not
     * strictly positive.
     */
    [[nodiscard]] bool fitsBuildVolume(const Bnd_OBB& box, double maxX, double maxY, double maxZ);
} // namespace geometry::occt
