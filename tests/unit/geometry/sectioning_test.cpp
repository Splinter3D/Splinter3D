#include "geometry/section/direction_scan.hpp"
#include "geometry/section/layout.hpp"
#include "geometry/section/orientation.hpp"
#include "geometry/section/planner.hpp"
#include "geometry/section/sectioning.hpp"
#include "geometry/section/unite.hpp"
#include "support/meshes.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <functional>
#include <limits>
#include <numbers>
#include <span>
#include <thread>
#include <utility>
#include <vector>

using namespace geometry::section;
using Catch::Approx;
using tests::support::combine;
using tests::support::insideOut;
using tests::support::makeBox;
using tests::support::makeSphere;
using tests::support::makeTorus;

namespace
{
    const BuildVolume kPrinter{.width = 220, .depth = 220, .height = 250};

    Mesh turned(Mesh mesh, const Rotation& rotation)
    {
        for (auto& p : mesh.vertices)
            p = rotation * p;
        return mesh;
    }

    // Area of what comes from the model, rather than from cuts and joints.
    double modelArea(const Mesh& mesh)
    {
        double sum = 0.0;
        for (const auto& t : mesh.triangles)
            if (t.cut == kModelSurface)
            {
                const auto c = mesh.corners(t);
                sum += 0.5 * length(cross(c[1] - c[0], c[2] - c[0]));
            }
        return sum;
    }

    // Several threads, whatever the machine.
    void onFourThreads(std::size_t first, std::size_t last, const std::function<void(std::size_t)>& body)
    {
        std::atomic<std::size_t> next{first};
        std::vector<std::thread> threads;
        for (int t = 0; t < 4; ++t)
            threads.emplace_back([&] {
                for (std::size_t i = next++; i < last; i = next++)
                    body(i);
            });
        for (auto& thread : threads)
            thread.join();
    }

    // What must hold for any model and settings.
    SectionResult checkedSection(const Mesh& mesh, const SectionSettings& settings)
    {
        auto              result = sectionMesh(mesh, settings);
        const BuildVolume room   = settings.volume.shrunk(settings.margin);
        double            total  = 0.0;
        REQUIRE_FALSE(result.parts.empty());
        for (std::size_t i = 0; i < result.parts.size(); ++i)
        {
            const auto& part = result.parts[i];
            INFO("part " << i << " of " << result.parts.size());
            CHECK(isClosed(part.mesh));
            CHECK(part.volume > 0.0);
            total += part.volume;

            // Printed: on its plate, within the bed.
            Box3 box;
            for (const auto& p : part.mesh.vertices)
                box.add(part.printed(p));
            CHECK(box.min.z == Approx(0.0).margin(1e-6));
            CHECK(box.max.z <= room.height + 1e-3);
            if (room.shape == BedShape::Rectangular)
            {
                CHECK(std::max(-box.min.x, box.max.x) <= room.width / 2.0 + 1e-3);
                CHECK(std::max(-box.min.y, box.max.y) <= room.depth / 2.0 + 1e-3);
            }
            else
                for (const auto& p : part.mesh.vertices)
                    CHECK(std::hypot(part.printed(p).x, part.printed(p).y) <= room.width / 2.0 + 1e-3);
        }
        // Dowels are printed with the parts, lying on a bed, in nobody's way.
        std::vector<std::pair<std::size_t, Box3>> onPlates;
        for (const auto& part : result.parts)
        {
            Box3 box;
            for (const auto& p : part.mesh.vertices)
                box.add(part.printed(p));
            onPlates.emplace_back(part.plate, box);
        }
        for (const auto& item : result.loose)
        {
            CHECK(item.below != item.above);
            CHECK(item.cut < result.cuts);
            if (item.piece.kind != LoosePiece::Kind::Dowel)
                continue;
            Box3 box;
            for (const auto& p : meshOf(item.piece).vertices)
                box.add(item.printed(p));
            CHECK(box.min.z == Approx(0.0).margin(1e-6));
            CHECK(box.size().x == Approx(item.piece.length));
            CHECK(item.plate < result.plates);
            onPlates.emplace_back(item.plate, box);
        }
        for (std::size_t i = 0; i < onPlates.size(); ++i)
            for (std::size_t j = i + 1; j < onPlates.size(); ++j)
                if (onPlates[i].first == onPlates[j].first)
                    CHECK_FALSE(onPlates[i].second.overlaps(onPlates[j].second));

        // Assembled, the parts are the model, give or take the gaps around pegs.
        CHECK(total == Approx(volumeOf(mesh)).epsilon(0.02));
        const Box3 model = bounds(mesh);
        Box3       assembled;
        for (const auto& part : result.parts)
            for (const auto& p : part.mesh.vertices)
                assembled.add(part.assembled(p));
        CHECK(length(assembled.min - model.min) < 1e-6);
        CHECK(length(assembled.max - model.max) < 1e-6);
        return result;
    }

    // A joint type of our own: one square key per contact, 4 mm wide.
    class SquareKey final : public JointType
    {
      public:
        [[nodiscard]] std::string_view id() const noexcept override
        {
            return "square-key";
        }

        [[nodiscard]] double reach(const JointSettings& /*settings*/) const override
        {
            return 5.0;
        }

        [[nodiscard]] JointRoom room(double /*size*/, const JointSettings& settings) const override
        {
            return {.radius = 2.0 * std::numbers::sqrt2 + settings.clearance * 2.0 + settings.minWall, .depthRoot = 3.0, .depthOther = 8.0};
        }

        [[nodiscard]] std::vector<Joint> design(const Contact& contact, const JointSettings& settings) const override
        {
            const auto needed = room(4.0, settings);
            const auto best   = contact.clearance(needed.depthRoot, needed.depthOther).best();
            if (best.distance < needed.radius)
                return {};
            const double c = settings.clearance;
            Joint        joint;
            joint.position = best.position;
            joint.size     = 4.0;
            joint.length   = 5.0;
            joint.strength = 16.0;
            joint.room     = needed;
            joint.plug     = {{roundedSquare(best.position, 2, 0.1), 0.0}, {roundedSquare(best.position, 2, 0.1), 5.0}};
            joint.socket   = {{roundedSquare(best.position, 2 + c, 0.1), 0.0}, {roundedSquare(best.position, 2 + c, 0.1), 5.5}};
            return {joint};
        }
    };
} // namespace

TEST_CASE("Section volume: what fits a bed", "[geometry][section]")
{
    CHECK(fits(kPrinter, {220, 220, 250}));
    CHECK(fits(kPrinter, {250, 220, 220})); // on another side
    CHECK_FALSE(fits(kPrinter, {251, 220, 220}));
    CHECK(fits(kPrinter, {300, 5, 5}));       // across the bed
    CHECK_FALSE(fits(kPrinter, {320, 5, 5})); // longer than its diagonal
    CHECK_FALSE(fits(kPrinter, {260, 260, 10}));

    const BuildVolume delta{.width = 200, .depth = 200, .height = 400, .shape = BedShape::Round};
    CHECK(fits(delta, {140, 140, 380}));
    CHECK_FALSE(fits(delta, {150, 150, 380}));
    CHECK(fits(delta, {190, 30, 390}));
}

TEST_CASE("Section volume: how many pieces a box takes", "[geometry][section]")
{
    CHECK(piecesNeeded(kPrinter, {100, 100, 100}, 15) == 1);
    CHECK(piecesNeeded(kPrinter, {400, 100, 100}, 15) == 2);
    CHECK(piecesNeeded(kPrinter, {400, 400, 400}, 15) == 8);
    CHECK(piecesNeeded(kPrinter, {400, 400, 100}, 0) == 4);
    CHECK(kPrinter.shrunk(10) == BuildVolume{.width = 200, .depth = 200, .height = 240});
    CHECK(kPrinter.shrunk(200).empty());
}

TEST_CASE("Section volume: convex hull", "[geometry][section]")
{
    std::vector<Vec2> points;
    for (int x = 0; x <= 10; ++x)
        for (int y = 0; y <= 10; ++y)
            points.push_back({static_cast<double>(x), static_cast<double>(y)});
    CHECK(convexHull(points) == std::vector<Vec2>{{0, 0}, {10, 0}, {10, 10}, {0, 10}});
    CHECK(convexHull(std::vector<Vec2>(100, Vec2{1, 2})) == std::vector<Vec2>{{1, 2}});

    // On a circle, every point counts; those within don't.
    std::vector<Vec2> disc;
    for (int i = 0; i < 360; ++i)
        for (const double radius : {5.0, 4.99, 1.0})
        {
            const double angle = static_cast<double>(i) * std::numbers::pi / 180.0;
            disc.push_back({radius * std::cos(angle), radius * std::sin(angle)});
        }
    const auto hull = convexHull(disc);
    CHECK(hull.size() == 360);
    CHECK(std::ranges::all_of(hull, [](const Vec2& p) { return length(p) > 4.999; }));
}

TEST_CASE("Section planner: scores tell bad places from good ones", "[geometry][section]")
{
    PlanSettings settings;
    settings.joint = jointTypes().front();
    // Two blocks joined by a bar.
    auto mesh = combine({makeBox({0, 0, 0}, {100, 100, 100}), makeBox({90, 45, 45}, {170, 55, 55}), makeBox({160, 0, 0}, {260, 100, 100})});
    labelShells(mesh);
    const auto block = scoreSection(mesh, 0, 50, settings);
    const auto bar   = scoreSection(mesh, 0, 130, settings);
    CHECK(block.noRoom == Approx(0.0));
    CHECK(block.neck == Approx(0.0));
    CHECK(bar.neck > 0.9);
    CHECK(bar.cost() > block.cost() + 0.5);

    // Just under a block's top: little is left above.
    const auto box = makeBox({0, 0, 0}, {100, 100, 100});
    CHECK(scoreSection(box, 2, 98, settings).thin > 0.9);
    CHECK(scoreSection(box, 2, 98, settings).noRoom > 0.9);
    CHECK(scoreSection(box, 2, 50, settings).cost() == Approx(0.0).margin(0.01));

    // A shell: nowhere to put a joint.
    auto shell = combine({box, insideOut(makeBox({3, 3, 3}, {97, 97, 97}))});
    labelShells(shell);
    CHECK(scoreSection(shell, 2, 50, settings).noRoom == Approx(1.0));
}

TEST_CASE("Sectioning: a model that fits is left whole", "[geometry][section]")
{
    const auto result = checkedSection(makeSphere({500, 20, -3}, 60), {.volume = kPrinter});
    CHECK(result.parts.size() == 1);
    CHECK(result.cuts == 0);
    CHECK(result.connections.empty());
    CHECK(result.issues.empty());
    CHECK(result.plates == 1);
}

TEST_CASE("Sectioning: flat parts can be printed lying down", "[geometry][section]")
{
    CHECK(liesDown(kPrinter, {220, 20, 200}));
    CHECK_FALSE(liesDown(kPrinter, {230, 20, 200})); // it fits standing, though
    CHECK(fits(kPrinter, {230, 20, 200}));

    // The best section is past 205 mm, but what is under it could then only stand up.
    const auto slab   = combine({makeBox({0, 0, 0}, {210, 100, 20}), makeBox({205, 0, 0}, {400, 200, 20})});
    const auto result = checkedSection(slab, {.volume = kPrinter});
    CHECK(result.parts.size() == 2);
    for (const auto& part : result.parts)
        CHECK(liesDown(kPrinter, part.size)); // whether it does or not: it may need no support on its edge either

    // Each half of this one still has to be cut: all that makes has to lie down too.
    CHECK(piecesLyingDown(kPrinter, {400, 20, 215}, 10) == 2);
    CHECK(piecesLyingDown(kPrinter, {400, 20, 235}, 10) == 4);
    CHECK(piecesNeeded(kPrinter, {400, 20, 235}, 10) == 2);
    for (const auto& part : checkedSection(makeBox({0, 0, 0}, {400, 20, 400}), {.volume = kPrinter}).parts)
        CHECK(liesDown(kPrinter, part.size));
}

TEST_CASE("Sectioning: boxes are cut in as few parts as needed", "[geometry][section]")
{
    SECTION("in two halves")
    {
        const auto result = checkedSection(makeBox({0, 0, 0}, {400, 100, 100}), {.volume = kPrinter});
        REQUIRE(result.parts.size() == 2);
        CHECK(result.parts[0].assembled.move.x == Approx(100.0).margin(10.0));
        REQUIRE(result.connections.size() == 1);
        CHECK(result.connections[0].joints >= 2);
        CHECK(result.connections[0].area == Approx(10000.0).epsilon(0.02));
        CHECK(result.connections[0].strength >= 0.03 * 10000.0);
        CHECK(result.issues.empty());
    }
    SECTION("in eight")
    {
        const auto result = checkedSection(makeBox({-200, -200, -200}, {200, 200, 200}), {.volume = kPrinter});
        CHECK(result.parts.size() == 8);
        CHECK(result.cuts == 7);
        CHECK(result.issues.empty());
        CHECK(result.connections.size() >= 12); // each cube touches three others
    }
    SECTION("on a delta printer")
    {
        const BuildVolume delta{.width = 250, .depth = 250, .height = 300, .shape = BedShape::Round};
        const auto        result = checkedSection(makeBox({0, 0, 0}, {500, 120, 120}), {.volume = delta});
        CHECK(result.parts.size() == 2);
        CHECK(result.issues.empty());
    }
}

TEST_CASE("Sectioning: round and hollow models", "[geometry][section]")
{
    const auto sphere = checkedSection(makeSphere({10, 20, 30}, 180, 5), {.volume = kPrinter});
    CHECK(sphere.parts.size() == 8);
    CHECK(sphere.issues.empty());

    const auto ring = checkedSection(makeTorus(200, 25, 96), {.volume = kPrinter});
    CHECK(ring.parts.size() >= 4);
    CHECK(ring.issues.empty());
    for (const auto& c : ring.connections)
        CHECK(c.joints >= 1);

    auto       vase   = combine({makeBox({0, 0, 0}, {150, 150, 400}), insideOut(makeBox({20, 20, 20}, {130, 130, 380}))});
    const auto hollow = checkedSection(vase, {.volume = kPrinter});
    CHECK(hollow.parts.size() == 2);
    CHECK(hollow.issues.empty());
}

TEST_CASE("Sectioning: holes go through every solid of a model made of several", "[geometry][section]")
{
    // Two beams, one within the other but for its ends, as sculpted models are made.
    const auto mesh = combine({makeBox({0, 0, 0}, {380, 80, 80}), makeBox({-10, 5, 5}, {390, 75, 75})});

    const auto result = sectionMesh(mesh, {.volume = kPrinter});
    REQUIRE(result.parts.size() == 2);
    REQUIRE(result.connections.size() == 1);
    REQUIRE(result.connections[0].joints >= 2);

    // Along each peg, nothing of the other part: seen from a point, a closed surface goes once around it, or not at all.
    const auto solidAt = [](const Mesh& part, const Vec3& p) {
        double angle = 0.0;
        for (const auto& t : part.triangles)
        {
            auto [a, b, c] = part.corners(t);
            a = a - p, b = b - p, c = c - p;
            const double la = length(a);
            const double lb = length(b);
            const double lc = length(c);
            angle += 2.0 * std::atan2(dot(a, cross(b, c)), la * lb * lc + dot(a, b) * lc + dot(b, c) * la + dot(c, a) * lb);
        }
        return std::abs(angle) > 2.0 * std::numbers::pi;
    };
    std::size_t tested = 0;
    for (std::size_t i = 0; i < 2; ++i)
    {
        const auto& plugged = result.parts[i];
        const auto& other   = result.parts[1 - i];
        CHECK(isClosed(plugged.mesh));
        for (const auto& t : plugged.mesh.triangles)
        {
            if (t.cut != kPlugSurface)
                continue;
            const auto [a, b, c] = plugged.mesh.corners(t);
            const Vec3 middle    = (a + b + c) * (1.0 / 3.0) + plugged.assembled.move;
            CHECK_FALSE(solidAt(other.mesh, middle - other.assembled.move));
            ++tested;
        }
    }
    CHECK(tested > 50);
}

TEST_CASE("Sectioning: a badly damaged model still gives parts", "[geometry][section]")
{
    // Every eleventh triangle missing, and one in seven turned over.
    auto                     mesh = makeSphere({0, 0, 0}, 150, 4);
    decltype(mesh.triangles) kept;
    for (std::size_t i = 0; i < mesh.triangles.size(); ++i)
        if (i % 11 != 0)
        {
            kept.push_back(mesh.triangles[i]);
            if (i % 7 == 0)
                std::swap(kept.back().v[1], kept.back().v[2]);
        }
    mesh.triangles    = kept;
    const auto result = sectionMesh(mesh, {.volume = kPrinter});
    REQUIRE_FALSE(result.issues.empty());
    CHECK(result.issues[0].kind == IssueKind::OpenSurface);

    // All of its surface is still there, in parts that fit.
    CHECK(result.parts.size() >= 2);
    double left = 0.0;
    for (const auto& part : result.parts)
    {
        left += modelArea(part.mesh);
        CHECK(fits(kPrinter, part.size));
    }
    CHECK(left == Approx(modelArea(mesh)).epsilon(0.001));
}

TEST_CASE("Sectioning: necks are not cut", "[geometry][section]")
{
    // Cutting the bar would make two parts as well, held by 100 mm2.
    const auto dumbbell = combine({makeBox({0, 0, 0}, {120, 100, 100}), makeBox({110, 45, 45}, {170, 55, 55}), makeBox({160, 0, 0}, {280, 100, 100})});
    const auto result   = checkedSection(dumbbell, {.volume = {.width = 200, .depth = 200, .height = 200}});
    REQUIRE(result.connections.size() == 1);
    CHECK(result.connections[0].area > 9000.0);
    CHECK(result.connections[0].joints >= 2);
}

TEST_CASE("Sectioning: walls too thin for joints are reported", "[geometry][section]")
{
    const auto shell  = combine({makeBox({0, 0, 0}, {150, 150, 400}), insideOut(makeBox({2, 2, 2}, {148, 148, 398}))});
    const auto result = checkedSection(shell, {.volume = kPrinter});
    REQUIRE(result.connections.size() == 1);
    CHECK(result.connections[0].joints == 0);
    REQUIRE(result.issues.size() == 1);
    CHECK(result.issues[0].kind == IssueKind::NoJoint);
}

TEST_CASE("Sectioning: a joint missing where others hold the parts together is no trouble", "[geometry][section]")
{
    // A frame with one side as thin as a sheet: no joint there, three others around.
    const auto frame  = combine({makeBox({0, 0, 0}, {400, 40, 60}), makeBox({0, 30, 0}, {40, 400, 60}), makeBox({360, 30, 0}, {400, 400, 60}),
                                 makeBox({30, 394, 0}, {370, 397, 60})});
    const auto result = checkedSection(frame, {.volume = kPrinter});
    CHECK(std::ranges::any_of(result.connections, [](const Connection& c) { return c.joints == 0; }));
    CHECK(result.issues.empty());
}

TEST_CASE("Sectioning: without joints, cuts are flat and nothing is reported", "[geometry][section]")
{
    const auto result = checkedSection(makeBox({0, 0, 0}, {400, 100, 100}), {.volume = kPrinter, .joint = nullptr});
    REQUIRE(result.parts.size() == 2);
    CHECK(result.connections.at(0).joints == 0);
    CHECK(result.issues.empty());
    CHECK(result.parts[0].mesh.triangles.size() < 40);
}

TEST_CASE("Sectioning: any joint type can be used", "[geometry][section]")
{
    const SquareKey key;
    const auto      result = checkedSection(makeBox({0, 0, 0}, {400, 60, 60}), {.volume = kPrinter, .joint = &key});
    REQUIRE(result.connections.size() == 1);
    CHECK(result.connections[0].joints == 1);
    CHECK(result.connections[0].jointSize == Approx(4.0));
    CHECK(result.connections[0].strength == Approx(16.0));
}

TEST_CASE("Sectioning: every joint type gives sound parts", "[geometry][section]")
{
    const Rotation askew = rotationToZ({1, 2, 3}).thenYaw(0.5);
    for (const auto* type : jointTypes())
    {
        INFO(type->id());
        const auto block = checkedSection(makeBox({0, 0, 0}, {400, 300, 60}), {.volume = kPrinter, .joint = type});
        CHECK(block.parts.size() == 4);
        CHECK(block.issues.empty());
        for (const auto& connection : block.connections)
        {
            CHECK(connection.joints > 0);
            const bool slides = std::ranges::any_of(connection.types, [](const JointCount& used) { return used.type == "dovetails"; });
            CHECK((length(connection.slide) > 0.0) == slides);
            if (type->id() != "auto") // which picks one of the others
                CHECK((connection.types == std::vector{JointCount{type->id(), connection.joints}}));
        }
        const auto ball = checkedSection(makeSphere({0, 0, 0}, 180, 4), {.volume = kPrinter, .joint = type});
        CHECK(ball.parts.size() >= 8);

        // Lying askew, the way parts come apart follows the model.
        const auto beam = checkedSection(turned(makeBox({0, 0, 0}, {420, 60, 60}), askew), {.volume = kPrinter, .joint = type});
        REQUIRE(beam.connections.size() == 1);
        const auto& connection = beam.connections.front();
        const Vec3  between    = beam.parts[connection.above].assembled.move - beam.parts[connection.below].assembled.move;
        CHECK(dot(normalized(between), connection.apart) == Approx(1.0).margin(0.02));
        CHECK(dot(connection.slide, connection.apart) == Approx(0.0).margin(1e-6));
        // Each loose piece goes through the cut between its two parts.
        CHECK(beam.loose.size() == (type->id() == "dowels" || type->id() == "magnets" ? connection.joints : 0));
        for (const auto& item : beam.loose)
        {
            const Vec3 axis = item.assembled.rotation * Vec3{0, 0, 1};
            CHECK(dot(axis, connection.apart) == Approx(1.0));
            const Vec3 fromMiddle = item.assembled.move - (beam.parts[0].assembled.move + beam.parts[1].assembled.move) * 0.5;
            CHECK(std::abs(dot(fromMiddle, connection.apart)) < 1.0);
        }
    }
}

TEST_CASE("Sectioning: a model lying askew is cut along itself", "[geometry][section]")
{
    const Rotation askew  = rotationToZ({1, 2, 3}).thenYaw(0.5);
    const auto     beam   = turned(makeBox({0, 0, 0}, {420, 60, 60}), askew);
    const auto     result = checkedSection(beam, {.volume = kPrinter});
    CHECK(result.parts.size() == 2);
    REQUIRE(result.connections.size() == 1);
    CHECK(result.connections[0].area == Approx(3600.0).epsilon(0.03));
}

TEST_CASE("Sectioning: an open surface is cut anyway, and reported", "[geometry][section]")
{
    auto box = makeBox({0, 0, 0}, {400, 100, 100});
    box.triangles.pop_back();
    const auto result = sectionMesh(box, {.volume = kPrinter});
    CHECK(result.parts.size() == 2);
    REQUIRE_FALSE(result.issues.empty());
    CHECK(result.issues[0].kind == IssueKind::OpenSurface);
}

TEST_CASE("Sectioning: one cut along a plane chosen by hand", "[geometry][section]")
{
    SectionSettings settings{.volume = kPrinter};
    const auto      check = [&](const Mesh& mesh) {
        auto   result = sectionMesh(mesh, settings);
        double total  = 0.0;
        for (const auto& part : result.parts)
        {
            CHECK(isClosed(part.mesh));
            // Each part is on one side of the plane, but for the joints that stick out of it.
            Box3 along;
            for (const auto& t : part.mesh.triangles)
                if (t.cut == kModelSurface)
                    for (const Vec3& p : part.mesh.corners(t))
                        along.add(Vec3{0.0, 0.0, settings.plane->distance(part.assembled(p))});
            CHECK((along.min.z > -0.05 || along.max.z < 0.05));
            total += part.volume;
        }
        CHECK(total == Approx(volumeOf(mesh)).epsilon(0.05)); // sockets are a little larger than what goes in, and dowels are not counted
        CHECK(result.cuts == 1);
        return result;
    };

    SECTION("where the model would not be cut: it fits")
    {
        settings.plane    = Plane{{0, 0, 1}, 12.0};
        const auto result = check(makeBox({0, 0, 0}, {60, 40, 50}));
        REQUIRE(result.parts.size() == 2);
        CHECK(result.issues.empty());
        REQUIRE(result.connections.size() == 1);
        CHECK(result.connections[0].joints >= 2);
        CHECK(length(result.connections[0].apart - Vec3{0, 0, 1}) < 1e-9);
        CHECK(result.parts[0].assembled.move.z < result.parts[1].assembled.move.z);
    }
    SECTION("whichever way it faces, and however long its normal is")
    {
        settings.plane    = Plane{{-2, 0, 0}, -40.0}; // x = 20
        const auto result = check(makeBox({0, 0, 0}, {60, 40, 50}));
        REQUIRE(result.parts.size() == 2);
        CHECK(result.parts[0].volume + result.parts[1].volume == Approx(60.0 * 40.0 * 50.0).epsilon(0.02));
        CHECK(std::min(result.parts[0].assembled.move.x, result.parts[1].assembled.move.x) < 20.0);
    }
    SECTION("at an angle, with any joint")
    {
        const Vec3 normal = normalized(Vec3{0.5, -0.3, 1.0});
        settings.plane    = Plane{normal, dot(normal, Vec3{30, 20, 25})};
        for (const auto* type : jointTypes())
        {
            INFO(type->id());
            settings.joint    = type;
            const auto result = check(makeBox({0, 0, 0}, {60, 40, 50}));
            REQUIRE(result.parts.size() == 2);
            REQUIRE(result.connections.size() == 1);
            CHECK(result.connections[0].joints > 0);
            CHECK(length(result.connections[0].apart - normal) < 1e-9);
        }
    }
    SECTION("leaving as many parts as it falls into")
    {
        std::vector<Mesh> table{makeBox({0, 0, 30}, {80, 60, 40})};
        for (const double x : {0.0, 68.0})
            for (const double y : {0.0, 48.0})
                table.push_back(makeBox({x, y, 0}, {x + 12, y + 12, 31}));
        settings.plane    = Plane{{0, 0, 1}, 20.0};
        const auto result = check(combine(table));
        CHECK(result.parts.size() == 5);
        CHECK(result.connections.size() == 4);
    }
    SECTION("even through a face, or leaving parts too large to print")
    {
        settings.plane   = Plane{{0, 0, 1}, 400.0};
        const Mesh tower = unite({makeBox({0, 0, 0}, {50, 50, 400}), makeBox({10, 10, 400}, {40, 40, 500})}).mesh;
        for (const bool upsideDown : {false, true})
        {
            if (upsideDown)
                settings.plane = Plane{{0, 0, 1}, -400.0};
            const auto result = check(upsideDown ? turned(tower, rotationToZ({0, 0, -1})) : tower);
            REQUIRE(result.parts.size() == 2);
            REQUIRE(result.issues.size() == 1);
            CHECK(result.issues[0].kind == IssueKind::TooLarge);
            const std::size_t large = result.issues[0].part;
            CHECK(std::ranges::max(std::array{result.parts[large].size.x, result.parts[large].size.y, result.parts[large].size.z}) > 399.0);
            // None of the top of the wide part goes with the narrow one.
            const auto box = bounds(result.parts[1 - large].mesh);
            CHECK(box.size().x == Approx(30.0));
            CHECK(box.size().y == Approx(30.0));
            CHECK(result.connections[0].joints > 0);
        }
    }
    SECTION("but not beside the model")
    {
        for (const double at : {-5.0, 0.0, 0.02, 49.98, 50.0, 70.0})
        {
            settings.plane = Plane{{0, 0, 1}, at};
            try
            {
                static_cast<void>(sectionMesh(makeBox({0, 0, 0}, {60, 40, 50}), settings));
                FAIL("it was cut at " << at);
            }
            catch (const SectionError& error)
            {
                CHECK(error.why == Failure::CutMisses);
            }
        }
    }
}

TEST_CASE("Sectioning: refuses what makes no sense", "[geometry][section]")
{
    const auto why = [](const Mesh& mesh, const BuildVolume& volume) {
        try
        {
            (void) sectionMesh(mesh, {.volume = volume});
        }
        catch (const SectionError& error)
        {
            return error.why;
        }
        FAIL("nothing was thrown");
        return Failure::NotAMesh;
    };
    CHECK(why({}, kPrinter) == Failure::NotAMesh);
    CHECK(why(makeBox({0, 0, 0}, {1, 1, 1}), {.width = 3, .depth = 220, .height = 250}) == Failure::VolumeTooSmall);
    CHECK(why(makeBox({0, 0, 0}, {40, 40, 40}), {.width = 18, .depth = 18, .height = 18}) == Failure::VolumeTooSmall);
    CHECK(why(makeBox({0, 0, 0}, {20000, 20000, 20000}), kPrinter) == Failure::TooManyParts); // told before cutting
    // Only known by cutting, for something with far less material than its size suggests.
    CHECK_THROWS_AS(planCuts(makeBox({0, 0, 0}, {1000, 1000, 5}), {.volume = kPrinter, .joints = {}, .maxParts = 8}), SectionError);
}

TEST_CASE("Section placement: to a model's transform and back", "[geometry][section]")
{
    // Quarter turns included: there, the angles are not unique.
    std::vector<Vec3> ups{{1, 2, 3}, {-1, 0.2, 0.1}};
    for (std::size_t axis = 0; axis < 3; ++axis)
    {
        ups.push_back(axisVector(axis));
        ups.push_back(-axisVector(axis));
    }
    for (const auto& up : ups)
        for (const double yaw : {0.0, 0.3, std::numbers::pi / 2.0, std::numbers::pi})
        {
            const Placement placement{rotationToZ(up).thenYaw(yaw), {10, -20, 5}};
            const Placement back = fromTransform(toTransform(placement));
            for (const Vec3& p : {Vec3{0, 0, 0}, Vec3{100, 0, 0}, Vec3{0, 100, 0}, Vec3{30, -40, 50}})
                CHECK(length(back(p) - placement(p)) < 1e-6);
        }

    const Placement first{rotationToZ({1, 1, 0}), {1, 2, 3}};
    const Placement second{rotationToZ({0, 1, 1}).thenYaw(1.0), {-4, 5, 6}};
    CHECK(length(second.after(first)({7, 8, 9}) - second(first({7, 8, 9}))) < 1e-9);
}

TEST_CASE("Sectioning: stops when cancelled, tells its progress, and gives the same result on several threads", "[geometry][section]")
{
    const auto sphere = makeSphere({0, 0, 0}, 180, 4);
    Monitor    stopped;
    stopped.cancelled = [] {
        return true;
    };
    CHECK_THROWS_AS(sectionMesh(sphere, {.volume = kPrinter}, stopped), Cancelled);

    std::vector<double> fractions;
    Monitor             threaded;
    threaded.progress = [&](double fraction) {
        fractions.push_back(fraction);
    };
    threaded.parallelFor = onFourThreads;
    for (const int detail : {4, 6}) // 6: 80 000 triangles, enough for every loop to be split
    {
        fractions.clear();
        const auto ball     = makeSphere({0, 0, 0}, 180, detail);
        const auto parallel = sectionMesh(ball, {.volume = kPrinter}, threaded);
        const auto alone    = sectionMesh(ball, {.volume = kPrinter});
        CHECK(std::ranges::is_sorted(fractions));
        CHECK(fractions.back() == Approx(1.0));
        REQUIRE(parallel.parts.size() == alone.parts.size());
        for (std::size_t i = 0; i < alone.parts.size(); ++i)
        {
            CHECK(parallel.parts[i].mesh.vertices == alone.parts[i].mesh.vertices);
            CHECK(std::ranges::equal(parallel.parts[i].mesh.triangles, alone.parts[i].mesh.triangles, {}, &Triangle::v, &Triangle::v));
            CHECK(parallel.parts[i].printed.rotation.rows == alone.parts[i].printed.rotation.rows);
        }
    }
}

TEST_CASE("Section scan: adds up what each way up needs", "[geometry][section]")
{
    // Against the same sums in double precision, one triangle at a time.
    const auto mesh    = combine({makeTorus(60, 20, 256), makeBox({-10, -10, -40}, {10, 10, 40}), makeSphere({90, 10, 5}, 30, 5)});
    const auto surface = ScanSurface::of(mesh);
    const auto limits  = ScanLimits::of(surface, 45.0, 0.3);
    REQUIRE(surface.triangleCount() == mesh.triangles.size());
    CHECK(surface.area == Approx(modelArea(mesh)));

    const std::vector<Vec3>    ups{{0, 0, 1}, {0, 0, -1}, normalized({1, 2, 3}), normalized({-3, 1, 0.2})};
    std::vector<ScanDirection> directions(ups.size());
    std::ranges::transform(ups, directions.begin(), &ScanDirection::of);
    const auto results = scanOnProcessor(surface, directions, limits);
    REQUIRE(results.size() == ups.size());
    for (std::size_t d = 0; d < ups.size(); ++d)
    {
        double bed = std::numeric_limits<double>::infinity();
        double top = -bed;
        for (const auto& p : mesh.vertices)
        {
            bed = std::min(bed, dot(p, ups[d]));
            top = std::max(top, dot(p, ups[d]));
        }
        double support = 0.0;
        double area    = 0.0;
        double contact = 0.0;
        for (const auto& t : mesh.triangles)
        {
            const auto   c    = mesh.corners(t);
            const Vec3   n    = cross(c[1] - c[0], c[2] - c[0]) * 0.5;
            const double down = -dot(n, ups[d]);
            if (down <= std::cos(std::numbers::pi / 4.0) * length(n))
                continue;
            const double height = dot((c[0] + c[1] + c[2]) * (1.0 / 3.0), ups[d]) - bed;
            (height <= 0.3 ? contact : area) += down;
            support += height <= 0.3 ? 0.0 : down * height;
        }
        INFO("direction " << d);
        CHECK(results[d].extent(0) == Approx(top - bed).epsilon(1e-5));
        CHECK(static_cast<double>(results[d].volume) / static_cast<double>(limits.volumeUnits) / 6.0 == Approx(support).epsilon(0.001).margin(0.01));
        CHECK(static_cast<double>(results[d].area) / static_cast<double>(limits.areaUnits) / 2.0 == Approx(area).epsilon(0.001).margin(0.01));
        CHECK(static_cast<double>(results[d].contact) / static_cast<double>(limits.areaUnits) / 2.0 == Approx(contact).epsilon(0.001).margin(0.01));
    }

    Monitor threaded;
    threaded.parallelFor = onFourThreads;
    const auto shared    = scanOnProcessor(surface, directions, limits, threaded);
    for (std::size_t d = 0; d < ups.size(); ++d)
    {
        CHECK(shared[d].low == results[d].low);
        CHECK(shared[d].volume == results[d].volume); // to the last bit
        CHECK(shared[d].contact == results[d].contact);
    }
}

TEST_CASE("Section scan: an accelerator does it, unless it declines", "[geometry][section]")
{
    class Helper final : public Accelerator
    {
      public:
        bool                     willing = true;
        std::atomic<std::size_t> asked{0};

        [[nodiscard]] bool scan(const ScanSurface& surface, std::span<const ScanDirection> directions, const ScanLimits& limits,
                                std::span<ScanResult> results) override
        {
            ++asked;
            std::ranges::fill(results, ScanResult{}); // what is left there when declining must not matter
            if (willing)
                std::ranges::copy(scanOnProcessor(surface, directions, limits), results.begin());
            return willing;
        }
    };

    const auto beam  = makeBox({0, 0, 0}, {400, 60, 90});
    const auto alone = sectionMesh(beam, {.volume = kPrinter});
    for (const bool willing : {true, false})
    {
        Helper helper;
        helper.willing = willing;
        Monitor monitor;
        monitor.accelerator = &helper;
        const auto helped   = sectionMesh(beam, {.volume = kPrinter}, monitor);
        CHECK(helper.asked == 2); // once per part
        REQUIRE(helped.parts.size() == alone.parts.size());
        for (std::size_t i = 0; i < alone.parts.size(); ++i)
            CHECK(helped.parts[i].printed.rotation.rows == alone.parts[i].printed.rotation.rows);
    }
}

TEST_CASE("Section orientation: the side needing the least support goes down", "[geometry][section]")
{
    const OrientationSettings settings{.volume = kPrinter};
    SECTION("a table is printed upside down")
    {
        std::vector<Mesh> pieces{makeBox({0, 0, 50}, {100, 100, 60})};
        for (const double x : {5.0, 75.0})
            for (const double y : {5.0, 75.0})
                pieces.push_back(makeBox({x, y, 0}, {x + 20, y + 20, 50}));
        const auto table = combine(pieces);
        // 100 x 100 less four legs, 50 high. On its legs, all of it is support.
        const auto standing = printCost(table, {0, 0, 1}, {}, settings);
        CHECK(standing.supportVolume == Approx((10000.0 - 1600.0) * 50.0).epsilon(0.05));
        CHECK(standing.contactArea == Approx(1600.0).epsilon(0.05));

        const auto best = bestOrientation(table, {}, settings);
        REQUIRE(best);
        CHECK(best->rotation.rows[2].z == Approx(-1.0));
        CHECK(best->cost.supportVolume == Approx(0.0).margin(1.0));
    }
    SECTION("half a sphere lies on its cut")
    {
        const auto halves = split(makeSphere({0, 0, 0}, 40), {normalized({1, 1, 1}), 0.0}, 0);
        const auto best   = bestOrientation(halves.above, {}, settings);
        REQUIRE(best);
        CHECK(dot(best->rotation.rows[2], normalized({1, 1, 1})) > 0.999);
        CHECK(best->cost.supportVolume < 200.0);
    }
    SECTION("supports stop on what is under them")
    {
        // A roof 10 mm over a 40 mm high block.
        const auto mesh = combine({makeBox({0, 0, 0}, {50, 50, 40}), makeBox({0, 0, 50}, {50, 50, 60})});
        CHECK(printCost(mesh, {0, 0, 1}, {}, settings).supportVolume == Approx(2500.0 * 10.0).epsilon(0.05));
    }
    SECTION("only what fits")
    {
        const auto best = bestOrientation(makeBox({0, 0, 0}, {10, 10, 240}), {}, {.volume = {.width = 220, .depth = 220, .height = 100}});
        REQUIRE(best);
        CHECK(best->cost.height < 100.0);
        CHECK_FALSE(bestOrientation(makeBox({0, 0, 0}, {300, 300, 300}), {}, settings));
    }
}

TEST_CASE("Section layout: parts share plates without touching", "[geometry][section]")
{
    std::vector<Vec2> sizes;
    for (int i = 0; i < 40; ++i)
        sizes.push_back({20.0 + (i * 37) % 90, 15.0 + (i * 53) % 110});
    const auto  positions = arrangeOnPlates(sizes, kPrinter, 5.0);
    std::size_t plates    = 0;
    for (std::size_t i = 0; i < sizes.size(); ++i)
    {
        plates = std::max(plates, positions[i].plate + 1);
        CHECK(std::abs(positions[i].center.x) + sizes[i].x / 2.0 <= 110.0 + 1e-9);
        CHECK(std::abs(positions[i].center.y) + sizes[i].y / 2.0 <= 110.0 + 1e-9);
        for (std::size_t j = i + 1; j < sizes.size(); ++j)
            if (positions[i].plate == positions[j].plate)
            {
                const Vec2 apart = positions[i].center - positions[j].center;
                CHECK((std::abs(apart.x) >= (sizes[i].x + sizes[j].x) / 2.0 + 5.0 - 1e-9 || std::abs(apart.y) >= (sizes[i].y + sizes[j].y) / 2.0 + 5.0 - 1e-9));
            }
    }
    CHECK(plates < 10);
}
