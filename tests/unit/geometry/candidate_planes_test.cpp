#include "geometry/occt/candidate_planes.hpp"
#include "geometry/occt/grid_split.hpp"

#include <Bnd_OBB.hxx>
#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>
#include <stdexcept>

using geometry::occt::candidatePlanes;
using geometry::occt::GridPlane;

namespace
{
    Bnd_OBB axisAlignedBox(double hx, double hy, double hz)
    {
        return Bnd_OBB(gp_Pnt(0, 0, 0), gp_Dir(1, 0, 0), gp_Dir(0, 1, 0), gp_Dir(0, 0, 1), hx, hy, hz);
    }

    int countOnAxis(const std::vector<GridPlane>& planes, GridPlane::Axis axis)
    {
        return static_cast<int>(
            std::count_if(planes.begin(), planes.end(), [axis](const GridPlane& p) { return p.axis == axis; }));
    }
} // namespace

TEST_CASE("candidatePlanes: evenly spaced interior candidates per axis", "[geometry][candidate_planes]")
{
    // Half-size 15 (full 30), step 10: interior offsets -5 and 5 only (a
    // candidate landing exactly on +-15, the piece's own edge, is excluded).
    const auto planes = candidatePlanes(axisAlignedBox(15, 15, 15), 10);

    REQUIRE(countOnAxis(planes, GridPlane::Axis::X) == 2);
    REQUIRE(countOnAxis(planes, GridPlane::Axis::Y) == 2);
    REQUIRE(countOnAxis(planes, GridPlane::Axis::Z) == 2);
}

TEST_CASE("candidatePlanes: no candidate fits a too-thin axis", "[geometry][candidate_planes]")
{
    const auto planes = candidatePlanes(axisAlignedBox(2, 15, 2), 10);

    CHECK(countOnAxis(planes, GridPlane::Axis::X) == 0);
    REQUIRE(countOnAxis(planes, GridPlane::Axis::Y) == 2);
    CHECK(countOnAxis(planes, GridPlane::Axis::Z) == 0);
}

TEST_CASE("candidatePlanes: rejects a non-positive step", "[geometry][candidate_planes]")
{
    const auto box = axisAlignedBox(10, 10, 10);
    CHECK_THROWS_AS(candidatePlanes(box, 0.0), std::invalid_argument);
    CHECK_THROWS_AS(candidatePlanes(box, -1.0), std::invalid_argument);
}
