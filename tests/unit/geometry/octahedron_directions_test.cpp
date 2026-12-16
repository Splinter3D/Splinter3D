#include "geometry/occt/octahedron_directions.hpp"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <cmath>

using geometry::occt::octahedronDirections;

TEST_CASE("octahedronDirections: gives exactly 129 directions", "[geometry][octahedron_directions]")
{
    // The report's own count for 3 subdivisions of an octahedron, kept one
    // per antipodal pair - never hardcoded in the implementation, so this
    // is a real check of the construction, not a tautology.
    CHECK(octahedronDirections().size() == 129);
}

TEST_CASE("octahedronDirections: every direction is a genuine unit vector", "[geometry][octahedron_directions]")
{
    for (const gp_Dir& direction : octahedronDirections())
    {
        const double length = std::sqrt(direction.X() * direction.X() + direction.Y() * direction.Y() + direction.Z() * direction.Z());
        CHECK_THAT(length, Catch::Matchers::WithinAbs(1.0, 1e-9));
    }
}

TEST_CASE("octahedronDirections: no two directions are duplicates or antipodal to each other",
          "[geometry][octahedron_directions]")
{
    const auto& directions = octahedronDirections();
    for (std::size_t i = 0; i < directions.size(); ++i)
        for (std::size_t j = i + 1; j < directions.size(); ++j)
        {
            CHECK_FALSE(directions[i].IsEqual(directions[j], 1e-6));
            CHECK_FALSE(directions[i].IsEqual(directions[j].Reversed(), 1e-6));
        }
}

TEST_CASE("octahedronDirections: keeps exactly one of each base octahedron vertex's antipodal pair",
          "[geometry][octahedron_directions]")
{
    // +X is encountered (and kept) before -X ever is, by construction order -
    // pinning this down turns "some arbitrary one of each pair" into a
    // concrete, checkable fact rather than just trusting the dedup logic.
    const auto& directions = octahedronDirections();
    const bool  hasPlusX   = std::find_if(directions.begin(), directions.end(),
                                          [](const gp_Dir& d) { return d.IsEqual(gp_Dir(1, 0, 0), 1e-9); }) != directions.end();
    const bool  hasMinusX  = std::find_if(directions.begin(), directions.end(),
                                          [](const gp_Dir& d) { return d.IsEqual(gp_Dir(-1, 0, 0), 1e-9); }) != directions.end();
    CHECK(hasPlusX);
    CHECK_FALSE(hasMinusX);
}

TEST_CASE("octahedronDirections: returns the same cached set on every call", "[geometry][octahedron_directions]")
{
    CHECK(&octahedronDirections() == &octahedronDirections());
}
