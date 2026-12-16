#include "geometry/occt/principal_axes.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <cmath>
#include <gp_Ax1.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>
#include <stdexcept>

using Catch::Matchers::WithinAbs;
using geometry::occt::PrincipalAxes;
using geometry::occt::principalAxesOf;

namespace
{
    // A box's 8 corners, centered on the origin, are symmetric under every
    // sign flip: cross terms of the covariance matrix cancel exactly, so
    // for distinct half-sizes (no repeated eigenvalue) the 3 eigenvectors
    // come out exactly the box's own 3 local axes - a clean, unambiguous
    // case to check principalAxesOf() against, unlike a cube's (every
    // half-size equal - see the dedicated degenerate-case test below).
    std::vector<gp_Pnt> boxCorners(double hx, double hy, double hz, const gp_Trsf& transform)
    {
        std::vector<gp_Pnt> corners;
        for (double sx : {-hx, hx})
            for (double sy : {-hy, hy})
                for (double sz : {-hz, hz})
                {
                    gp_Pnt corner(sx, sy, sz);
                    corner.Transform(transform);
                    corners.push_back(corner);
                }
        return corners;
    }

    // True if `axis` matches one of `candidates` up to sign, within `tol` on
    // the dot product's absolute value - the natural notion of "found this
    // direction" when PCA's own output order carries no meaning.
    bool matchesOneOf(const gp_Dir& axis, const std::vector<gp_Dir>& candidates, double tol = 1e-6)
    {
        for (const gp_Dir& candidate : candidates)
            if (std::abs(axis.Dot(candidate)) > 1.0 - tol)
                return true;
        return false;
    }
} // namespace

TEST_CASE("principalAxesOf: rejects an empty point set", "[geometry][principal_axes]")
{
    CHECK_THROWS_AS(principalAxesOf({}), std::invalid_argument);
}

TEST_CASE("principalAxesOf: every result is a genuine unit vector", "[geometry][principal_axes]")
{
    const auto points = boxCorners(4, 2, 1, gp_Trsf());
    const auto axes   = principalAxesOf(points);

    for (const gp_Dir& axis : {axes.first, axes.second, axes.third})
    {
        const double length = std::sqrt(axis.X() * axis.X() + axis.Y() * axis.Y() + axis.Z() * axis.Z());
        CHECK_THAT(length, WithinAbs(1.0, 1e-9));
    }
}

TEST_CASE("principalAxesOf: the 3 results are mutually orthogonal", "[geometry][principal_axes]")
{
    const auto points = boxCorners(4, 2, 1, gp_Trsf());
    const auto axes   = principalAxesOf(points);

    CHECK_THAT(axes.first.Dot(axes.second), WithinAbs(0.0, 1e-9));
    CHECK_THAT(axes.second.Dot(axes.third), WithinAbs(0.0, 1e-9));
    CHECK_THAT(axes.third.Dot(axes.first), WithinAbs(0.0, 1e-9));
}

TEST_CASE("principalAxesOf: recovers an axis-aligned box's own 3 axes exactly",
          "[geometry][principal_axes]")
{
    // Distinct half-sizes (4, 2, 1): no repeated eigenvalue, so there is
    // exactly one correct answer, up to each axis's sign.
    const auto points = boxCorners(4, 2, 1, gp_Trsf());
    const auto axes   = principalAxesOf(points);

    const std::vector<gp_Dir> expected{gp_Dir(1, 0, 0), gp_Dir(0, 1, 0), gp_Dir(0, 0, 1)};
    CHECK(matchesOneOf(axes.first, expected));
    CHECK(matchesOneOf(axes.second, expected));
    CHECK(matchesOneOf(axes.third, expected));
}

TEST_CASE("principalAxesOf: recovers a rotated box's own 3 axes, not the world's",
          "[geometry][principal_axes]")
{
    gp_Trsf transform;
    transform.SetRotation(gp_Ax1(gp_Pnt(0, 0, 0), gp_Dir(1, 1, 1)), 0.6);
    transform.SetTranslationPart(gp_Vec(100, -50, 7)); // PCA must not care where the box actually sits.

    const auto points = boxCorners(4, 2, 1, transform);
    const auto axes   = principalAxesOf(points);

    const gp_Trsf rotationOnly = [&] {
        gp_Trsf t;
        t.SetRotation(gp_Ax1(gp_Pnt(0, 0, 0), gp_Dir(1, 1, 1)), 0.6);
        return t;
    }();
    std::vector<gp_Dir> expected{gp_Dir(1, 0, 0), gp_Dir(0, 1, 0), gp_Dir(0, 0, 1)};
    for (gp_Dir& direction : expected)
        direction.Transform(rotationOnly);

    CHECK(matchesOneOf(axes.first, expected));
    CHECK(matchesOneOf(axes.second, expected));
    CHECK(matchesOneOf(axes.third, expected));
    // Not the untransformed world axes - otherwise this would pass by
    // accident even if the rotation were silently ignored.
    const std::vector<gp_Dir> worldAxes{gp_Dir(1, 0, 0), gp_Dir(0, 1, 0), gp_Dir(0, 0, 1)};
    CHECK_FALSE((matchesOneOf(axes.first, worldAxes) && matchesOneOf(axes.second, worldAxes) && matchesOneOf(axes.third, worldAxes)));
}

TEST_CASE("principalAxesOf: a perfectly symmetric point set still returns 3 valid orthogonal axes",
          "[geometry][principal_axes]")
{
    // A cube's 8 corners: every half-size equal, so every eigenvalue is
    // equal too - there is no preferred orientation to recover (see the
    // header comment), but the result must still be a valid orthonormal
    // triad, not garbage or a crash.
    const auto points = boxCorners(3, 3, 3, gp_Trsf());
    const auto axes   = principalAxesOf(points);

    CHECK_THAT(axes.first.Dot(axes.second), WithinAbs(0.0, 1e-6));
    CHECK_THAT(axes.second.Dot(axes.third), WithinAbs(0.0, 1e-6));
    CHECK_THAT(axes.third.Dot(axes.first), WithinAbs(0.0, 1e-6));
}

TEST_CASE("principalAxesOf: a single point (zero variance) still returns 3 valid orthogonal axes",
          "[geometry][principal_axes]")
{
    const auto axes = principalAxesOf({gp_Pnt(5, -3, 2)});

    CHECK_THAT(axes.first.Dot(axes.second), WithinAbs(0.0, 1e-9));
    CHECK_THAT(axes.second.Dot(axes.third), WithinAbs(0.0, 1e-9));
    CHECK_THAT(axes.third.Dot(axes.first), WithinAbs(0.0, 1e-9));
}
