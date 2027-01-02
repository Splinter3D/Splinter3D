#include "application/service/assembly_motion.hpp"
#include "application/service/assembly_show.hpp"
#include "application/service/part_colours.hpp"
#include "application/tasks/scene_editor.hpp"
#include "application/tasks/section_tasks.hpp"
#include "application/tasks/split_history.hpp"
#include "application/tasks/task_manager.hpp"
#include "geometry/section/mesh.hpp"
#include "support/meshes.hpp"

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <cstddef>
#include <optional>
#include <ranges>
#include <string>
#include <utility>
#include <vector>

using application::service::Assembly;
using application::service::AssemblyMotion;
using application::service::AssemblyShow;
using application::service::Box3;
using application::service::BuildVolume;
using application::service::ModelId;
using application::service::namesOf;
using application::service::Placement;
using application::service::Plane;
using application::service::SceneService;
using application::service::Transform;
using application::service::Vec3;
using application::tasks::SceneServiceEditor;
using application::tasks::SectionLayout;
using application::tasks::SectionOptions;
using application::tasks::SectionReport;
using application::tasks::SplitHistory;
using application::tasks::TaskManager;
using Catch::Approx;
using geometry::section::toShape;
using tests::support::makeBox;

namespace
{
    const BuildVolume kSmallPrinter{.width = 60, .depth = 60, .height = 60};

    struct SplitFixture
    {
        SceneService                 scene;
        SceneServiceEditor           editor{scene};
        TaskManager                  manager;
        SplitHistory                 history;
        std::optional<SectionReport> cut;

        ModelId add(const std::string& name, const geometry::section::Mesh& mesh, const Transform& where = {})
        {
            scene.add(name, toShape(mesh));
            scene.setTransform(static_cast<int>(scene.size()) - 1, where);
            return scene.models().back().id;
        }

        std::vector<ModelId> split(ModelId id, const SectionOptions& options)
        {
            cut.reset();
            manager.submit(application::tasks::sectionTask(scene, editor, id, options, [this](const SectionReport& report) { cut = report; }));
            REQUIRE(cut);
            REQUIRE(cut->models.size() > 1);
            history.add(*cut);
            return cut->models;
        }

        [[nodiscard]] Placement placeOf(ModelId id) const
        {
            return application::service::placementOf(scene.find(id)->transform);
        }

        // As it starts from where the models are.
        [[nodiscard]] AssemblyMotion motionOf(Assembly assembly) const
        {
            std::vector<Placement> from;
            std::vector<Placement> looseFrom;
            for (const auto& part : assembly.parts)
                from.push_back(placeOf(part.model));
            for (const auto& piece : assembly.loose)
                looseFrom.push_back(piece.isMagnet ? Placement{} : placeOf(piece.model).after(piece.inModel));
            return {std::move(assembly), std::move(from), std::move(looseFrom)};
        }

        [[nodiscard]] AssemblyMotion motion() const
        {
            auto all = history.assemblies(scene.ids());
            REQUIRE(all.size() == 1);
            return motionOf(std::move(all.front()));
        }
    };

    // How far a place is from another, for what fits in a box.
    double apart(const Placement& a, const Placement& b, const Box3& box)
    {
        return std::max({length(a(box.min) - b(box.min)), length(a(box.max) - b(box.max)), length(a(Vec3{box.min.x, box.max.y, box.min.z}) - b(Vec3{box.min.x, box.max.y, box.min.z}))});
    }

    // Whether these parts are to each other as in the model.
    bool areTogether(const AssemblyMotion& motion, const std::vector<std::size_t>& parts, double time)
    {
        const auto& all   = motion.assembly().parts;
        const auto  whole = motion.partAt(parts.front(), time).after(inverse(all[parts.front()].assembled));
        return std::ranges::all_of(parts, [&](std::size_t part) { return apart(motion.partAt(part, time), whole.after(all[part].assembled), all[part].box) < 1e-6; });
    }

    std::vector<std::size_t> everyPart(const AssemblyMotion& motion)
    {
        std::vector<std::size_t> parts(motion.assembly().parts.size());
        for (std::size_t i = 0; i < parts.size(); ++i)
            parts[i] = i;
        return parts;
    }

    // Nothing jumps from one moment to the next, whatever the time.
    void checkSmooth(const AssemblyMotion& motion)
    {
        constexpr int kMoments = 2000;
        const double  size     = length(motion.bounds().size());
        double        farthest = 0.0;
        for (int i = 1; i <= kMoments; ++i)
        {
            const double before = motion.duration() * (i - 1) / kMoments;
            const double after  = motion.duration() * i / kMoments;
            for (const auto part : everyPart(motion))
                farthest = std::max(farthest, apart(motion.partAt(part, before), motion.partAt(part, after), motion.assembly().parts[part].box));
        }
        CHECK(farthest < 0.05 * size);
    }

    // From when the first part leaves until the model is down, something is always under way; and nothing starts or stops with a jolt.
    void checkFlows(const AssemblyMotion& motion)
    {
        constexpr double kStep = 1.0 / 60.0; // a picture
        const double     size  = length(motion.bounds().size());
        const auto       parts = everyPart(motion);
        const auto       at    = [&](std::size_t part, double time) { return motion.partAt(part, time)(motion.assembly().parts[part].box.center()); };
        double           still = 0.0;
        double           most  = 0.0;
        double           jolt  = 0.0;
        for (double time = 0.6; time < motion.marks().back(); time += kStep)
        {
            double fastest = 0.0;
            for (const auto part : parts)
            {
                const Vec3 now = at(part, time);
                fastest        = std::max(fastest, length(at(part, time + kStep) - now));
                jolt           = std::max(jolt, length(at(part, time + kStep) + at(part, time - kStep) - now * 2.0));
            }
            still = fastest < 2e-5 * size ? still + kStep : 0.0;
            most  = std::max(most, still);
        }
        CHECK(most < 0.25);         // seconds: only between the end of a step and the next one
        CHECK(jolt < 0.006 * size); // from one picture to the next
    }

    // Each step leaves its parts together, and they stay so.
    void checkSteps(const AssemblyMotion& motion)
    {
        const auto& steps = motion.assembly().steps;
        REQUIRE(motion.marks().size() == steps.size());
        CHECK(std::ranges::is_sorted(motion.marks()));
        for (std::size_t i = 0; i < steps.size(); ++i)
        {
            auto parts = steps[i].below;
            parts.insert(parts.end(), steps[i].above.begin(), steps[i].above.end());
            CHECK_FALSE(areTogether(motion, parts, i == 0 ? 0.0 : motion.marks()[i - 1]));
            for (std::size_t later = i; later < steps.size(); ++later)
                CHECK(areTogether(motion, parts, motion.marks()[later]));
            CHECK(areTogether(motion, parts, motion.duration()));
        }
    }
} // namespace

TEST_CASE_METHOD(SplitFixture, "Assembly motion: parts leave their plates and become the model", "[application][section][assembly]")
{
    split(add("bar.stl", makeBox({0, 0, 0}, {150, 40, 100}), {.moveX = 30, .moveZ = 5}), {.volume = kSmallPrinter});
    const auto motion = this->motion();
    const auto parts  = everyPart(motion);
    REQUIRE(parts.size() == cut->models.size());
    CHECK(motion.assembly().name == "bar");
    CHECK(motion.assembly().looseModels.empty());

    // At first, and until their step, where they were laid out.
    for (const auto part : parts)
    {
        CHECK(apart(motion.partAt(part, 0.0), placeOf(motion.assembly().parts[part].model), motion.assembly().parts[part].box) < 1e-9);
        CHECK(motion.isLying(part, 0.0));
        CHECK_FALSE(motion.isLying(part, motion.duration()));
    }
    checkSmooth(motion);
    checkFlows(motion);
    checkSteps(motion);

    // Once whole, it stands where the lowest part lay.
    CHECK(areTogether(motion, parts, motion.duration()));
    double lowest = 1e9;
    double ground = 1e9;
    for (const auto part : parts)
    {
        const auto& at = motion.assembly().parts[part];
        lowest         = std::min(lowest, application::service::boxAround(scene.find(at.model)->shape, motion.partAt(part, motion.duration())).min.z);
        ground         = std::min(ground, application::service::boxAround(scene.find(at.model)->shape, placeOf(at.model)).min.z);
    }
    CHECK(lowest == Approx(ground).margin(1e-3));
}

TEST_CASE_METHOD(SplitFixture, "Assembly motion: takes place over what still lies there", "[application][section][assembly]")
{
    split(add("bar.stl", makeBox({0, 0, 0}, {150, 40, 100})), {.volume = kSmallPrinter});
    const auto motion  = this->motion();
    double     highest = 0.0;
    for (const auto part : everyPart(motion))
        highest = std::max(highest, application::service::boxAround(scene.find(motion.assembly().parts[part].model)->shape, motion.partAt(part, 0.0)).max.z);
    for (std::size_t step = 0; step + 1 < motion.marks().size(); ++step)
        for (const auto part : everyPart(motion))
            if (const double time = motion.marks()[step]; !motion.isLying(part, time))
                CHECK(application::service::boxAround(scene.find(motion.assembly().parts[part].model)->shape, motion.partAt(part, time)).min.z > highest);
}

TEST_CASE_METHOD(SplitFixture, "Assembly motion: two sides close straight along the way they were cut apart", "[application][section][assembly]")
{
    split(add("bar.stl", makeBox({0, 0, 0}, {100, 30, 30})), {.volume = {.width = 220, .depth = 220, .height = 250}, .plane = Plane{{1, 0, 0}, 50}});
    const auto  motion = this->motion();
    const auto& step   = motion.assembly().steps.at(0);
    const auto  offAt  = [&](double time) {
        const auto& parts = motion.assembly().parts;
        const auto  whole = motion.partAt(step.below[0], time).after(inverse(parts[step.below[0]].assembled));
        return whole.rotation * (parts[step.above[0]].assembled.move) + whole.move - motion.partAt(step.above[0], time).move;
    };
    const double over   = motion.marks()[0];
    int          closer = 0;
    for (int i = 1; i <= 40; ++i) // the last half second of the step: both are there
    {
        const Vec3 off = offAt(over - 0.5 + i / 80.0);
        CHECK(length(off - step.apart * dot(off, step.apart)) < 1e-6);
        closer += length(off) < length(offAt(over - 0.5 + (i - 1) / 80.0)) ? 1 : 0;
    }
    // Before, one came from aside: straight on by the time they are close.
    const double apart = length(offAt(over - 0.9));
    for (int i = 0; i <= 40; ++i)
    {
        const Vec3 off = offAt(over - 0.9 + i / 100.0);
        if (length(off) < 0.9 * apart)
            CHECK(length(off - step.apart * dot(off, step.apart)) < 0.2 * length(off));
    }
    CHECK(closer > 20);
    CHECK(length(offAt(over)) < 1e-6);
}

TEST_CASE_METHOD(SplitFixture, "Assembly motion: parts left in place move apart, then come back", "[application][section][assembly]")
{
    split(add("bar.stl", makeBox({0, 0, 0}, {150, 40, 100}), {.moveX = 30, .moveZ = 5, .rotateZ = 20}), {.volume = kSmallPrinter, .layout = SectionLayout::Assembled});
    const auto motion = this->motion();
    const auto parts  = everyPart(motion);
    CHECK(areTogether(motion, parts, 0.0));
    CHECK_FALSE(areTogether(motion, parts, 1.6)); // all of them have moved
    CHECK(areTogether(motion, parts, motion.duration()));
    for (const auto part : parts)
        CHECK(apart(motion.partAt(part, 0.0), motion.partAt(part, motion.duration()), motion.assembly().parts[part].box) < 1e-3);
    checkSmooth(motion);
}

TEST_CASE_METHOD(SplitFixture, "Assembly motion: dowels and magnets go in before the sides close", "[application][section][assembly]")
{
    const std::string joint = GENERATE(std::string("dowels"), std::string("magnets"));
    CAPTURE(joint);
    split(add("bar.stl", makeBox({0, 0, 0}, {100, 30, 30})), {.volume = {.width = 220, .depth = 220, .height = 250}, .joint = joint, .plane = Plane{{1, 0, 0}, 50}});
    const auto  motion = this->motion();
    const auto& made   = motion.assembly();
    const bool  isIron = joint == "magnets";
    REQUIRE_FALSE(made.loose.empty());
    CHECK(made.looseModels == cut->dowels);
    CHECK(made.looseModels.empty() == isIron);
    CHECK(made.steps.at(0).loose.size() == made.loose.size());
    for (std::size_t i = 0; i < made.loose.size(); ++i)
    {
        const auto& piece = made.loose[i];
        const auto  first = motion.looseAt(i, 0.0);
        CHECK(piece.isMagnet == isIron);
        CHECK(first.has_value() != isIron);
        const auto last = motion.looseAt(i, motion.duration());
        REQUIRE(last);
        const auto whole = motion.partAt(0, motion.duration()).after(inverse(made.parts[0].assembled));
        CHECK(length(last->move - whole(piece.assembled.move)) < 1e-6);
        if (first) // where it is in the model of all of them: that has some of its triangles there
        {
            const auto box = application::service::boxAround(piece.shape, *first);
            const auto all = application::service::boxAround(scene.find(piece.model)->shape, placeOf(piece.model));
            CHECK(length(all.min - Vec3{std::min(all.min.x, box.min.x), std::min(all.min.y, box.min.y), std::min(all.min.z, box.min.z)}) < 1e-3);
            CHECK(length(all.max - Vec3{std::max(all.max.x, box.max.x), std::max(all.max.y, box.max.y), std::max(all.max.z, box.max.z)}) < 1e-3);
            CHECK(box.min.z == Approx(all.min.z).margin(1e-3)); // it lies on the plate
        }
    }
}

TEST_CASE_METHOD(SplitFixture, "Assembly motion: parts that were cut again go together first", "[application][section][assembly]")
{
    const SectionOptions byHand{.volume = {.width = 220, .depth = 220, .height = 250}};
    const auto           cutAt = [&](ModelId id, const Plane& plane) {
        auto options  = byHand;
        options.plane = plane;
        return split(id, options);
    };
    const auto bar    = add("bar.stl", makeBox({0, 0, 0}, {160, 20, 20}));
    const auto halves = cutAt(bar, {{1, 0, 0}, 80});
    // It lies somewhere else, turned, when it is cut again: along its own length, wherever that is now.
    const auto  box   = application::service::boxAround(scene.find(halves[1])->shape, placeOf(halves[1]));
    const Vec3  size  = box.size();
    const Plane plane = size.x > std::max(size.y, size.z) ? Plane{{1, 0, 0}, box.center().x} : size.y > size.z ? Plane{{0, 1, 0}, box.center().y}
                                                                                                               : Plane{{0, 0, 1}, box.center().z};
    const auto  ends  = cutAt(halves[1], plane);

    const auto  motion = this->motion();
    const auto& made   = motion.assembly();
    REQUIRE(made.parts.size() == 3);
    CHECK(made.parts[0].number == "1");
    CHECK(made.parts[1].number == "2-1");
    CHECK(made.parts[2].number == "2-2");
    REQUIRE(made.steps.size() == 2);
    CHECK(made.steps[0].below.size() + made.steps[0].above.size() == 2);
    CHECK(made.steps[1].below.size() + made.steps[1].above.size() == 3);
    checkSteps(motion);
    checkSmooth(motion);

    // Put together, they make the bar again.
    Box3 whole;
    for (const auto& part : made.parts)
        whole.add(application::service::boxAround(scene.find(part.model)->shape, part.assembled).min), whole.add(application::service::boxAround(scene.find(part.model)->shape, part.assembled).max);
    CHECK(length(whole.size() - Vec3{160, 20, 20}) < 0.01);

    // What is gone is left out, with the steps that need it.
    const auto left = history.assemblies({ends[0], ends[1]});
    REQUIRE(left.size() == 1);
    CHECK(left[0].parts.size() == 2);
    CHECK(left[0].steps.size() == 1);
    const auto alone = history.assemblies({halves[0]});
    REQUIRE(alone.size() == 1);
    CHECK(alone[0].steps.empty());
    CHECK(history.assemblies({bar}).empty());
}

TEST_CASE("Assembly motion: names a few parts and counts the others", "[application][section][assembly]")
{
    Assembly made;
    for (const char* number : {"01", "02", "03", "04", "05", "06"})
        made.parts.push_back({.number = number, .assembled = {}, .box = {}});
    made.steps.push_back({.below = {0, 1, 2, 3, 4}, .above = {5}, .apart = {0, 0, 1}, .slide = {}, .loose = {}});
    CHECK(namesOf(made, 0).above == "06");
    CHECK(namesOf(made, 0).below == "01, 02, 03, 04 (+1)");
}

TEST_CASE("Assembly motion: many steps go faster, so that all of it stays short", "[application][section][assembly]")
{
    constexpr std::size_t  kParts = 300;
    Assembly               made;
    std::vector<Placement> from;
    for (std::size_t i = 0; i < kParts; ++i)
    {
        Box3 box;
        box.add(Vec3{-5, -5, -5});
        box.add(Vec3{5, 5, 5});
        made.parts.push_back({.number = std::to_string(i), .assembled = {{}, {0, 0, 10.0 * static_cast<double>(i)}}, .box = box});
        from.push_back({{}, {20.0 * static_cast<double>(i), 0, 5}});
        if (i > 0)
        {
            std::vector<std::size_t> below(i);
            for (std::size_t k = 0; k < i; ++k)
                below[k] = k;
            made.steps.push_back({.below = below, .above = {i}, .apart = {0, 0, 1}, .slide = {}, .loose = {}});
        }
    }
    const AssemblyMotion motion(std::move(made), std::move(from), {});
    CHECK(motion.duration() <= 90.0 + 1e-9);
    CHECK(motion.marks().back() < motion.duration());
    CHECK(areTogether(motion, everyPart(motion), motion.duration()));

    const AssemblyMotion nothing({}, {}, {});
    CHECK(nothing.marks().empty());
    CHECK(nothing.bounds().empty());
}

namespace
{
    // So many parts on top of each other, one step each.
    AssemblyMotion pile(std::size_t parts)
    {
        Assembly               made;
        std::vector<Placement> from;
        for (std::size_t i = 0; i < parts; ++i)
        {
            Box3 box;
            box.add(Vec3{-5, -5, -5});
            box.add(Vec3{5, 5, 5});
            made.parts.push_back({.number = std::to_string(i + 1), .assembled = {{}, {0, 0, 10.0 * static_cast<double>(i)}}, .box = box});
            from.push_back({{}, {20.0 * static_cast<double>(i), 0, 5}});
            if (i > 0)
                made.steps.push_back({.below = {i - 1}, .above = {i}, .apart = {0, 0, 1}, .slide = {}, .loose = {}});
        }
        return {std::move(made), std::move(from), {}};
    }
} // namespace

TEST_CASE("Assembly show: models take turns on one timeline", "[application][section][assembly]")
{
    std::vector<AssemblyMotion> motions;
    motions.push_back(pile(3));
    motions.push_back(pile(2));
    AssemblyShow show(std::move(motions));
    REQUIRE(show.steps().size() == 3);
    const double first = show.motions()[0].duration();
    CHECK(show.duration() == Approx(first + show.motions()[1].duration()));
    CHECK(show.steps()[2].model == 1);
    CHECK(show.steps()[2].number == 0);
    CHECK(show.steps()[2].over == Approx(first + show.motions()[1].marks()[0]));
    CHECK(show.timeOf(1) == 0.0);

    show.seek(first + 0.5);
    CHECK(show.timeOf(0) == Approx(first));
    CHECK(show.timeOf(1) == Approx(0.5));
    CHECK(show.step() == 2);
    show.seek(1e9);
    CHECK(show.time() == show.duration());
    CHECK(show.step() == 2);
    show.seek(-1.0);
    CHECK(show.time() == 0.0);
    CHECK(show.step() == 0);
}

TEST_CASE("Assembly show: steps forwards and backwards stop where a step is over", "[application][section][assembly]")
{
    std::vector<AssemblyMotion> motions;
    motions.push_back(pile(4));
    AssemblyShow show(std::move(motions));
    const auto&  steps = show.steps();
    show.play();
    show.toNext();
    CHECK_FALSE(show.isPlaying());
    CHECK(show.time() == steps[0].over);
    CHECK(show.step() == 0); // it shows what that one did
    show.toNext();
    CHECK(show.time() == steps[1].over);
    show.toNext();
    CHECK(show.time() == show.duration()); // the last one: down on the ground
    show.toNext();
    CHECK(show.time() == show.duration());
    show.toPrevious();
    CHECK(show.time() == steps[1].over);
    show.seek(0.5 * (steps[0].over + steps[1].over));
    show.toPrevious();
    CHECK(show.time() == steps[0].over);
    show.toPrevious();
    CHECK(show.time() == 0.0);
    show.toPrevious();
    CHECK(show.time() == 0.0);
}

TEST_CASE("Assembly show: plays at its speed, stops at the end or starts again", "[application][section][assembly]")
{
    std::vector<AssemblyMotion> motions;
    motions.push_back(pile(2));
    AssemblyShow show(std::move(motions));
    CHECK_FALSE(show.advance(1.0)); // not playing yet
    CHECK(show.time() == 0.0);
    show.play();
    CHECK(show.advance(0.5));
    CHECK(show.time() == Approx(0.5));
    show.setSpeed(0.5);
    show.advance(0.5);
    CHECK(show.time() == Approx(0.75));

    show.advance(1000.0);
    CHECK(show.isOver());
    CHECK_FALSE(show.advance(0.1));
    CHECK_FALSE(show.isPlaying());
    show.play(); // from the start
    CHECK(show.time() == 0.0);

    show.setLooping(true);
    show.advance(1000.0);
    CHECK(show.advance(0.1)); // it waits
    CHECK(show.isOver());
    show.advance(5.0);
    CHECK(show.time() == 0.0);
    CHECK(show.isPlaying());

    AssemblyShow nothing({});
    CHECK(nothing.steps().empty());
    CHECK(nothing.step() == 0);
    nothing.toNext();
    nothing.toPrevious();
    CHECK(nothing.time() == 0.0);
}

TEST_CASE("Assembly show: step by step, nothing is seen moving", "[application][section][assembly]")
{
    std::vector<AssemblyMotion> motions;
    motions.push_back(pile(3));
    AssemblyShow show(std::move(motions));
    const double first = show.steps()[0].over;
    show.seek(0.5 * first);
    CHECK(show.shown() == show.time());
    show.setStepped(true);
    CHECK(show.shown() == 0.0);
    CHECK(show.timeOf(0) == 0.0);
    CHECK(show.time() == Approx(0.5 * first)); // the timeline goes on
    show.seek(0.0);
    show.toNext();
    CHECK(show.shown() == first);
    show.seek(0.5 * (first + show.steps()[1].over));
    CHECK(show.timeOf(0) == first);
    show.seek(show.duration());
    CHECK(show.shown() == show.duration());
}

TEST_CASE("Part colours: those that touch are told apart", "[application][section][assembly][guide]")
{
    using application::service::coloursOf;
    // A row of parts, and one that touches all of them.
    std::vector<std::vector<std::size_t>> touching(25);
    const auto                            join = [&](std::size_t a, std::size_t b) {
        touching[a].push_back(b);
        touching[b].push_back(a);
    };
    for (std::size_t i = 2; i < touching.size(); ++i)
    {
        join(i - 1, i);
        join(0, i);
    }
    const auto colours = coloursOf(touching);
    for (std::size_t i = 0; i < touching.size(); ++i)
        for (const auto other : touching[i])
            CHECK(colours[i] != colours[other]);
    CHECK(coloursOf({}).empty());
}
