#include "geometry/section/contact.hpp"
#include "geometry/section/cut.hpp"
#include "geometry/section/joint.hpp"
#include "geometry/section/joints/automatic_joint.hpp"
#include "geometry/section/sectioning.hpp"
#include "geometry/section/strength.hpp"
#include "support/meshes.hpp"

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <limits>
#include <numbers>
#include <string_view>
#include <vector>

using namespace geometry::section;
using Catch::Approx;
using tests::support::combine;
using tests::support::makeBox;

namespace
{
    constexpr double kInfinity = std::numeric_limits<double>::infinity();

    // The contacts left by cutting a mesh across Z.
    std::vector<Contact> contactsOf(const Mesh& mesh, double height)
    {
        const Plane           plane{{0, 0, 1}, height};
        auto                  halves = split(mesh, plane, 0);
        std::vector<Mesh>     parts;
        std::vector<CutFaces> faces;
        for (auto* half : {&halves.below, &halves.above})
            for (auto& solid : separate(*half))
                parts.push_back(std::move(solid));
        for (const auto& part : parts)
            faces.emplace_back(part);
        return findContacts(parts, faces, {}, plane, 0);
    }

    // A contact as wide and long as that, around the origin.
    Contact face(double wide, double deep)
    {
        auto contacts = contactsOf(makeBox({-wide / 2, -deep / 2, 0}, {wide / 2, deep / 2, 100}), 50);
        REQUIRE(contacts.size() == 1);
        return contacts.front();
    }

    Joint jointAt(const Vec2& at, double strength)
    {
        Joint joint;
        joint.position = at;
        joint.strength = strength;
        return joint;
    }

    double strengthOf(const std::vector<Joint>& joints)
    {
        double sum = 0.0;
        for (const auto& joint : joints)
            sum += joint.strength;
        return sum;
    }

    bool areAll(const std::vector<Joint>& joints, std::string_view type)
    {
        return !joints.empty() && std::ranges::all_of(joints, [&](const Joint& joint) { return joint.type == type; });
    }
} // namespace

TEST_CASE("Section contact: its middle and how far it goes", "[geometry][section]")
{
    const Contact contact = face(40, 20);
    CHECK(length(contact.center()) < 0.2);
    double right = 0.0;
    double left  = 0.0;
    for (const Vec2& p : contact.rim())
    {
        right = std::max(right, p.x);
        left  = std::min(left, p.x);
    }
    CHECK(right == Approx(20.0).margin(0.3));
    CHECK(left == Approx(-20.0).margin(0.3));
    CHECK(contact.distanceTo({5, 5}) == 0.0);
    CHECK(contact.distanceTo({30, 0}) == Approx(10.0).margin(0.5));
}

TEST_CASE("Section strength: loads shared between joints", "[geometry][section]")
{
    const Contact     contact = face(40, 40);
    const Material    plastic;
    const std::vector joints{jointAt({-10, 0}, 50.0), jointAt({10, 0}, 50.0)};
    const double      reach = std::sqrt(50.0 / std::numbers::pi);
    const auto        under = [&](const CutLoad& load) { return stressOf(joints, contact, load, plastic); };

    // Straight up: half on each.
    CHECK(under({.pull = 1000.0, .shear = {}, .bend = {}}).total == Approx(10.0 / plastic.betweenLayers).epsilon(1e-3));
    CHECK(under({.pull = 1000.0, .shear = {}, .bend = {}}).pull == Approx(10.0 / plastic.betweenLayers).epsilon(1e-3));
    // Pressed: the faces take it.
    CHECK(under({.pull = -1000.0, .shear = {}, .bend = {}}).safety() == kInfinity);
    CHECK(under({.pull = -1000.0, .shear = {}, .bend = {5000, 0}}).total == 0.0); // not enough to open
    // Aside.
    const auto sheared = under({.pull = 0.0, .shear = {0, 500}, .bend = {}});
    CHECK(sheared.total == Approx(5.0 * std::numbers::sqrt3 / plastic.betweenLayers).epsilon(0.01));
    CHECK(sheared.pull == 0.0);
    // Turned.
    CHECK(under({.pull = 0.0, .shear = {}, .bend = {}, .twist = 3000.0}).total ==
          Approx(3000.0 * (10.0 + reach) / (100.0 * (100.0 + reach * reach / 2.0)) * std::numbers::sqrt3 / plastic.betweenLayers).epsilon(0.01));
    // Bent open: around the edge at x = -18, the joints being 8 and 28 mm away.
    const double held = 50.0 * (8.0 * 8.0 + 28.0 * 28.0) + 2.0 * 50.0 * 50.0 / (4.0 * std::numbers::pi);
    CHECK(under({.pull = 0.0, .shear = {}, .bend = {8000, 0}}).total == Approx(8000.0 * (28.0 + reach) / held / plastic.betweenLayers).epsilon(0.03));
    // Across the way joints are lined up, both are as far from the edge: 18 mm.
    const double across = 2.0 * 50.0 * 18.0 * 18.0 + 2.0 * 50.0 * 50.0 / (4.0 * std::numbers::pi);
    CHECK(under({.pull = 0.0, .shear = {}, .bend = {0, 8000}}).total == Approx(8000.0 * (18.0 + reach) / across / plastic.betweenLayers).epsilon(0.03));
    // Pulled more than it is bent, it opens everywhere: nothing to lean on.
    const double alone = 1000.0 / 100.0 + 2000.0 * (10.0 + reach) / (2.0 * 50.0 * 100.0 + 2.0 * 50.0 * 50.0 / (4.0 * std::numbers::pi));
    CHECK(under({.pull = 1000.0, .shear = {}, .bend = {2000, 0}}).total == Approx(alone / plastic.betweenLayers).epsilon(0.03));

    CHECK(stressOf({}, contact, {.pull = 1.0, .shear = {}, .bend = {}}, plastic).safety() == 0.0);
    CHECK(stressOf({}, contact, {}, plastic).safety() == kInfinity);
}

TEST_CASE("Section strength: a dowel is stronger than a peg", "[geometry][section]")
{
    const Contact  contact = face(40, 40);
    const Material plastic;
    const CutLoad  load{.pull = 100.0, .shear = {20, 0}, .bend = {500, 0}};
    auto           dowel = jointAt({3, 0}, 50.0);
    const double   peg   = stressOf({&dowel, 1}, contact, load, plastic).total;
    dowel.loose          = LoosePiece{.kind = LoosePiece::Kind::Dowel, .diameter = 8.0, .length = 20.0};
    CHECK(stressOf({&dowel, 1}, contact, load, plastic).total == Approx(peg * plastic.betweenLayers / plastic.strength));
}

TEST_CASE("Section strength: a thick peg with little inside holds less", "[geometry][section][infill]")
{
    const Contact contact = face(40, 40);
    Material      plastic;
    const CutLoad load{.pull = 100.0, .shear = {}, .bend = {}};
    const auto    under = [&](const Joint& joint) { return stressOf({&joint, 1}, contact, load, plastic).total; };
    const Joint   thick = jointAt({}, std::numbers::pi * 16.0);
    const Joint   thin  = jointAt({}, std::numbers::pi);
    const double  solid = under(thick);
    const double  small = under(thin);

    // Walls of 1 mm out of a radius of 4: what is inside is 9 / 16 of it, and a tenth as stiff.
    plastic.core = {.stiffness = LayeredStiffness::even(0.1, plastic.poisson), .plastic = 0.2, .walls = 1.0, .caps = 0.8};
    CHECK(under(thick) == Approx(solid / (1.0 - 0.9 * 9.0 / 16.0)));
    CHECK(under(thin) == Approx(small)); // all walls
    // A magnet is not printed, and a dowel lies down: across the layers of what is inside.
    auto loose  = thick;
    loose.loose = LoosePiece{.kind = LoosePiece::Kind::Magnet, .diameter = 8.0, .length = 2.0};
    CHECK(under(loose) == Approx(solid));
    loose.loose            = LoosePiece{.kind = LoosePiece::Kind::Dowel, .diameter = 8.0, .length = 20.0};
    plastic.core.stiffness = {.aside = 0.2, .across = 0.0, .between = 0.0, .up = 0.1, .slide = 0.0};
    CHECK(under(loose) == Approx(solid * plastic.betweenLayers / plastic.strength / (1.0 - 0.8 * 9.0 / 16.0)));
}

TEST_CASE("Section strength: joints get tougher where they have to", "[geometry][section]")
{
    const JointSettings settings;
    for (const auto* type : {findJointType("pegs"), findJointType("tenons"), findJointType("dowels"), findJointType("dovetails"), findJointType("auto")})
    {
        INFO(type->id());
        std::vector<Contact> contacts{face(60, 60)};
        const auto           usual = designJoints(*type, contacts, settings);
        REQUIRE_FALSE(usual[0].empty());

        // As much as they bear easily: nothing changes.
        contacts[0].load       = CutLoad{.pull = 1.0, .shear = {}, .bend = {}};
        const double each      = 1.0 / safetyOf(contacts, usual, settings.material)[0]; // for a newton
        contacts[0].load->pull = 0.9 / (settings.safety * each);
        if (type->id() != "auto") // which picks another type
            CHECK(strengthOf(designJoints(*type, contacts, settings)[0]) == strengthOf(usual[0]));

        contacts[0].load->pull = 1.4 / (settings.safety * each);
        const auto tougher     = designJoints(*type, contacts, settings);
        CHECK(strengthOf(tougher[0]) > strengthOf(usual[0]));
        CHECK(safetyOf(contacts, tougher, settings.material)[0] > settings.safety / 1.4);
        if (type->id() != "tenons" && type->id() != "dovetails") // so large that not many more fit
            CHECK(safetyOf(contacts, tougher, settings.material)[0] >= settings.safety);

        contacts[0].load->pull = 1e6;
        const auto most        = designJoints(*type, contacts, settings);
        CHECK(strengthOf(most[0]) > strengthOf(usual[0]));
        CHECK(safetyOf(contacts, most, settings.material)[0] < 1.0);
    }
}

TEST_CASE("Section strength: two parts that touch twice share their loads", "[geometry][section]")
{
    // Two legs under one block.
    const auto table = combine({makeBox({-50, -10, 40}, {50, 10, 80})});
    auto       legs  = contactsOf(combine({table, makeBox({-50, -10, 0}, {-30, 10, 40.5}), makeBox({30, -10, 0}, {50, 10, 40.5})}), 20);
    REQUIRE(legs.size() == 2);
    legs[0].below = legs[1].below = 0;
    legs[0].above = legs[1].above = 1;
    std::vector<std::vector<Joint>> joints(2);
    joints[0] = {jointAt(legs[0].center(), 50.0)};
    joints[1] = {jointAt(legs[1].center(), 50.0)};
    const Material plastic;
    CHECK(safetyOf(legs, joints, plastic) == std::vector{kInfinity, kInfinity});

    // All the pull is known to go through one of them: a turn, for both.
    legs[0].load   = CutLoad{.pull = 100.0, .shear = {}, .bend = {}};
    legs[1].load   = CutLoad{};
    const auto one = safetyOf(legs, joints, plastic);
    CHECK(one[0] == one[1]);
    CHECK(one[0] == Approx(plastic.betweenLayers / (100.0 / 50.0)).epsilon(0.15));

    // Without a joint on the second, the first holds for both.
    joints[1].clear();
    CHECK(safetyOf(legs, joints, plastic)[1] > 0.0);
    // Parts of their own: each on its own.
    legs[1].above    = 2;
    const auto apart = safetyOf(legs, joints, plastic);
    CHECK(apart[0] == Approx(plastic.betweenLayers / 2.0).epsilon(1e-3));
    CHECK(apart[1] == kInfinity);
}

TEST_CASE("Section strength: a sliver without joints only matters if it has something to bear", "[geometry][section]")
{
    std::vector<Contact>                  contacts{face(20, 10)};
    const std::vector<std::vector<Joint>> none(1);
    const Material                        plastic;
    CHECK(safetyOf(contacts, none, plastic)[0] == kInfinity); // no load is known
    for (const CutLoad& hardly : {CutLoad{}, CutLoad{.pull = 5.0, .shear = {}, .bend = {}}, CutLoad{.pull = -500.0, .shear = {3, -3}, .bend = {5, 20}, .twist = 10}})
    {
        contacts[0].load = hardly;
        CHECK(safetyOf(contacts, none, plastic)[0] == kInfinity);
    }
    for (const CutLoad& some : {CutLoad{.pull = 100.0, .shear = {}, .bend = {}}, CutLoad{.pull = 0, .shear = {0, 60}, .bend = {}}, CutLoad{.pull = 0, .shear = {}, .bend = {200, 0}},
                                CutLoad{.pull = 0, .shear = {}, .bend = {}, .twist = 200}})
    {
        contacts[0].load = some;
        CHECK(safetyOf(contacts, none, plastic)[0] == 0.0);
    }
}

TEST_CASE("Automatic joints: pegs where parts are pressed, dovetails where they are pulled", "[geometry][section]")
{
    const auto*         automatic = findJointType("auto");
    const JointSettings settings;
    std::vector         contacts{face(60, 60)};
    CHECK(areAll(automatic->designTogether(contacts, settings, {})[0], "pegs")); // nothing to do

    contacts[0].standing = {.pull = -5.0, .shear = {}, .bend = {20, 0}}; // on top
    CHECK(areAll(automatic->designTogether(contacts, settings, {})[0], "pegs"));
    contacts[0].standing = {.pull = 5.0, .shear = {}, .bend = {20, 0}}; // hanging
    const auto hanging   = automatic->designTogether(contacts, settings, {})[0];
    CHECK(areAll(hanging, "dovetails"));
    CHECK(length(hanging[0].slide) > 0.0);

    // A load that is known matters more.
    contacts[0].load = CutLoad{.pull = -50.0, .shear = {}, .bend = {}};
    CHECK(areAll(automatic->designTogether(contacts, settings, {})[0], "pegs"));

    // Too thin for a tongue to slide in: tenons.
    std::vector thin{face(60, 11)};
    thin[0].standing = {.pull = 5.0, .shear = {}, .bend = {}};
    REQUIRE(findJointType("dovetails")->design(thin[0], settings).empty());
    CHECK(areAll(automatic->designTogether(thin, settings, {})[0], "tenons"));
    CHECK(automatic->design(face(4, 4), settings).empty());
}

TEST_CASE("Automatic joints: stronger ones where pegs would break", "[geometry][section]")
{
    const auto*         automatic = findJointType("auto");
    const JointSettings settings;
    std::vector         contacts{face(60, 60)};
    const auto          pegs   = findJointType("pegs")->design(contacts[0], settings);
    const auto          tenons = findJointType("tenons")->design(contacts[0], settings);
    contacts[0].load           = CutLoad{.pull = -10.0, .shear = {1.0, 0}, .bend = {}};
    const auto   most          = [&](const std::vector<Joint>& joints) { return 1.0 / (settings.safety * stressOf(joints, contacts[0], *contacts[0].load, settings.material).total); };
    const double byPegs        = most(pegs);
    const double byTenons      = most(tenons);
    REQUIRE(byTenons > 1.5 * byPegs);

    contacts[0].load->shear.x = 0.9 * byPegs;
    CHECK(areAll(automatic->designTogether(contacts, settings, {})[0], "pegs"));
    contacts[0].load->shear.x = 1.2 * byPegs;
    CHECK(areAll(automatic->designTogether(contacts, settings, {})[0], "tenons"));
}

TEST_CASE("Automatic joints: dovetails everywhere across a cut, or nowhere", "[geometry][section]")
{
    const auto*         automatic = findJointType("auto");
    const JointSettings settings;
    auto                contacts = contactsOf(combine({makeBox({-30, -30, 0}, {30, 30, 100}), makeBox({50, -30, 0}, {110, 30, 100})}), 50);
    REQUIRE(contacts.size() == 2);
    for (auto& contact : contacts)
        contact.standing = {.pull = 5.0, .shear = {}, .bend = {}};
    const auto both = automatic->designTogether(contacts, settings, {});
    REQUIRE(areAll(both[0], "dovetails"));
    REQUIRE(areAll(both[1], "dovetails"));
    CHECK(both[0][0].slide == both[1][0].slide);

    // One too thin for them, which other joints hold.
    contacts = contactsOf(combine({makeBox({-30, -30, 0}, {30, 30, 100}), makeBox({50, -30, 0}, {61, 30, 100})}), 50);
    REQUIRE(contacts.size() == 2);
    for (auto& contact : contacts)
        contact.standing = {.pull = 5.0, .shear = {}, .bend = {}};
    for (const auto& joints : automatic->designTogether(contacts, settings, {}))
        CHECK(areAll(joints, "tenons"));
}

namespace
{
    // An arm 500 mm long, held by its end at x = 0.
    Mesh arm()
    {
        return makeBox({0, -25, -25}, {500, 25, 25});
    }

    SectionSettings armSettings(std::string_view type, double newtons)
    {
        SectionSettings settings;
        settings.volume      = {.width = 220, .depth = 220, .height = 250};
        settings.joint       = findJointType(type);
        settings.loads       = {.forces = {{{500, 0, 25}, {0, 0, -newtons}}}, .held = {{0, 15, 15}, {0, -15, 15}, {0, 15, -15}, {0, -15, -15}}};
        settings.strainCells = 20'000; // fewer than usual, to be quick
        return settings;
    }

    // Where the cut nearest to the end that is held is.
    double nearestCut(const SectionResult& result)
    {
        double nearest = kInfinity;
        for (const auto& connection : result.connections)
            for (const Vec3& p : connection.at)
                nearest = std::min(nearest, p.x);
        return nearest;
    }
} // namespace

TEST_CASE("Sectioning: joints are designed for the loads", "[geometry][section]")
{
    auto       settings = armSettings("tenons", 115.0);
    const auto loaded   = sectionMesh(arm(), settings);
    REQUIRE(loaded.strain != nullptr);
    CHECK(loaded.issues.empty());
    REQUIRE(loaded.connections.size() == 2);
    for (const auto& connection : loaded.connections)
    {
        CHECK(connection.safety >= settings.joints.safety);
        CHECK(connection.safety < 100.0);
        // The part above the cut, further along the arm, pushes the other down.
        CHECK(connection.apart.x == Approx(1.0));
        CHECK(connection.load.z == Approx(-115.0).epsilon(1e-3));
        CHECK(connection.load.x == Approx(0.0).margin(0.2));
        REQUIRE(connection.types.size() == 1);
        CHECK(connection.types[0].type == "tenons");
        CHECK(connection.types[0].count == connection.joints);
    }

    settings.loads   = {};
    const auto usual = sectionMesh(arm(), settings);
    CHECK(usual.strain == nullptr);
    CHECK(usual.connections[0].safety == kInfinity);
    CHECK(usual.connections[0].load == Vec3{});
    double before = 0.0;
    double after  = 0.0;
    for (const auto& connection : usual.connections)
        before += connection.strength;
    for (const auto& connection : loaded.connections)
        after += connection.strength;
    CHECK(after > before);
    CHECK(nearestCut(loaded) > nearestCut(usual) + 5.0); // away from where it bends most

    // However strong the force, it only moves cuts: no part more than it takes.
    for (const double newtons : {5.0, 80.0, 1000.0})
        CHECK(sectionMesh(arm(), armSettings("tenons", newtons)).parts.size() == usual.parts.size());
}

TEST_CASE("Sectioning: tells what loads are too much", "[geometry][section]")
{
    const auto has = [](const SectionResult& result, IssueKind kind) { return std::ranges::any_of(result.issues, [&](const Issue& issue) { return issue.kind == kind; }); };
    // Magnets are weak.
    const auto magnets = sectionMesh(arm(), armSettings("magnets", 40.0));
    CHECK(has(magnets, IssueKind::WeakJoint));
    CHECK_FALSE(has(magnets, IssueKind::Overloaded));
    // More than the plastic itself can take.
    const auto broken = sectionMesh(arm(), armSettings("dowels", 2000.0));
    CHECK(has(broken, IssueKind::WeakJoint));
    CHECK(has(broken, IssueKind::Overloaded));
    CHECK(broken.strain->worst() > 1.0);
    CHECK(broken.strain->worstAt().x < 100.0);
    CHECK(broken.strain->at({100, 0, 25}) > broken.strain->at({400, 0, 25}));

    // One that is held by nothing.
    auto       settings = armSettings("pegs", 10.0);
    const auto apart    = sectionMesh(combine({arm(), makeBox({0, -25, 60}, {100, 25, 90})}), settings);
    CHECK(has(apart, IssueKind::LooseLoad));
}

TEST_CASE("Sectioning: loads follow a model that is cut askew", "[geometry][section]")
{
    // The arm turned by 40 degrees: it is cut along its own axes, and everything told in the model's.
    const Rotation turn     = Rotation{}.thenYaw(0.7);
    auto           settings = armSettings("auto", 40.0);
    Mesh           mesh     = arm();
    for (auto& p : mesh.vertices)
        p = turn * p;
    for (auto& force : settings.loads.forces)
        force = {turn * force.at, turn * force.newtons};
    for (auto& p : settings.loads.held)
        p = turn * p;
    const auto result = sectionMesh(mesh, settings);
    REQUIRE(result.connections.size() == 2);
    for (const auto& connection : result.connections)
    {
        CHECK(std::abs(dot(connection.apart, turn * Vec3{1, 0, 0})) == Approx(1.0).epsilon(0.01));
        CHECK(std::abs(connection.load.z) == Approx(40.0).epsilon(1e-3));
        CHECK(connection.safety >= settings.joints.safety);
        CHECK(connection.types.front().type != "auto");
    }
    CHECK(result.strain->at(turn * Vec3{30, 0, 25}) > 2.0 * result.strain->at(turn * Vec3{400, 0, 25}));
}
