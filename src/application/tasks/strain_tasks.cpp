#include "strain_tasks.hpp"

#include "application/tasks/section_monitor.hpp"
#include "geometry/section/error.hpp"
#include "geometry/section/joint.hpp"
#include "geometry/section/joint_strain.hpp"
#include "geometry/section/mesh.hpp"
#include "geometry/section/parallel.hpp"
#include "geometry/section/placement.hpp"
#include "geometry/section/strain.hpp"
#include "platform/locale/locale_manager.hpp"
#include "platform/logger/logger.hpp"
#include "platform/telemetry/sample.hpp"
#include "platform/threading/dispatcher.hpp"
#include "platform/threading/loop_team.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace application::tasks
{
    namespace
    {
        namespace section = geometry::section;
        using platform::locale::tr;
        using Problem = std::optional<std::string>;

        constexpr const char* kStrainOperation = "model.strain";

        // Runs body(monitor) on several threads, and says what it throws in the user's language.
        template <typename Body>
        void runStrain(TaskContext& context, const Body& body)
        {
            try
            {
                platform::threading::LoopTeam::run(platform::threading::Dispatcher::getInstance(), [&](platform::threading::LoopTeam& team) { body(monitorOf(context, team)); });
            }
            catch (const section::SectionError& error)
            {
                platform::logger::clog("[strain] ", error.what());
                throw std::runtime_error(tr("tasks.error.section_mesh"));
            }
        }

        StrainShades shadesOf(section::StrainDrawing drawing)
        {
            return std::make_shared<const StrainDrawing>(StrainDrawing{std::move(drawing.shape), std::move(drawing.shades)});
        }

        // A ball around a point; returns how many vertices that is.
        std::size_t addBall(section::Mesh& mesh, const service::Vec3& at, double radius)
        {
            constexpr std::uint32_t kRings = 9; // between the poles
            constexpr std::uint32_t kSides = 20;
            const auto              first  = static_cast<std::uint32_t>(mesh.vertices.size());
            for (std::uint32_t ring = 0; ring < kRings; ++ring)
                for (std::uint32_t side = 0; side < kSides; ++side)
                {
                    const double up     = std::numbers::pi * static_cast<double>(ring + 1) / static_cast<double>(kRings + 1);
                    const double around = 2.0 * std::numbers::pi * static_cast<double>(side) / static_cast<double>(kSides);
                    mesh.vertices.push_back(at + service::Vec3{std::sin(up) * std::cos(around), std::sin(up) * std::sin(around), -std::cos(up)} * radius);
                }
            const std::uint32_t low  = first + kRings * kSides;
            const std::uint32_t high = low + 1;
            mesh.vertices.push_back(at - service::Vec3{0.0, 0.0, radius});
            mesh.vertices.push_back(at + service::Vec3{0.0, 0.0, radius});
            for (std::uint32_t side = 0; side < kSides; ++side)
            {
                const std::uint32_t next = (side + 1) % kSides;
                mesh.triangles.push_back({{low, first + next, first + side}});
                mesh.triangles.push_back({{high, first + (kRings - 1) * kSides + side, first + (kRings - 1) * kSides + next}});
                for (std::uint32_t ring = 0; ring + 1 < kRings; ++ring)
                {
                    const std::uint32_t a = first + ring * kSides + side;
                    const std::uint32_t b = first + ring * kSides + next;
                    mesh.triangles.push_back({{a, b, b + kSides}});
                    mesh.triangles.push_back({{a, b + kSides, a + kSides}});
                }
            }
            return mesh.vertices.size() - first;
        }

        // As large as the joints, but never too small to be seen on a model of that size. In the colours of the parts: the same scale.
        StrainShades ballsOf(std::span<const StrainedJoint> joints, double size, double scale)
        {
            constexpr double kLeast = 0.008; // of the model
            if (joints.empty())
                return nullptr;
            section::Mesh mesh;
            StrainDrawing drawing;
            for (const auto& [joint, below, above] : joints)
                drawing.shades.insert(drawing.shades.end(), addBall(mesh, joint.at, std::max(joint.radius, kLeast * size)), static_cast<float>(std::min(joint.strain / scale, 1.0)));
            drawing.shape = section::toShape(mesh);
            return std::make_shared<const StrainDrawing>(std::move(drawing));
        }

        std::string numbersOf(const service::Assembly& assembly, const std::vector<std::size_t>& parts)
        {
            std::string all;
            for (const auto part : parts)
                all += (all.empty() ? "" : ", ") + assembly.parts.at(part).number;
            return all;
        }

        double sizeOf(const service::Assembly& assembly)
        {
            service::Box3 all;
            for (const auto& part : assembly.parts)
            {
                const service::Vec3 middle = part.box.center();
                const double        reach  = 0.5 * length(part.box.size());
                all.add(part.assembled(middle) - service::Vec3{reach, reach, reach});
                all.add(part.assembled(middle) + service::Vec3{reach, reach, reach});
            }
            return length(all.size());
        }

        // Tells of the joints, once what the parts do to each other is known.
        void addJoints(StrainReport& report, const service::Assembly& assembly, std::span<const section::BondStrain> strains)
        {
            for (std::size_t i = 0; i < strains.size(); ++i)
            {
                const auto& bond = assembly.bonds.at(i);
                report.isBare    = report.isBare || strains[i].isBare;
                for (const auto& joint : strains[i].joints)
                    report.joints.push_back({joint, numbersOf(assembly, bond.below), numbersOf(assembly, bond.above)});
            }
            report.balls = ballsOf(report.joints, sizeOf(assembly), report.scale);
        }

        // What a model says of itself in the log.
        void tell(const StrainReport& report)
        {
            const auto* joint = report.worstJoint();
            platform::logger::clog("[strain] '", report.name, "': ", report.worst, " of what is safe at worst", joint != nullptr ? ", " + std::to_string(joint->joint.strain) + " in a joint between " + joint->below + " and " + joint->above : std::string());
        }

        // Of a split model whose parts are these shapes.
        void strainWhole(StrainReport& report, const service::Assembly& assembly, const std::vector<geometry::occt::Shape>& shapes, const section::Loads& loads, const section::Core& core, const section::Monitor& monitor)
        {
            // As the split did: the same cubes, so the same numbers for the same loads.
            const auto placed = [&](const geometry::occt::Shape& shape, const section::Placement& where) {
                auto mesh = section::fromShape(shape, monitor);
                section::forEachItem(monitor, mesh.vertices.size(), [&](std::size_t i) { mesh.vertices[i] = where(mesh.vertices[i]); });
                return mesh;
            };
            auto mesh = placed(assembly.whole, assembly.wholeAt);
            section::repair(mesh, monitor);
            monitor.report(0.2);
            section::JointSettings joints;
            joints.material.core = core;
            const section::Strain strain(mesh, loads, joints.material, {.safety = joints.safety}, monitor);
            monitor.report(0.8);
            report.worst   = strain.worst();
            report.worstAt = strain.worstAt();
            report.isLoose = strain.field().isLoose();
            report.isSure  = strain.field().isSure();
            report.scale   = strain.scale();

            std::vector<section::Mesh> parts;
            parts.reserve(assembly.parts.size());
            for (std::size_t i = 0; i < assembly.parts.size(); ++i)
                parts.push_back(placed(shapes[i], assembly.parts[i].assembled));
            const auto between = strain.field().between(parts, monitor);
            parts.clear();
            addJoints(report, assembly, section::strainOf(assembly.bonds, between, joints.material, joints.safety));
            monitor.report(0.9);
            for (std::size_t i = 0; i < assembly.parts.size(); ++i)
                report.parts.push_back(shadesOf(section::drawStrain(strain, shapes[i], assembly.parts[i].assembled, report.scale, monitor)));
        }
    } // namespace

    Task strainTask(const service::SceneService& scene, service::ModelId id, const service::Loads& loads, const section::Core& core, std::function<void(const StrainReport&)> done)
    {
        struct State
        {
            geometry::occt::Shape shape;
            section::Loads        loads; // the model stays where it is: they come to it
            section::Placement    placement;
            StrainReport          report;
        };

        const auto        state = std::make_shared<State>();
        const auto*       model = scene.find(id);
        const std::string name  = model != nullptr ? model->name : tr("tasks.model_fallback");

        Task task;
        task.name      = tr("tasks.name.strain", {{"name", name}});
        task.operation = kStrainOperation;
        task.reads     = {id};
        task.prepare   = [&scene, id, name = name, loads = loads, state] {
            const auto* found = scene.find(id);
            if (found == nullptr)
                return Problem(tr("tasks.error.model_gone", {{"name", name}}));
            state->shape        = found->shape; // a handle copy
            state->loads        = loads;
            state->placement    = section::fromTransform(found->transform);
            state->loads.down   = section::inverse(state->placement.rotation) * section::Vec3{0.0, 0.0, -1.0};
            state->report.model = id;
            state->report.name  = name;
            return Problem();
        };
        task.work = [state, core = core](TaskContext& context) {
            platform::telemetry::annotate("triangles", static_cast<double>(state->shape.triangleCount()));
            runStrain(context, [&](const section::Monitor& monitor) {
                auto mesh = section::fromShape(state->shape, monitor);
                section::repair(mesh, monitor);
                monitor.report(0.2);
                section::JointSettings joints;
                joints.material.core = core;
                const section::Strain strain(mesh, state->loads, joints.material, {.safety = joints.safety}, monitor);
                monitor.report(0.9);
                auto& report   = state->report;
                report.worst   = strain.worst();
                report.worstAt = state->placement(strain.worstAt());
                report.isLoose = strain.field().isLoose();
                report.isSure  = strain.field().isSure();
                report.scale   = strain.scale();
                report.shades  = shadesOf(section::drawStrain(strain, state->shape, {}, report.scale, monitor));
            });
        };
        task.apply = [state, done = std::move(done)] {
            tell(state->report);
            if (done)
                done(state->report);
        };
        return task;
    }

    const StrainedJoint* StrainReport::worstJoint() const
    {
        const auto most = std::ranges::max_element(joints, {}, [](const StrainedJoint& one) { return one.joint.strain; });
        return most != joints.end() && most->joint.strain > 0.0 ? &*most : nullptr;
    }

    service::Loads loadsOn(const service::Assembly& assembly, const service::ModelLoads& loads, bool weight)
    {
        service::Loads all;
        for (const auto& part : assembly.parts)
        {
            const auto here = section::relocated(loads.of(part.model), part.assembled, part.assembled.rotation);
            all.forces.insert(all.forces.end(), here.forces.begin(), here.forces.end());
            all.held.insert(all.held.end(), here.held.begin(), here.held.end());
        }
        all.weight = weight;
        return all;
    }

    Task assemblyStrainTask(const service::SceneService& scene, const service::Assembly& assembly, const service::Loads& loads, const section::Core& core, std::function<void(const StrainReport&)> done)
    {
        struct State
        {
            std::vector<geometry::occt::Shape> shapes; // of the parts
            StrainReport                       report;
        };

        const auto state    = std::make_shared<State>();
        state->report.name  = assembly.name;
        state->report.model = assembly.parts.empty() ? 0 : assembly.parts.front().model;

        Task task;
        task.name      = tr("tasks.name.strain", {{"name", assembly.name}});
        task.operation = kStrainOperation;
        for (const auto& part : assembly.parts)
            task.reads.push_back(part.model);
        task.prepare = [&scene, models = task.reads, name = assembly.name, state] {
            for (const auto id : models)
            {
                const auto* found = scene.find(id);
                if (found == nullptr)
                    return Problem(tr("tasks.error.model_gone", {{"name", name}}));
                state->shapes.push_back(found->shape); // a handle copy
            }
            return Problem();
        };
        task.work = [state, assembly = assembly, loads = loads, core = core](TaskContext& context) {
            platform::telemetry::annotate("triangles", static_cast<double>(assembly.whole.triangleCount()));
            runStrain(context, [&](const section::Monitor& monitor) {
                strainWhole(state->report, assembly, state->shapes, loads, core, monitor);
            });
        };
        task.apply = [state, done = std::move(done)] {
            tell(state->report);
            if (done)
                done(state->report);
        };
        return task;
    }

    std::optional<StrainReport> strainOfSplit(const SectionReport& split, const service::Assembly& assembly, const section::Core& core)
    {
        if (split.shades.empty() || split.shades.size() != assembly.parts.size() || !split.assembly)
            return std::nullopt;
        section::JointSettings settings;
        settings.material.core = core;
        StrainReport report{.model = assembly.parts.front().model, .name = split.name, .worst = split.strain, .isLoose = split.isLoose, .isSure = split.isSure};
        report.scale = split.strain > 0.0 ? std::min(split.strain, 1.0) : 1.0; // see geometry::section::Strain::scale()
        report.parts = split.shades;
        std::vector<section::BondStrain> strains;
        for (const auto& connection : split.assembly->connections)
        {
            auto&       strain   = strains.emplace_back();
            const auto  stresses = section::stressesOf(connection.seams, settings.material);
            std::size_t next     = 0;
            for (const auto& seam : connection.seams)
                for (const auto& joint : seam.joints)
                    strain.joints.push_back({connection.plane({joint.position.x, joint.position.y, 0.0}), std::sqrt(joint.strength / std::numbers::pi), stresses[next++].total * settings.safety});
            strain.isBare = strain.joints.empty() && !stresses.empty();
        }
        if (strains.size() != assembly.bonds.size())
            return std::nullopt;
        addJoints(report, assembly, strains);
        return report;
    }
} // namespace application::tasks
