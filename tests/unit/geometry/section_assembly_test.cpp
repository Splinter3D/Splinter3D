#include "geometry/section/assembly.hpp"
#include "geometry/section/sectioning.hpp"
#include "support/meshes.hpp"

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <numeric>
#include <vector>

using namespace geometry::section;
using Catch::Approx;
using tests::support::combine;
using tests::support::makeBox;

namespace
{
    Connection between(std::size_t below, std::size_t above, std::size_t cut, std::size_t joints = 2)
    {
        Connection connection;
        connection.below  = below;
        connection.above  = above;
        connection.cut    = cut;
        connection.joints = joints;
        connection.apart  = {0, 0, 1};
        return connection;
    }
} // namespace

TEST_CASE("Section assembly: cuts are undone from the last to the first", "[geometry][section]")
{
    // Cut 0 through the middle, then 1 on the first half and 2 on the second.
    const std::vector connections{between(0, 2, 0), between(1, 3, 0), between(0, 1, 1), between(2, 3, 2)};
    const auto        steps = assemblySteps(4, connections);
    REQUIRE(steps.size() == 3);
    CHECK(steps[0].cut == 2);
    CHECK(steps[0].parts() == std::vector<std::size_t>{2, 3});
    CHECK(steps[1].parts() == std::vector<std::size_t>{0, 1});
    REQUIRE(steps[2].pieces.size() == 2);
    CHECK(steps[2].pieces[0].parts == std::vector<std::size_t>{0, 1});
    CHECK(steps[2].pieces[0].step == 1U);
    CHECK_FALSE(steps[2].pieces[0].above);
    CHECK(steps[2].pieces[1].parts == std::vector<std::size_t>{2, 3});
    CHECK(steps[2].pieces[1].step == 0U);
    CHECK(steps[2].pieces[1].above);
    CHECK(steps[2].connections == std::vector<std::size_t>{0, 1});
    CHECK_FALSE(steps[0].pieces[0].step);
    CHECK(std::ranges::none_of(steps, &AssemblyStep::glue));
}

TEST_CASE("Section assembly: pieces that touch across a cut go together, others apart", "[geometry][section]")
{
    // A table on four legs (parts 0 to 3), and next to it a post cut by the same plane.
    const std::vector connections{between(0, 4, 0), between(1, 4, 0), between(2, 4, 0), between(3, 4, 0, 0), between(5, 6, 0)};
    const auto        steps = assemblySteps(8, connections); // 7 touches nothing
    REQUIRE(steps.size() == 2);
    CHECK(steps[0].pieces.size() == 5);
    CHECK(steps[0].pieces.back().parts == std::vector<std::size_t>{4});
    CHECK(steps[0].pieces.back().above);
    CHECK(steps[0].glue); // one leg has no joint
    CHECK(steps[1].parts() == std::vector<std::size_t>{5, 6});
    CHECK_FALSE(steps[1].glue);
    CHECK(assemblySteps(1, {}).empty());
}

TEST_CASE("Section assembly: every part of a split model is used once", "[geometry][section]")
{
    SectionSettings settings;
    settings.volume   = {.width = 100, .depth = 100, .height = 100};
    settings.joint    = findJointType("dovetails");
    const auto result = sectionMesh(combine({makeBox({0, 0, 0}, {250, 160, 80}), makeBox({0, 0, 70}, {80, 80, 260})}), settings);
    const auto steps  = assemblySteps(result.parts.size(), result.connections);
    REQUIRE_FALSE(steps.empty());
    std::vector<int> used(result.parts.size(), 0);
    for (std::size_t i = 0; i < steps.size(); ++i)
    {
        REQUIRE(steps[i].pieces.size() >= 2);
        CHECK_FALSE(steps[i].pieces.front().above);
        CHECK(steps[i].pieces.back().above);
        CHECK(length(steps[i].apart) == Approx(1.0));
        for (const auto& piece : steps[i].pieces)
        {
            if (piece.step)
                CHECK(steps[*piece.step].parts() == piece.parts);
            else
                ++used[piece.parts.at(0)];
            // On its side of the cut, whole.
            for (const auto c : steps[i].connections)
            {
                const auto& connection = result.connections[c];
                REQUIRE_FALSE(connection.at.empty());
                const double cut = dot(connection.at.front(), steps[i].apart);
                for (const auto part : piece.parts)
                    CHECK((dot(result.parts[part].assembled.move, steps[i].apart) > cut) == piece.above);
            }
        }
    }
    CHECK(std::ranges::all_of(used, [](int times) { return times == 1; }));
    CHECK(steps.back().parts().size() == result.parts.size());
    for (const auto& connection : result.connections)
        CHECK(connection.at.size() == std::max<std::size_t>(connection.joints, 1));
}
