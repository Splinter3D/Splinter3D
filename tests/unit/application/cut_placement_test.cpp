#include "application/service/cut_placement.hpp"

#include <array>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstddef>

using application::service::Box3;
using application::service::crosses;
using application::service::CutPlacement;
using application::service::Plane;
using application::service::Transform;
using application::service::Vec3;
using Catch::Approx;

namespace
{
    const Box3 kBox{{0, 10, 20}, {100, 40, 60}};
}

TEST_CASE("Cut placement: starts across the longest side, in the middle", "[application][section]")
{
    const auto placement = CutPlacement::across(kBox);
    CHECK(placement.axis == 0);
    CHECK(placement.position == 50.0);
    CHECK(placement.plane(kBox).normal == Vec3{1, 0, 0}); // to the last bit
    CHECK(placement.plane(kBox).offset == 50.0);
    CHECK(placement.center(kBox) == Vec3{50, 25, 40});

    CHECK(CutPlacement::across(kBox, 2).plane(kBox).normal == Vec3{0, 0, 1});
    CHECK(CutPlacement::across(kBox, 1).position == 25.0);
}

TEST_CASE("Cut placement: tilts around the two other axes", "[application][section]")
{
    for (const std::size_t axis : {std::size_t{0}, std::size_t{1}, std::size_t{2}})
    {
        auto placement    = CutPlacement::across(kBox, axis);
        placement.tilts   = {30.0, 0.0};
        const Vec3 first  = placement.normal();
        placement.tilts   = {0.0, -45.0};
        const Vec3 second = placement.normal();
        const auto cosine = [](double degrees) { return std::cos(degrees * 3.14159265358979 / 180.0); };
        CHECK(first[axis] == Approx(cosine(30)));
        CHECK(first[(axis + 1) % 3] == Approx(0.0).margin(1e-12)); // what it turns around
        CHECK(second[axis] == Approx(cosine(45)));
        CHECK(second[(axis + 2) % 3] == Approx(0.0).margin(1e-12));
        placement.tilts = {CutPlacement::kMostTilt, -CutPlacement::kMostTilt};
        CHECK(length(placement.normal()) == Approx(1.0));
        CHECK(placement.normal()[axis] > 0.2);
        // However tilted, it goes through the same point.
        CHECK(placement.plane(kBox).distance(placement.center(kBox)) == Approx(0.0).margin(1e-9));
    }
}

TEST_CASE("Cut placement: moves to a point, no further than the box", "[application][section]")
{
    auto placement = CutPlacement::across(kBox, 2);
    placement.moveTo({999, 999, 33}, kBox);
    CHECK(placement.position == Approx(33.0));
    placement.moveTo({0, 0, 900}, kBox);
    CHECK(placement.position == Approx(60.0));

    placement.tilts = {0.0, 40.0};
    placement.moveTo({10, 20, 30}, kBox);
    CHECK(placement.plane(kBox).distance({10, 20, 30}) == Approx(0.0).margin(1e-9));
    // At the ends of its range, it touches the last corner.
    const auto [low, high] = placement.range(kBox);
    for (const double end : {low, high})
    {
        placement.position = end;
        double nearest     = 1e9;
        for (const double x : {0.0, 100.0})
            for (const double y : {10.0, 40.0})
                for (const double z : {20.0, 60.0})
                    nearest = std::min(nearest, std::abs(placement.plane(kBox).distance({x, y, z})));
        CHECK(nearest == Approx(0.0).margin(1e-9));
    }
}

TEST_CASE("Cut placement: is drawn a little larger than what it cuts", "[application][section]")
{
    auto placement = CutPlacement::across(kBox, 2);
    Box3 drawn;
    for (const Vec3& corner : placement.outline(kBox))
        drawn.add(corner);
    CHECK(drawn.min.z == Approx(40.0));
    CHECK(drawn.max.z == Approx(40.0));
    CHECK((drawn.min.x < -1.0 && drawn.max.x > 101.0 && drawn.min.y < 9.0 && drawn.max.y > 41.0));
    CHECK(drawn.size().x < 130.0);

    placement.tilts    = {20.0, -35.0};
    const auto corners = placement.outline(kBox);
    for (const Vec3& corner : corners)
        CHECK(placement.plane(kBox).distance(corner) == Approx(0.0).margin(1e-9));
    CHECK(dot(corners[1] - corners[0], corners[2] - corners[1]) == Approx(0.0).margin(1e-6));
}

TEST_CASE("Cut placement: tells which models it goes through", "[application][section]")
{
    const Box3  box{{0, 0, 0}, {100, 10, 10}};
    const Plane plane{{1, 0, 0}, 50.0};
    CHECK(crosses(plane, box, {}));
    CHECK_FALSE(crosses(plane, box, Transform{.moveX = 60}));
    CHECK_FALSE(crosses(plane, box, Transform{.moveX = 20, .rotateZ = 90})); // now along Y
    CHECK(crosses(plane, box, Transform{.moveX = 20, .rotateZ = 45}));
}
