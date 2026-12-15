#include "geometry/occt/build_volume_fit.hpp"

#include <Bnd_OBB.hxx>
#include <catch2/catch_test_macros.hpp>
#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>
#include <stdexcept>

using geometry::occt::fitsBuildVolume;

namespace
{
    Bnd_OBB axisAlignedBox(double hx, double hy, double hz)
    {
        return Bnd_OBB(gp_Pnt(0, 0, 0), gp_Dir(1, 0, 0), gp_Dir(0, 1, 0), gp_Dir(0, 0, 1), hx, hy, hz);
    }
} // namespace

TEST_CASE("fitsBuildVolume: a smaller box fits", "[geometry][build_volume_fit]")
{
    CHECK(fitsBuildVolume(axisAlignedBox(4, 4, 4), 10, 10, 10));
}

TEST_CASE("fitsBuildVolume: an exact match fits", "[geometry][build_volume_fit]")
{
    CHECK(fitsBuildVolume(axisAlignedBox(5, 5, 5), 10, 10, 10));
}

TEST_CASE("fitsBuildVolume: oversized on any single axis does not fit", "[geometry][build_volume_fit]")
{
    CHECK_FALSE(fitsBuildVolume(axisAlignedBox(6, 4, 4), 10, 10, 10));
    CHECK_FALSE(fitsBuildVolume(axisAlignedBox(4, 6, 4), 10, 10, 10));
    CHECK_FALSE(fitsBuildVolume(axisAlignedBox(4, 4, 6), 10, 10, 10));
}

TEST_CASE("fitsBuildVolume: sorts both triples, does not care which axis is which", "[geometry][build_volume_fit]")
{
    // A 15mm box fits a 20x10x10 build volume once reordered (15 against the
    // 20 slot), even though the box's own X axis (15) is longer than the
    // build volume's own X (20 in this call, but a caller could pass the
    // dimensions in any order): the test is about matching the SHAPE of the
    // box to the SHAPE of the volume, not a fixed per-axis assignment.
    CHECK(fitsBuildVolume(axisAlignedBox(7.5, 5, 5), 20, 10, 10));
    CHECK(fitsBuildVolume(axisAlignedBox(5, 7.5, 5), 20, 10, 10));
    CHECK(fitsBuildVolume(axisAlignedBox(5, 5, 7.5), 20, 10, 10));
}

TEST_CASE("fitsBuildVolume: rejects a non-positive maximum dimension", "[geometry][build_volume_fit]")
{
    const auto box = axisAlignedBox(4, 4, 4);
    CHECK_THROWS_AS(fitsBuildVolume(box, 0.0, 10, 10), std::invalid_argument);
    CHECK_THROWS_AS(fitsBuildVolume(box, 10, -1.0, 10), std::invalid_argument);
}
