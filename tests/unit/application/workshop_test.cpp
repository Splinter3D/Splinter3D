#include "application/service/workshop.hpp"
#include "geometry/section/mesh.hpp"
#include "platform/threading/dispatcher.hpp"
#include "support/meshes.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <optional>

using application::service::BedShape;
using application::service::Box3;
using application::service::BuildVolume;
using application::service::Footprint;
using application::service::groundOf;
using application::service::seatOf;
using application::service::Support;
using application::service::Transform;
using application::service::Vec3;
using application::service::workshopFor;
using application::service::WorkshopPlan;
using Catch::Approx;
using geometry::section::toShape;
using tests::support::makeBox;

namespace
{
    Box3 box(double x, double y, double z, const Vec3& at = {})
    {
        Box3 made;
        made.add(at);
        made.add(at + Vec3{x, y, z});
        return made;
    }

    constexpr BuildVolume kPrinter{.width = 220.0, .depth = 210.0, .height = 250.0};
} // namespace

TEST_CASE("Workshop: models stand on what suits their size", "[unit][application][workshop]")
{
    CHECK(workshopFor({}, kPrinter, false).support == Support::Plate); // waits for one
    CHECK(workshopFor(box(5.0, 5.0, 5.0), kPrinter, false).support == Support::Plate);
    CHECK(workshopFor(box(220.0, 210.0, 250.0), kPrinter, false).support == Support::Plate); // as large as it prints
    CHECK(workshopFor(box(230.0, 100.0, 100.0), kPrinter, false).support == Support::Desk);
    CHECK(workshopFor(box(300.0, 300.0, 1100.0), kPrinter, false).support == Support::Pedestal);
    CHECK(workshopFor(box(2500.0, 1000.0, 500.0), kPrinter, false).support == Support::Floor);

    const WorkshopPlan plate = workshopFor({}, {.width = 300.0, .depth = 300.0, .height = 400.0, .shape = BedShape::Round}, true);
    CHECK(plate.top.x == 300.0);
    CHECK(plate.isRound);
    CHECK(plate.isEvening);

    // No desk holds the plate of a very large printer.
    CHECK(workshopFor(box(100.0, 100.0, 100.0), {.width = 1000.0, .depth = 1000.0, .height = 1000.0}, false).support == Support::Desk);
}

TEST_CASE("Workshop: a room is as large as the models need", "[unit][application][workshop]")
{
    const WorkshopPlan large = workshopFor(box(9000.0, 4000.0, 7000.0), kPrinter, false);
    CHECK(large.support == Support::Floor);
    CHECK(large.room.x > 2.0 * 9000.0);
    CHECK(large.room.y > 1.5 * 4000.0);
    CHECK(large.room.z > 7000.0);
    // Not another one for every millimeter.
    CHECK(workshopFor(box(9020.0, 4010.0, 7010.0), kPrinter, false) == large);

    const WorkshopPlan pedestal = workshopFor(box(600.0, 300.0, 1200.0), kPrinter, false);
    CHECK(pedestal.top.x > 600.0);
    CHECK(pedestal.height > 0.0);
}

TEST_CASE("Workshop: models stay where they are, and the room goes under them", "[unit][application][workshop]")
{
    const Box3         models = box(100.0, 60.0, 50.0, {1000.0, 2000.0, -40.0});
    const WorkshopPlan plan   = workshopFor(models, kPrinter, false);
    const Vec3         seat   = seatOf(models, plan);
    CHECK(seat.x == Approx(1050.0));
    CHECK(seat.y == Approx(2030.0));
    CHECK(seat.z == Approx(-40.0)); // under the lowest point

    // Moved on the plate: the room stays.
    const Vec3 after = seatOf(box(100.0, 60.0, 50.0, {1040.0, 2010.0, -10.0}), plan, seat);
    CHECK(after.x == seat.x);
    CHECK(after.y == seat.y);
    CHECK(after.z == Approx(-10.0));
    // Moved off the plate: it follows.
    CHECK(seatOf(box(100.0, 60.0, 50.0, {1500.0, 2000.0, 0.0}), plan, seat).x == Approx(1550.0));
    // Nothing left: it does not jump either.
    CHECK(seatOf({}, plan, seat) == seat);

    const Box3 ground = groundOf(plan);
    CHECK(ground.size().x == 220.0);
    CHECK(ground.size().y == 210.0);
}

TEST_CASE("Workshop: a footprint is what a model covers, and how high it is there", "[unit][application][workshop]")
{
    // A table: a top from 90 to 100 high, on one leg at its lowest corner.
    const auto shape = toShape(tests::support::combine({makeBox({0, 0, 90}, {100, 60, 100}), makeBox({0, 0, 0}, {20, 20, 80})}));
    const auto of    = [&](const Transform& transform) {
        return platform::threading::Dispatcher::getInstance().run("test.footprint", [&] { return application::service::footprintsOf({{shape, transform}}).front(); });
    };

    const Footprint print = of({.moveX = 500.0}); // where it was moved to does not count
    CHECK(print.box.min.x == Approx(0.0).margin(1e-3));
    CHECK(print.box.max.x == Approx(100.0).margin(1e-3));
    CHECK(print.at(10.0, 10.0) == Approx(0.0F).margin(1e-3));
    CHECK(print.at(60.0, 40.0) == Approx(90.0F).margin(1e-3));
    CHECK(print.at(-5.0, 10.0) == Footprint::kNothing);

    const Footprint turned = of({.rotateX = 180.0}); // upside down: lies on its top
    CHECK(turned.at(60.0, -40.0) == Approx(-100.0F).margin(1e-3));
    CHECK(turned.at(10.0, -10.0) == Approx(-100.0F).margin(1e-3));
}
