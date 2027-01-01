#include "geometry/section/cut.hpp"
#include "geometry/section/stress.hpp"
#include "geometry/section/voxels.hpp"
#include "support/meshes.hpp"

#include <algorithm>
#include <array>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <numbers>
#include <numeric>
#include <thread>
#include <vector>

using namespace geometry::section;
using Catch::Approx;
using tests::support::combine;
using tests::support::insideOut;
using tests::support::makeBox;
using tests::support::makeSphere;
using tests::support::revolve;

namespace
{
    double solidIn(const Voxels& voxels)
    {
        return std::accumulate(voxels.filled.begin(), voxels.filled.end(), 0.0) * voxels.cell * voxels.cell * voxels.cell;
    }

    Voxels voxelsOf(const Mesh& mesh, double cell)
    {
        Voxels voxels = Voxels::covering(bounds(mesh), cell);
        voxels.add(mesh, {});
        return voxels;
    }

    // A beam along X, 120 mm long and 20 mm wide and high, held by its end at x = 0.
    constexpr double kLong = 120.0;
    constexpr double kWide = 20.0;

    Mesh beam()
    {
        return makeBox({0, -kWide / 2, -kWide / 2}, {kLong, kWide / 2, kWide / 2});
    }

    Loads atItsEnd(const Vec3& newtons)
    {
        return {.forces = {{{kLong, 0, 0}, newtons}}, .held = {}, .weight = false, .down = {-1, 0, 0}};
    }

    // Turned so that no side is along the grid.
    Vec3 askew(const Vec3& p)
    {
        const Vec3 q{p.x * std::cos(0.5) + p.z * std::sin(0.5), p.y, p.z * std::cos(0.5) - p.x * std::sin(0.5)};
        return {q.x * std::cos(0.6) - q.y * std::sin(0.6), q.x * std::sin(0.6) + q.y * std::cos(0.6), q.z};
    }

    Mesh askew(Mesh mesh)
    {
        std::ranges::transform(mesh.vertices, mesh.vertices.begin(), [](const Vec3& p) { return askew(p); });
        return mesh;
    }

    // A tube along X, from 0 to kLong.
    Mesh tube(double radius, double hole)
    {
        Mesh mesh = revolve({{hole, 0}, {radius, 0}, {radius, kLong}, {hole, kLong}}, 64);
        std::ranges::transform(mesh.vertices, mesh.vertices.begin(), [](const Vec3& p) { return Vec3{p.z, p.y, -p.x}; });
        return mesh;
    }

    // A strip along X, 120 x 40 x 8 mm, with a round hole of 10 mm in its middle.
    Mesh stripWithHole()
    {
        constexpr std::uint32_t kCount = 64;
        Mesh                    mesh;
        const auto              around = [](std::uint32_t i) { return 2.0 * std::numbers::pi * static_cast<double>(i) / kCount; };
        for (const double z : {0.0, 8.0})
        {
            for (std::uint32_t i = 0; i < kCount; ++i)
                mesh.vertices.push_back({60.0 + 5.0 * std::cos(around(i)), 5.0 * std::sin(around(i)), z});
            for (std::uint32_t i = 0; i < kCount; ++i)
            {
                const double c     = std::cos(around(i));
                const double s     = std::sin(around(i));
                const double reach = std::min(60.0 / std::max(std::abs(c), 1e-9), 20.0 / std::max(std::abs(s), 1e-9));
                mesh.vertices.push_back({60.0 + reach * c, reach * s, z});
            }
        }
        const auto quad = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d) {
            mesh.triangles.push_back({{a, b, c}});
            mesh.triangles.push_back({{a, c, d}});
        };
        constexpr std::uint32_t kUp = 2 * kCount;
        for (std::uint32_t i = 0; i < kCount; ++i)
        {
            const std::uint32_t j = (i + 1) % kCount;
            quad(kUp + i, kUp + kCount + i, kUp + kCount + j, kUp + j);
            quad(i, j, kCount + j, kCount + i);
            quad(kCount + i, kCount + j, kUp + kCount + j, kUp + kCount + i);
            quad(j, i, kUp + i, kUp + j);
        }
        return mesh;
    }

    // What the last parts do to the first ones, around a point.
    struct Sum
    {
        Vec3 force;
        Vec3 moment;

        Sum(const PartLoad& load, const Vec3& around)
        {
            for (const Force& f : load.on)
            {
                force  = force + f.newtons;
                moment = moment + cross(f.at - around, f.newtons);
            }
        }
    };
} // namespace

TEST_CASE("Section voxels: hold as much as the mesh", "[geometry][section]")
{
    CHECK(solidIn(voxelsOf(makeBox({1, 2, 3}, {31, 22, 13}), 1.7)) == Approx(6000.0).epsilon(0.02));
    const double ball = 4.0 / 3.0 * std::numbers::pi * 8000.0;
    CHECK(solidIn(voxelsOf(makeSphere({7, -3, 2}, 20.0), 2.0)) == Approx(ball).epsilon(0.02));

    // A cavity is empty, and what overlaps counts once.
    const auto hollow = combine({makeBox({0, 0, 0}, {40, 40, 40}), insideOut(makeBox({10, 10, 10}, {30, 30, 30}))});
    CHECK(solidIn(voxelsOf(hollow, 2.0)) == Approx(64000.0 - 8000.0).epsilon(0.01));
    const auto overlapping = combine({makeBox({0, 0, 0}, {40, 40, 40}), makeBox({20, 0, 0}, {60, 40, 40})});
    CHECK(solidIn(voxelsOf(overlapping, 2.0)) == Approx(96000.0).epsilon(0.01));
}

TEST_CASE("Section voxels: lines right through edges and corners are not lost", "[geometry][section]")
{
    // With cells of 3 mm, lines are 1 mm apart, through 0.5, 1.5... where every edge and diagonal of these boxes is.
    const auto mesh = makeBox({0.5, 0.5, 0}, {30.5, 30.5, 30});
    Voxels     voxels;
    voxels.cell = 3.0;
    voxels.size = {11, 11, 10};
    voxels.filled.assign(voxels.count(), 0.0F);
    voxels.add(mesh, {});
    CHECK(solidIn(voxels) == Approx(27000.0).epsilon(1e-5));
}

TEST_CASE("Section stress: a beam bends as in the books", "[geometry][section]")
{
    const Material    plastic;
    const double      push    = 100.0;
    const double      inertia = kWide * kWide * kWide * kWide / 12.0;
    const StressField field(beam(), atItsEnd({0, 0, -push}), plastic, {}, 40'000);
    CHECK_FALSE(field.isLoose());
    CHECK(field.isSure());
    CHECK(field.steps() < 25); // it took 107 without coarser grids to guess from

    // Halfway: bent only, and sheared.
    const double halfway = push * kLong / 2.0 * (kWide / 2.0) / inertia;
    CHECK(field.at({kLong / 2, 0, kWide / 2}) == Approx(halfway).epsilon(0.03));
    CHECK(field.at({kLong / 2, 0, -kWide / 2}) == Approx(halfway).epsilon(0.03));
    // Sheared, less in the middle of a square than on its sides (Timoshenko).
    CHECK(field.at({kLong / 2, 0, 0}) == Approx(0.92 * 1.5 * push / (kWide * kWide) * std::numbers::sqrt3).epsilon(0.03));
    CHECK(field.worst() == Approx(2.0 * halfway).epsilon(0.1));
    CHECK(field.worstAt().x < 0.1 * kLong);
    CHECK(field.around(field.worstAt()) == Approx(field.worst()));                                               // shows even between nodes
    CHECK(field.around(field.worstAt() + Vec3{0.4 * field.cell(), 0, 0}) == Approx(field.worst()).epsilon(0.1)); // a little less, for cubes not to show
    CHECK(field.around({kLong / 2, 0, 0}) >= field.at({kLong / 2, 0, 0}));
    CHECK(field.around(field.worstAt() + Vec3{4.0 * field.cell(), 0, 0}) < 0.99 * field.worst());
    CHECK(field.around({kLong / 2, 0, 50}) == 0.0);
    CHECK(field.worstAcross(0, kLong / 2, bounds(beam())) == Approx(halfway).epsilon(0.05));
    CHECK(field.worstAcross(0, kLong / 2, {{0, -5, -2}, {kLong, 5, 2}}) < 0.4 * halfway);
    CHECK(field.at({kLong / 2, 0, 50}) == 0.0);

    const double shearing = plastic.stiffness / (2.0 * (1.0 + plastic.poisson));
    const double sag      = push * kLong * kLong * kLong / (3.0 * plastic.stiffness * inertia) + 1.2 * push * kLong / (shearing * kWide * kWide);
    CHECK(field.displacementAt({kLong, 0, 0}).z == Approx(-sag).epsilon(0.03));
}

TEST_CASE("Section stress: walls around a softer inside", "[geometry][section][infill]")
{
    constexpr double kWall  = 2.0;
    const double     push   = 100.0;
    const auto       fourth = [](double side) { return side * side * side * side / 12.0; };
    Material         plastic;
    plastic.core = {.stiffness = LayeredStiffness::even(0.1, plastic.poisson), .plastic = 0.2, .walls = kWall, .caps = 0.8};
    // As much as if the inside was a tenth as wide.
    const double      inertia = fourth(kWide) - 0.9 * fourth(kWide - 2.0 * kWall);
    const double      halfway = push * kLong / 2.0 * (kWide / 2.0) / inertia;
    const StressField field(beam(), atItsEnd({0, 0, -push}), plastic, {}, 40'000);
    CHECK(field.isSure());
    CHECK(field.at({kLong / 2, 0, kWide / 2}) == Approx(halfway).epsilon(0.05));
    const double shearing = plastic.stiffness / (2.0 * (1.0 + plastic.poisson));
    const double sag      = push * kLong * kLong * kLong / (3.0 * plastic.stiffness * inertia) + push * kLong / (shearing * 2.0 * kWall * kWide);
    CHECK(field.displacementAt({kLong, 0, 0}).z == Approx(-sag).epsilon(0.05));

    // However soft the inside is, it is no worse than without.
    plastic.core = {.stiffness = LayeredStiffness::even(0.001, plastic.poisson), .plastic = 0.2, .walls = kWall, .caps = 0.8};
    const StressField soft(beam(), atItsEnd({0, 0, -push}), plastic, {}, 40'000);

    // Nothing inside: a tube.
    plastic.core = {.stiffness = {}, .plastic = 0.0, .walls = kWall, .caps = 0.0};
    const StressField tube(beam(), atItsEnd({0, 0, -push}), plastic, {}, 40'000);
    CHECK(tube.at({kLong / 2, 0, kWide / 2}) == Approx(push * kLong / 2.0 * (kWide / 2.0) / (fourth(kWide) - fourth(kWide - 2.0 * kWall))).epsilon(0.06));
    CHECK(tube.at({kLong / 2, 0, 0}) == 0.0);
    CHECK(soft.worst() < 1.05 * tube.worst());
    CHECK(soft.worst() > field.worst());

    // Half the plastic is half the weight.
    Loads weight = atItsEnd({});
    weight.forces.clear();
    weight.weight = true;
    const StressField heavy(beam(), weight, Material{}, {}, 8000);
    plastic.core = {.stiffness = LayeredStiffness::even(1.0, plastic.poisson), .plastic = 0.5, .walls = 0.0, .caps = 0.0};
    const StressField light(beam(), weight, plastic, {}, 8000);
    CHECK(light.displacementAt({kLong, 0, 0}).x == Approx(0.5 * heavy.displacementAt({kLong, 0, 0}).x).epsilon(3e-3));
}

TEST_CASE("Layered stiffness: as the way it goes up is turned", "[geometry][section][infill]")
{
    constexpr double kPoisson = 0.35;
    const Vec3       aslant   = askew(Vec3{0, 0, 1});
    const auto       even     = LayeredStiffness::even(0.1, kPoisson);
    CHECK(even.share(kPoisson) == Approx(0.1));
    CHECK(even.pulledUp() == Approx(0.1));
    CHECK(even.pulledAside() == Approx(0.1));
    const LayeredStiffness layered{.aside = 0.08, .across = 0.03, .between = 0.02, .up = 0.2, .slide = 0.04};
    const auto             upright = layered.elasticity({0, 0, 1});
    const auto             lying   = layered.elasticity({1, 0, 0});
    const auto             any     = layered.elasticity(aslant);
    for (std::size_t i = 0; i < 6; ++i)
        for (std::size_t j = 0; j < 6; ++j)
        {
            CHECK(even.elasticity(aslant)[i][j] == Approx(even.elasticity({0, 0, 1})[i][j]).margin(1e-12));
            CHECK(any[i][j] == Approx(any[j][i]).margin(1e-12));
        }
    CHECK(upright[0][0] == Approx(0.08));
    CHECK(upright[0][1] == Approx(0.03));
    CHECK(upright[0][2] == Approx(0.02));
    CHECK(upright[2][2] == Approx(0.2));
    CHECK(upright[3][3] == Approx(0.025)); // within a layer
    CHECK(upright[4][4] == Approx(0.04));
    CHECK(lying[0][0] == Approx(0.2));
    CHECK(lying[1][2] == Approx(0.03));
    CHECK(lying[4][4] == Approx(0.025));
    CHECK(LayeredStiffness{}.pulledUp() == 0.0);
    CHECK(LayeredStiffness{}.pulledAside() == 0.0);
}

TEST_CASE("Section stress: what is inside gives more one way than another", "[geometry][section][infill]")
{
    // Nothing but infill, pulled along the way it is printed, then across it.
    Material plastic;
    plastic.core          = {.stiffness = {.aside = 0.08, .across = 0.03, .between = 0.02, .up = 0.2, .slide = 0.04}, .plastic = 0.2, .walls = 0.0, .caps = 0.0};
    const auto stretched  = [&](const Loads& loads) { return StressField(beam(), loads, plastic, {}, 8000).displacementAt({90, 0, 0}).x - StressField(beam(), loads, plastic, {}, 8000).displacementAt({30, 0, 0}).x; };
    const auto strainedBy = [&](double stiffness) { return 200.0 * 60.0 / (plastic.stiffness * stiffness * kWide * kWide); };
    Loads      across     = atItsEnd({200, 0, 0});
    across.down           = {0, 0, -1};
    for (const double y : {-7.5, -2.5, 2.5, 7.5})
        for (const double z : {-7.5, -2.5, 2.5, 7.5})
            across.held.push_back({0, y, z});
    CHECK(stretched(atItsEnd({200, 0, 0})) == Approx(strainedBy(plastic.core.stiffness.pulledUp())).epsilon(0.02));
    CHECK(stretched(across) == Approx(strainedBy(plastic.core.stiffness.pulledAside())).epsilon(0.04));
}

TEST_CASE("Section stress: a model stands on all of its base, even if it is not quite flat", "[geometry][section]")
{
    // Scanned models never are. Only its lowest side used to hold: everything went through it.
    Mesh block = makeBox({0, 0, 0}, {60, 60, 100});
    for (Vec3& v : block.vertices)
        if (v.z == 0.0 && v.x == 60.0)
            v.z = 0.4;
    const StressField field(block, {.forces = {{{30, 30, 100}, {0, 0, -1000}}}, .held = {}}, {}, {}, 15'000);
    const double      even = 1000.0 / (60.0 * 60.0);
    CHECK(field.at({10, 30, 20}) == Approx(even).epsilon(0.1));
    CHECK(field.at({50, 30, 20}) == Approx(even).epsilon(0.1));
    CHECK(field.worstAcross(2, 10.0, bounds(block)) < 1.3 * even);
}

TEST_CASE("Section stress: pulled and twisted", "[geometry][section]")
{
    const Material    plastic;
    const StressField pulled(beam(), atItsEnd({200, 0, 0}), plastic, {}, 5000);
    CHECK(pulled.at({kLong / 2, 3, -4}) == Approx(200.0 / (kWide * kWide)).epsilon(0.01));
    CHECK(pulled.displacementAt({kLong / 2, 0, 0}).x == Approx(200.0 * kLong / 2 / (plastic.stiffness * kWide * kWide)).epsilon(0.04)); // what holds it is a third of a cube thick

    // Two forces that only turn: a square bar's stress is highest in the middle of its sides, T / (0.208 a^3).
    Loads twist  = atItsEnd({});
    twist.forces = {{{kLong, kWide / 2, 0}, {0, 0, 50}}, {{kLong, -kWide / 2, 0}, {0, 0, -50}}};
    const StressField twisted(beam(), twist, plastic, {}, 20'000);
    CHECK(twisted.at({kLong / 2, kWide / 2, 0}) == Approx(50.0 * kWide / (0.208 * kWide * kWide * kWide) * std::numbers::sqrt3).epsilon(0.06));
}

TEST_CASE("Section stress: a wall one cube thick still bends", "[geometry][section]")
{
    // 100 x 40 x 4 mm, 4 mm cubes.
    const auto        wall = makeBox({0, 0, 0}, {100, 40, 4});
    const Material    plastic;
    const StressField field(wall, {.forces = {{{100, 20, 2}, {0, 0, -5}}}, .held = {}, .weight = false, .down = {-1, 0, 0}}, plastic, {}, 250);
    REQUIRE(field.cell() == Approx(4.0).epsilon(0.05));
    const double sag = 5.0 * 1e6 / (3.0 * plastic.stiffness * 40.0 * 64.0 / 12.0);
    CHECK(field.displacementAt({100, 20, 2}).z == Approx(-sag).epsilon(0.15));
}

TEST_CASE("Section stress: the same whatever way the grid cuts the model", "[geometry][section]")
{
    // Steps along slopes used to make beams bend a fifth too much, and to show strains that are not there.
    const double push   = 100.0;
    const Loads  loads  = {.forces = {{askew(Vec3{kLong, 0, 0}), askew(Vec3{0, 0, -push})}}, .held = {}, .weight = false, .down = askew(Vec3{-1, 0, 0})};
    const auto   expect = [&](const Mesh& mesh, double inertia) {
        const Material    plastic;
        const StressField field(askew(mesh), loads, plastic, {}, 15'000);
        const double      halfway = push * kLong / 2.0 * 10.0 / inertia;
        CHECK(field.at(askew(Vec3{kLong / 2, 0, 10})) == Approx(halfway).epsilon(0.05));
        CHECK(field.at(askew(Vec3{kLong / 2, 0, -10})) == Approx(halfway).epsilon(0.05));
        // All along, not only on average.
        for (double x = 30.0; x < 90.0; x += 0.7)
            CHECK(field.at(askew(Vec3{x, 0, 10})) == Approx(2.0 * halfway * (1.0 - x / kLong)).epsilon(0.1));
        const double bending = push * kLong * kLong * kLong / (3.0 * plastic.stiffness * inertia);
        CHECK(dot(field.displacementAt(askew(Vec3{kLong, 9, 0})), askew(Vec3{0, 0, -1})) == Approx(bending).epsilon(0.05));
        return field.worst() / (2.0 * halfway);
    };
    CHECK(expect(beam(), kWide * kWide * kWide * kWide / 12.0) == Approx(0.9).epsilon(0.1)); // a little away from where it is held
    (void) expect(tube(10.0, 7.0), std::numbers::pi / 4.0 * (1e4 - 2401.0));
}

TEST_CASE("Section stress: a thin wall across the grid", "[geometry][section]")
{
    // 120 x 30 x 3 mm: about three cubes thick.
    const Mesh        wall = makeBox({0, -15, -1.5}, {kLong, 15, 1.5});
    const Material    plastic;
    const StressField field(askew(wall), {.forces = {{askew(Vec3{kLong, 0, 0}), askew(Vec3{0, 0, -5})}}, .held = {}, .weight = false, .down = askew(Vec3{-1, 0, 0})}, plastic, {}, 15'000);
    const double      inertia = 30.0 * 27.0 / 12.0;
    CHECK(field.at(askew(Vec3{kLong / 2, 0, 1.5})) == Approx(5.0 * 60.0 * 1.5 / inertia).epsilon(0.12));
    CHECK(dot(field.displacementAt(askew(Vec3{kLong, 0, 0})), askew(Vec3{0, 0, -1})) == Approx(5.0 * kLong * kLong * kLong / (3.0 * plastic.stiffness * inertia)).epsilon(0.1));
}

TEST_CASE("Section stress: more beside a hole", "[geometry][section]")
{
    // Pulled with 1600 N: Howland's factor for a hole a quarter as wide as the strip, over what is left beside it.
    Loads loads{.forces = {}, .held = {}, .weight = false, .down = {-1, 0, 0}};
    for (const double y : {-15.0, -5.0, 5.0, 15.0})
        loads.forces.push_back({{119, y, 4}, {400, 0, 0}});
    const StressField field(stripWithHole(), loads, {}, {}, 30'000);
    constexpr double  kFactor = 2.42;
    CHECK(field.worst() == Approx(kFactor * 1600.0 / (30.0 * 8.0)).epsilon(0.12));
    CHECK(field.worstAt().x == Approx(60.0).margin(1.5));
    CHECK(std::abs(field.worstAt().y) == Approx(5.0).margin(1.0));
}

TEST_CASE("Section stress: an arm and what it hangs from", "[geometry][section]")
{
    // An upright and an arm, both 12 mm thick and 20 mm wide; 40 N at 78 mm.
    const std::array<Vec2, 6> outline{{{0, 0}, {12, 0}, {12, 88}, {80, 88}, {80, 100}, {0, 100}}};
    Mesh                      bracket;
    for (const double y : {-10.0, 10.0})
        for (const Vec2& p : outline)
            bracket.vertices.push_back({p.x, y, p.y});
    for (const auto& [a, b, c] : {std::array<std::uint32_t, 3>{0, 1, 2}, {0, 2, 5}, {2, 3, 4}, {2, 4, 5}})
    {
        bracket.triangles.push_back({{a, b, c}});
        bracket.triangles.push_back({{a + 6, c + 6, b + 6}});
    }
    for (std::uint32_t i = 0; i < 6; ++i)
    {
        const std::uint32_t j = (i + 1) % 6;
        bracket.triangles.push_back({{i, i + 6, j + 6}});
        bracket.triangles.push_back({{i, j + 6, j}});
    }
    REQUIRE(volumeOf(bracket) == Approx(40320.0));
    const StressField field(bracket, {.forces = {{{78, 0, 100}, {0, 0, -40}}}, .held = {}}, {}, {}, 15'000);
    const double      bend = 20.0 * 12.0 * 12.0 / 6.0;
    CHECK(field.at({45, 0, 100}) == Approx(40.0 * 33.0 / bend).epsilon(0.05));
    CHECK(field.at({0, 0, 45}) == Approx(40.0 * 72.0 / bend - 40.0 / 240.0).epsilon(0.05));
    CHECK(field.at({12, 0, 45}) == Approx(40.0 * 72.0 / bend + 40.0 / 240.0).epsilon(0.05));
    CHECK(length(field.worstAt() - Vec3{12, field.worstAt().y, 88}) < 2.0); // in the corner between them
}

TEST_CASE("Section stress: what parts do to each other adds up", "[geometry][section]")
{
    const Vec3        push{30, 40, -100};
    const StressField field(beam(), atItsEnd(push), {}, {}, 8000);
    const std::vector parts{makeBox({0, -10, -10}, {33, 10, 10}), makeBox({33, -10, -10}, {81, 10, 10}), makeBox({81, -10, -10}, {kLong, 10, 0}),
                            makeBox({81, -10, 0}, {kLong, 10, 10})};
    const auto        loads = field.between(parts);

    REQUIRE(loads.size() == 4);
    CHECK(loads[0].part == 0);
    CHECK(loads[0].other == 1);
    const Vec3 middle{33, 0, 0};
    const Sum  first(loads[0], middle);
    const Vec3 turning = cross(Vec3{kLong, 0, 0} - middle, push);
    for (std::size_t axis = 0; axis < 3; ++axis)
    {
        CHECK(first.force[axis] == Approx(push[axis]).epsilon(1e-3));
        CHECK(first.moment[axis] == Approx(turning[axis]).margin(1e-3 * length(turning)));
    }
    // The end is in two halves, side by side: both carry some, and all of it together.
    CHECK(loads[1].part == 1);
    CHECK(loads[2].part == 1);
    CHECK(loads[3].part == 2);
    const Vec3 at{81, 0, 0};
    const Sum  low(loads[1], at);
    const Sum  high(loads[2], at);
    const Vec3 both   = low.moment + high.moment;
    const Vec3 needed = cross(Vec3{kLong, 0, 0} - at, push);
    CHECK(low.force.z < 0.0);
    CHECK(high.force.z < 0.0);
    for (std::size_t axis = 0; axis < 3; ++axis)
    {
        CHECK(low.force[axis] + high.force[axis] == Approx(push[axis]).epsilon(1e-3));
        CHECK(both[axis] == Approx(needed[axis]).margin(1e-3 * length(needed)));
    }
}

TEST_CASE("Section stress: a model bears its own weight", "[geometry][section]")
{
    const Material    plastic;
    const auto        column = makeBox({0, 0, 0}, {20, 20, 100});
    const StressField field(column, {.forces = {}, .held = {}, .weight = true}, plastic, {}, 5000);
    const std::vector parts{makeBox({0, 0, 0}, {20, 20, 40}), makeBox({0, 0, 40}, {20, 20, 100})};
    const auto        loads = field.between(parts);
    REQUIRE(loads.size() == 1);
    CHECK(Sum(loads[0], {}).force.z == Approx(-20.0 * 20.0 * 60.0 * plastic.density * kGravity).epsilon(0.01));
}

TEST_CASE("Section stress: held where asked", "[geometry][section]")
{
    // Hanging from two points of its top, pulled down in the middle: half of it on each.
    const auto        bar = makeBox({-60, -10, 0}, {60, 10, 20});
    const StressField field(bar, {.forces = {{{0, 0, 0}, {0, 0, -100}}}, .held = {{-55, 0, 20}, {55, 0, 20}}}, {}, {}, 6000);
    const std::vector parts{makeBox({-60, -10, 0}, {-30, 10, 20}), makeBox({-30, -10, 0}, {30, 10, 20}), makeBox({30, -10, 0}, {60, 10, 20})};
    const auto        loads = field.between(parts);
    REQUIRE(loads.size() == 2);
    const double left  = Sum(loads[0], {}).force.z;
    const double right = -Sum(loads[1], {}).force.z; // known as what the last one does to the middle one
    CHECK(left == Approx(-50.0).epsilon(0.05));      // what is held is a few cubes wide, not the same on both sides
    CHECK(left + right == Approx(-100.0).epsilon(1e-3));
    CHECK(field.displacementAt({0, 0, 10}).z < 0.0);
    CHECK(field.worst() > 0.0);
}

TEST_CASE("Section stress: standing on a tip, a model does not swing around it", "[geometry][section]")
{
    // A cone upside down, its middle beside its tip: nothing but the tip holds it.
    Mesh cone = tests::support::revolve({{0.01, 0}, {15, 40}, {0.01, 40}}, 48);
    for (Vec3& v : cone.vertices)
        v.x += 0.3 * v.z;
    const StressField field(cone, {.forces = {}, .held = {}, .weight = true}, {}, {}, 8000);
    CHECK(field.isSure());
    CHECK(field.steps() < 1000);
    CHECK(length(field.displacementAt({12, 0, 40})) < 5.0); // it leans, as its tip bends
}

TEST_CASE("Section stress: says so when it can't tell", "[geometry][section]")
{
    // A strip that would bend by far more than this can work out.
    const auto  strip = makeBox({0, 0, 0}, {200, 5, 0.6});
    const Loads load{.forces = {{{200, 2.5, 0.3}, {0, 0, -20}}}, .held = {}, .weight = false, .down = {-1, 0, 0}};
    CHECK_FALSE(StressField(strip, load, {}, {}, 4000).isSure());

    // Far too much for a sturdy bar is no reason not to be sure.
    const StressField crushed(beam(), atItsEnd({0, 0, -50'000}), {}, {}, 5000);
    CHECK(crushed.worst() > 10.0 * Material{}.betweenLayers);
    CHECK(crushed.isSure());
}

TEST_CASE("Section stress: what is not connected is left out", "[geometry][section]")
{
    const auto        apart = combine({makeBox({0, 0, 0}, {20, 20, 20}), makeBox({0, 0, 40}, {20, 20, 60})});
    const StressField field(apart, {.forces = {{{10, 10, 60}, {0, 0, -10}}}, .held = {}}, {}, {}, 2000);
    CHECK(field.isLoose());
    CHECK(field.at({10, 10, 50}) == 0.0);
    CHECK(field.at({10, 10, 10}) > 0.0); // where the load went
}

TEST_CASE("Section stress: the same with any number of threads, and can be cancelled", "[geometry][section]")
{
    const auto        ball  = makeSphere({0, 0, 0}, 30.0);
    const Loads       loads = {.forces = {{{20, 5, 20}, {3, -7, -20}}}, .held = {}, .weight = true};
    const StressField alone(ball, loads, {}, {}, 3000);
    Monitor           threaded;
    threaded.parallelFor = [](std::size_t first, std::size_t last, const std::function<void(std::size_t)>& body) {
        std::vector<std::thread> threads;
        for (std::size_t t = 0; t < 4; ++t)
            threads.emplace_back([&, t] {
                for (std::size_t i = first + t; i < last; i += 4)
                    body(i);
            });
        for (auto& thread : threads)
            thread.join();
    };
    const StressField together(ball, loads, {}, threaded, 3000);
    CHECK(alone.steps() == together.steps());
    CHECK(alone.worst() == together.worst());
    CHECK(alone.displacementAt({0, 0, 25}) == together.displacementAt({0, 0, 25}));

    Monitor stopped;
    stopped.cancelled = [] { return true; };
    CHECK_THROWS_AS(StressField(ball, loads, {}, stopped, 3000), Cancelled);
}

TEST_CASE("Section stress: nothing to bear, nothing to see", "[geometry][section]")
{
    const StressField field(beam(), atItsEnd({}), {}, {}, 1000);
    CHECK(field.worst() == 0.0);
    CHECK(field.steps() == 0);
    const StressField none({}, {}, {});
    CHECK(none.worst() == 0.0);
    CHECK(none.at({1, 2, 3}) == 0.0);
    CHECK(none.between({}).empty());
}
