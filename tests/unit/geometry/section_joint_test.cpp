#include "geometry/section/contact.hpp"
#include "geometry/section/cut.hpp"
#include "geometry/section/joint.hpp"
#include "geometry/section/joints/peg_joint.hpp"
#include "support/meshes.hpp"

#include <algorithm>
#include <array>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <limits>
#include <numbers>
#include <utility>
#include <vector>

using namespace geometry::section;
using Catch::Approx;
using tests::support::combine;
using tests::support::insideOut;
using tests::support::makeBox;
using tests::support::makeSphere;

namespace
{
    // Distance from a point to a triangle, the plain way: independent of the grids under test.
    double distanceTo(const Vec3& p, const std::array<Vec3, 3>& t)
    {
        const Vec3 n = cross(t[1] - t[0], t[2] - t[0]);
        if (dot(n, n) > 0.0)
        {
            bool over = true;
            for (std::size_t i = 0; i < 3; ++i)
                over = over && dot(cross(t[(i + 1) % 3] - t[i], p - t[i]), n) >= 0.0;
            if (over)
                return std::abs(dot(p - t[0], normalized(n)));
        }
        double best = std::numeric_limits<double>::infinity();
        for (std::size_t i = 0; i < 3; ++i)
        {
            const Vec3   edge = t[(i + 1) % 3] - t[i];
            const double l2   = dot(edge, edge);
            const double at   = l2 > 0.0 ? std::clamp(dot(p - t[i], edge) / l2, 0.0, 1.0) : 0.0;
            best              = std::min(best, length(p - (t[i] + edge * at)));
        }
        return best;
    }

    // The least material left between a loft and a part's own surfaces (the cut it stands on excepted).
    double thinnestWall(const Mesh& part, const Loft& loft, const Plane& plane, std::int32_t cut)
    {
        const auto basis = plane.basis();
        double     best  = std::numeric_limits<double>::infinity();
        for (const auto& ring : loft)
            for (const auto& point : ring.outline)
                for (const auto& t : part.triangles)
                    if (t.cut != cut)
                        best = std::min(best, distanceTo(to3d(basis, plane.offset, point, ring.height), part.corners(t)));
        return best;
    }

    // A solid's outline at a height, between its rings.
    std::vector<Vec2> outlineAt(const Loft& loft, double height)
    {
        for (std::size_t r = 1; r < loft.size(); ++r)
            if (height <= loft[r].height)
            {
                const double      t = (height - loft[r - 1].height) / (loft[r].height - loft[r - 1].height);
                std::vector<Vec2> outline;
                for (std::size_t i = 0; i < loft[r].outline.size(); ++i)
                    outline.push_back(loft[r - 1].outline[i] * (1.0 - t) + loft[r].outline[i] * t);
                return outline;
            }
        return {};
    }

    bool isInside(const std::vector<Vec2>& inner, const std::vector<Vec2>& outer)
    {
        std::vector<std::uint32_t> loop(outer.size());
        for (std::uint32_t i = 0; i < loop.size(); ++i)
            loop[i] = i;
        return !outer.empty() && std::ranges::all_of(inner, [&](const Vec2& p) { return windingNumber(outer, loop, p) == 1; });
    }

    // Whether what sticks out of one part clears the hole of the other, once moved sideways and lifted.
    bool clears(const Joint& joint, const Vec2& aside, double lifted)
    {
        constexpr int kHeights = 25;
        for (int i = 0; i <= kHeights; ++i)
        {
            const double height = joint.length * static_cast<double>(i) / kHeights;
            if (height < lifted)
                continue; // out of the hole
            auto plug = outlineAt(joint.plug, height);
            for (auto& p : plug)
                p = p + aside;
            if (!isInside(plug, outlineAt(joint.socket, height - lifted)))
                return false;
        }
        return true;
    }

    std::vector<CutFaces> facesOf(const std::vector<Mesh>& parts)
    {
        std::vector<CutFaces> faces;
        for (const auto& part : parts)
            faces.emplace_back(part);
        return faces;
    }

    struct Cutting
    {
        Plane                plane;
        std::vector<Mesh>    parts;
        std::vector<Contact> contacts;

        Cutting(const Mesh& mesh, const Plane& at)
            : plane(at)
        {
            auto halves = split(mesh, plane, 0);
            for (auto* half : {&halves.below, &halves.above})
                for (auto& solid : separate(*half))
                    parts.push_back(std::move(solid));
            contacts = findContacts(parts, facesOf(parts), {}, plane, 0);
        }

        // Designs pegs on a contact and checks each by brute force.
        std::vector<Joint> checkedPegs(const Contact& contact, const JointSettings& settings = {}) const
        {
            const PegJoint pegs;
            const auto     joints = pegs.design(contact, settings);
            for (const auto& joint : joints)
            {
                const Side   socketSide = joint.pointsDown ? Side::Below : Side::Above;
                const Mesh&  holder     = parts[joint.pointsDown ? contact.above : contact.below];
                const Mesh&  receiver   = parts[joint.pointsDown ? contact.below : contact.above];
                const double wall       = std::max(settings.minWall, 0.3 * joint.size);
                CHECK(joint.size >= settings.minSize);
                CHECK(joint.size <= settings.maxSize);
                CHECK(thinnestWall(receiver, loftOn(joint, socketSide), plane, 0) >= wall * 0.999);
                // The foot of the peg: only its first ring is on the part that holds it.
                CHECK(thinnestWall(holder, {joint.plug.front()}, plane, 0) >= wall * 0.999);
            }
            for (std::size_t i = 0; i < joints.size(); ++i)
                for (std::size_t j = i + 1; j < joints.size(); ++j)
                    CHECK(length(joints[i].position - joints[j].position) >= joints[i].room.radius + joints[j].room.radius - 1e-6);
            return joints;
        }
    };
} // namespace

TEST_CASE("Section contact: area and clearance of a square section", "[geometry][section]")
{
    const Cutting cutting(makeBox({0, 0, 0}, {40, 40, 100}), {{0, 0, 1}, 50});
    REQUIRE(cutting.contacts.size() == 1);
    const auto& contact = cutting.contacts[0];
    CHECK(contact.area == Approx(1600.0).epsilon(0.03));

    const auto best = contact.clearance(10, 10).best();
    CHECK(best.distance == Approx(20.0).margin(0.8));
    CHECK(best.distance <= 20.0);
    CHECK(best.position.x == Approx(20.0).margin(0.5));
    CHECK(best.position.y == Approx(20.0).margin(0.5));
}

TEST_CASE("Section contact: walls hidden under the cut count", "[geometry][section]")
{
    // A cavity 5 mm above the cut, invisible on the cut itself.
    auto mesh = combine({makeBox({0, 0, 0}, {40, 40, 100}), insideOut(makeBox({10, 10, 55}, {30, 30, 90}))});
    labelShells(mesh);
    const Cutting cutting(mesh, {{0, 0, 1}, 50});
    REQUIRE(cutting.contacts.size() == 1);
    const auto& contact = cutting.contacts[0];
    CHECK(contact.clearance(10, 4).best().distance > 18.0); // stops short of it
    CHECK(contact.clearance(10, 12).best().distance < 8.0); // 10 mm of wall between two surfaces
    CHECK(contact.clearance(30, 4).best().distance > 18.0); // nothing below
}

TEST_CASE("Section contact: one for each pair of parts and each separate area", "[geometry][section]")
{
    // A table: the cut goes through its four legs.
    std::vector<Mesh> pieces{makeBox({0, 0, 50}, {100, 100, 60})};
    for (const double x : {5.0, 75.0})
        for (const double y : {5.0, 75.0})
            pieces.push_back(makeBox({x, y, 0}, {x + 20, y + 20, 55}));
    auto mesh = combine(pieces);
    labelShells(mesh);
    const Cutting cutting(mesh, {{0, 0, 1}, 20});
    CHECK(cutting.parts.size() == 5);
    CHECK(cutting.contacts.size() == 4);
    for (const auto& contact : cutting.contacts)
        CHECK(contact.area == Approx(400.0).epsilon(0.05));
}

TEST_CASE("Section contact: spread keeps points apart and away from walls", "[geometry][section]")
{
    const Cutting cutting(makeBox({0, 0, 0}, {60, 30, 40}), {{0, 0, 1}, 20});
    const auto    map    = cutting.contacts.at(0).clearance(5, 5);
    const auto    points = map.spread(8.0, 12.0, 10);
    CHECK(points.size() >= 4);
    for (std::size_t i = 0; i < points.size(); ++i)
    {
        CHECK(points[i].x >= 8.0);
        CHECK(points[i].x <= 52.0);
        CHECK(points[i].y >= 8.0);
        CHECK(points[i].y <= 22.0);
        for (std::size_t j = i + 1; j < points.size(); ++j)
            CHECK(length(points[i] - points[j]) >= 12.0 - 1e-9);
    }
    CHECK(map.spread(16.0, 1.0, 10).empty());
    CHECK(map.spread(8.0, 1000.0, 10).size() == 1);
}

TEST_CASE("Section pegs: the plug always fits its socket", "[geometry][section]")
{
    const PegJoint      pegs;
    const JointSettings settings{.clearance = 0.15};
    for (const double side : {12.0, 25.0, 60.0, 200.0}) // from one square peg to many round ones
    {
        const Cutting cutting(makeBox({0, 0, 0}, {side, side, 80}), {{0, 0, 1}, 40});
        const auto    joints = pegs.design(cutting.contacts.at(0), settings);
        REQUIRE_FALSE(joints.empty());
        for (const auto& joint : joints)
        {
            REQUIRE(joint.plug.size() == joint.socket.size());
            CHECK(joint.socket.back().height >= joint.plug.back().height + 0.3); // never touches the bottom
            // At each height of the plug, its outline is inside the socket's, by the clearance.
            for (std::size_t r = 0; r < joint.plug.size(); ++r)
            {
                std::vector<std::uint32_t> loop(joint.socket[r].outline.size());
                for (std::uint32_t i = 0; i < loop.size(); ++i)
                    loop[i] = i;
                for (std::size_t i = 0; i < joint.plug[r].outline.size(); ++i)
                {
                    const Vec2& p = joint.plug[r].outline[i];
                    CHECK(windingNumber(joint.socket[r].outline, loop, p) == 1);
                    const double gap = length(p - joint.socket[r].outline[i]);
                    CHECK(gap >= 0.149);
                }
            }
        }
    }
}

TEST_CASE("Section pegs: how many, how large", "[geometry][section]")
{
    SECTION("two or more on a normal section")
    {
        const Cutting cutting(makeBox({0, 0, 0}, {40, 40, 100}), {{0, 0, 1}, 50});
        const auto    joints = cutting.checkedPegs(cutting.contacts.at(0));
        CHECK(joints.size() >= 2);
        CHECK(joints[0].size == Approx(8.0).epsilon(0.05)); // a fifth of 40
        CHECK_FALSE(joints[0].pointsDown);
        CHECK(length(joints[0].position - joints[1].position) > 25.0); // in opposite corners
    }
    SECTION("enough of the largest on a large one")
    {
        const Cutting cutting(makeBox({0, 0, 0}, {200, 200, 100}), {{0, 0, 1}, 50});
        const auto    joints = cutting.checkedPegs(cutting.contacts.at(0));
        CHECK(joints.size() == PegJoint::kMaxCount);
        CHECK(joints[0].size == Approx(12.0));
    }
    SECTION("one that can't turn where two don't fit")
    {
        const Cutting cutting(makeBox({0, 0, 0}, {11, 11, 60}), {{0, 0, 1}, 30});
        const auto    joints = cutting.checkedPegs(cutting.contacts.at(0));
        REQUIRE(joints.size() == 1);
        // Not round: the middle of its sides is closer than its corners.
        const auto& outline  = joints[0].plug[1].outline;
        double      nearest  = std::numeric_limits<double>::infinity();
        double      furthest = 0.0;
        for (std::size_t i = 0; i < outline.size(); ++i)
        {
            const Vec2 middle = (outline[i] + outline[(i + 1) % outline.size()]) * 0.5;
            nearest           = std::min(nearest, length(middle - joints[0].position));
            furthest          = std::max(furthest, length(outline[i] - joints[0].position));
        }
        CHECK(furthest > 1.2 * nearest);
    }
    SECTION("none where the material is too thin")
    {
        const Cutting cutting(makeBox({0, 0, 0}, {5, 100, 60}), {{0, 0, 1}, 30});
        CHECK(cutting.checkedPegs(cutting.contacts.at(0)).empty());
    }
    SECTION("thin walls of a hollow part get none either")
    {
        auto mesh = combine({makeBox({0, 0, 0}, {60, 60, 100}), insideOut(makeBox({3, 3, 3}, {57, 57, 97}))});
        labelShells(mesh);
        const Cutting cutting(mesh, {{0, 0, 1}, 50});
        CHECK(cutting.checkedPegs(cutting.contacts.at(0)).empty());
    }
}

TEST_CASE("Section pegs: on the other part if only that one is thick enough", "[geometry][section]")
{
    // 8 mm above the cut: enough to hold a peg, not to receive one.
    const Cutting cutting(makeBox({0, 0, 0}, {40, 40, 48}), {{0, 0, 1}, 40});
    auto          contact = cutting.contacts.at(0);
    const auto    joints  = cutting.checkedPegs(contact);
    REQUIRE(joints.size() >= 2);
    CHECK(joints[0].pointsDown);

    contact.mayPointDown = false;
    const auto limited   = cutting.checkedPegs(contact);
    CHECK(std::ranges::none_of(limited, &Joint::pointsDown));
}

TEST_CASE("Section pegs: in the middle of a rounded, sloping part", "[geometry][section]")
{
    const auto sphere = makeSphere({0, 0, 0}, 30, 4);
    for (const double offset : {-20.0, -8.0, 0.5, 15.0, 22.0})
    {
        INFO("cut at " << offset);
        const Cutting cutting(sphere, {{0, 0, 1}, offset});
        (void) cutting.checkedPegs(cutting.contacts.at(0));
    }
}

TEST_CASE("Section pegs: joints already in a part are kept clear of", "[geometry][section]")
{
    const Plane                          plane{{0, 0, 1}, 50};
    auto                                 halves = split(makeBox({0, 0, 0}, {60, 30, 100}), plane, 0);
    const std::vector<Mesh>              parts{halves.below, halves.above};
    const std::vector<std::vector<Box3>> taken{{}, {Box3{{0, 0, 50}, {30, 30, 60}}}}; // half of the part above
    const auto                           contacts = findContacts(parts, facesOf(parts), taken, plane, 0);
    REQUIRE(contacts.size() == 1);
    const auto joints = PegJoint{}.design(contacts[0], {});
    REQUIRE_FALSE(joints.empty());
    for (const auto& joint : joints)
        CHECK(joint.position.x - joint.room.radius >= 30.0 - 1e-6);
}

TEST_CASE("Section joints: found by name", "[geometry][section]")
{
    REQUIRE_FALSE(jointTypes().empty());
    CHECK(findJointType("pegs") == jointTypes().front());
    CHECK(findJointType("nails") == nullptr);
    for (const auto* type : jointTypes())
        CHECK(findJointType(type->id()) == type);
    for (const auto* id : {"tenons", "dovetails", "dowels", "magnets"})
        CHECK(findJointType(id) != nullptr);
}

TEST_CASE("Section joints: every type leaves solid walls, and fits", "[geometry][section]")
{
    const JointSettings settings;

    struct Case
    {
        const char* name;
        Mesh        mesh;
        double      height;
    };

    auto hollow = combine({makeBox({0, 0, 0}, {80, 80, 100}), insideOut(makeBox({25, 25, 60}, {55, 55, 90}))});
    labelShells(hollow);
    const std::vector<Case> cases{{"a square bar", makeBox({0, 0, 0}, {40, 40, 100}), 50},
                                  {"a plank", makeBox({0, 0, 0}, {120, 16, 100}), 50},
                                  {"a large block", makeBox({0, 0, 0}, {200, 150, 100}), 50},
                                  {"a ball", makeSphere({0, 0, 0}, 40, 4), 9},
                                  {"a cavity just above", hollow, 45}};
    for (const auto* type : jointTypes())
        for (const auto& [name, mesh, height] : cases)
        {
            INFO(type->id() << " in " << name);
            const Cutting cutting(mesh, {{0, 0, 1}, height});
            for (const auto& contact : cutting.contacts)
            {
                const auto joints = type->design(contact, settings);
                CHECK_FALSE(joints.empty());
                for (const auto& joint : joints)
                {
                    CHECK(joint.strength > 0.0);
                    CHECK(joint.plug.front().outline.size() == joint.plug.back().outline.size());
                    for (const auto& [part, side] : {std::pair{contact.below, Side::Below}, std::pair{contact.above, Side::Above}})
                    {
                        Loft       loft   = loftOn(joint, side);
                        const bool carved = (loft.back().height > 0.0) == (side == Side::Above);
                        if (!carved)
                            loft.resize(1); // the rest is not in the part
                        CHECK(thinnestWall(cutting.parts[part], loft, cutting.plane, 0) >= settings.minWall * 0.999);
                    }
                    if (!joint.loose)
                        CHECK(clears(joint, {}, 0.0));
                }
                for (std::size_t i = 0; i < joints.size(); ++i)
                    for (std::size_t j = i + 1; j < joints.size(); ++j)
                        CHECK(length(joints[i].position - joints[j].position) >= joints[i].room.radius + joints[j].room.radius - 1e-6);
            }
        }
}

TEST_CASE("Section tenons: laid along the material", "[geometry][section]")
{
    const Cutting cutting(makeBox({0, 0, 0}, {14, 90, 80}), {{0, 0, 1}, 40});
    const auto*   tenons = findJointType("tenons");
    REQUIRE(tenons != nullptr);
    const auto joints = tenons->design(cutting.contacts.at(0), {});
    REQUIRE_FALSE(joints.empty());
    for (const auto& joint : joints)
    {
        double across = 0.0;
        double along  = 0.0;
        for (const auto& p : joint.plug[1].outline)
        {
            across = std::max(across, std::abs(p.x - joint.position.x));
            along  = std::max(along, std::abs(p.y - joint.position.y));
        }
        CHECK(along == Approx(2.5 * across).epsilon(0.01));
    }
    // More than pegs would hold there.
    double tenonStrength = 0.0;
    for (const auto& joint : joints)
        tenonStrength += joint.strength;
    double pegStrength = 0.0;
    for (const auto& joint : PegJoint{}.design(cutting.contacts.at(0), {}))
        pegStrength += joint.strength;
    CHECK(tenonStrength > pegStrength);
}

TEST_CASE("Section dovetails: go in, slide, and lock", "[geometry][section]")
{
    const auto* dovetails = findJointType("dovetails");
    REQUIRE(dovetails != nullptr);
    for (const bool under : {false, true}) // from the part above, if only it is thick enough to hold what the other receives
    {
        INFO((under ? "thin above" : "thick above"));
        const Cutting cutting(makeBox({0, 0, 0}, {60, 60, under ? 48.0 : 80.0}), {{0, 0, 1}, 40});
        const auto    joints = dovetails->design(cutting.contacts.at(0), {});
        REQUIRE_FALSE(joints.empty());
        for (const auto& joint : joints)
        {
            CHECK(length(joint.slide) > 0.0);
            CHECK(joint.slide == joints.front().slide);
            // Seen from the hole, what goes in moves with the part above, or against it.
            const Vec2 start = joint.slide * (joint.pointsDown ? -1.0 : 1.0);
            for (int i = 0; i <= 20; ++i)
            {
                CHECK(clears(joint, start, joint.length * i / 20.0)); // straight down
                CHECK(clears(joint, start * (i / 20.0), 0.0));        // then along the cut
            }
            CHECK_FALSE(clears(joint, {}, 0.5));            // locked: it can't be lifted
            CHECK_FALSE(clears(joint, start * -0.05, 0.0)); // nor slide any further
        }
    }
}

TEST_CASE("Section dovetails: all those of a cut slide together", "[geometry][section]")
{
    // Two legs of different sizes, one long along X and the other along Y.
    auto mesh = combine({makeBox({0, 0, 50}, {200, 100, 80}), makeBox({5, 5, 0}, {85, 45, 55}), makeBox({130, 5, 0}, {170, 95, 55})});
    labelShells(mesh);
    const Cutting cutting(mesh, {{0, 0, 1}, 25});
    REQUIRE(cutting.contacts.size() == 2);
    const auto joints = findJointType("dovetails")->designTogether(cutting.contacts, {}, {});
    REQUIRE(joints.size() == 2);
    REQUIRE_FALSE(joints[0].empty());
    REQUIRE_FALSE(joints[1].empty());
    for (const auto& of : joints)
        for (const auto& joint : of)
        {
            CHECK(joint.slide == joints[0][0].slide);
            CHECK(joint.pointsDown == joints[0][0].pointsDown);
        }
}

TEST_CASE("Section dowels and magnets: a hole on each side for the piece", "[geometry][section]")
{
    const Cutting cutting(makeBox({0, 0, 0}, {40, 40, 100}), {{0, 0, 1}, 50});
    const double  gap = JointSettings{}.clearance;
    for (const auto* id : {"dowels", "magnets"})
    {
        INFO(id);
        const auto joints = findJointType(id)->design(cutting.contacts.at(0), {});
        CHECK(joints.size() >= 2);
        for (const auto& joint : joints)
        {
            REQUIRE(joint.loose);
            const double below = -loftOn(joint, Side::Below).back().height;
            const double above = loftOn(joint, Side::Above).back().height;
            CHECK(below > 0.0);
            CHECK(above > 0.0);
            // Room for one dowel, or two magnets.
            const double needed = joint.loose->length * (joint.loose->kind == LoosePiece::Kind::Magnet ? 2.0 : 1.0);
            CHECK(below + above > needed);
            CHECK(below + above < needed + 1.0);
            for (const auto& ring : joint.socket)
                for (const auto& p : ring.outline)
                    CHECK(length(p - joint.position) >= joint.loose->diameter / 2.0 + gap - 1e-9);

            const Mesh piece = meshOf(*joint.loose);
            CHECK(isClosed(piece));
            CHECK(volumeOf(piece) > 0.0);
            const Box3 box = bounds(piece);
            CHECK(box.size().z == Approx(joint.loose->length));
            CHECK(std::max(box.size().x, box.size().y) <= joint.loose->diameter + 1e-9);
        }
    }
    SECTION("a dowel alone can't turn")
    {
        const Cutting thin(makeBox({0, 0, 0}, {12, 12, 60}), {{0, 0, 1}, 30});
        const auto    joints = findJointType("dowels")->design(thin.contacts.at(0), {});
        REQUIRE(joints.size() == 1);
        CHECK(joints[0].loose->square);
        CHECK(isClosed(meshOf(*joints[0].loose)));
    }
}
