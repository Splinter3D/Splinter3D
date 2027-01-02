#include "section_tasks.hpp"

#include "application/service/section_accelerator.hpp"
#include "application/tasks/model_names.hpp"
#include "application/tasks/paint_tasks.hpp"
#include "application/tasks/section_monitor.hpp"
#include "geometry/occt/path.hpp"
#include "geometry/section/parallel.hpp"
#include "geometry/section/sectioning.hpp"
#include "platform/locale/locale_manager.hpp"
#include "platform/logger/logger.hpp"
#include "platform/telemetry/sample.hpp"
#include "platform/threading/dispatcher.hpp"
#include "platform/threading/loop_team.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <utility>

namespace application::tasks
{
    namespace
    {
        namespace section = geometry::section;
        using platform::locale::tr;
        using Problem = std::optional<std::string>;

        constexpr const char* kSectionOperation      = "model.section";
        constexpr const char* kLargeSectionOperation = "model.section.large";
        constexpr const char* kExportPartsOperation  = "model.export.parts";
        constexpr double      kBetweenPlates         = 20.0; // mm

        // "03" of 12, so parts sort in order.
        std::string partNumber(std::size_t index, std::size_t count)
        {
            const std::string number = std::to_string(index + 1);
            const auto        digits = std::to_string(count).size();
            return std::string(digits - std::min(digits, number.size()), '0') + number;
        }

        // The middle of a plate: they are laid in rows, together centred on the model.
        section::Vec3 plateCenter(std::size_t plate, std::size_t plates, const service::BuildVolume& volume, const section::Vec3& middle)
        {
            const auto   columns = static_cast<std::size_t>(std::ceil(std::sqrt(static_cast<double>(plates))));
            const auto   rows    = (plates + columns - 1) / columns;
            const double x       = static_cast<double>(plate % columns) - static_cast<double>(columns - 1) / 2.0;
            const auto   row     = plate / columns;
            const double y       = static_cast<double>(rows - 1) / 2.0 - static_cast<double>(row);
            return {middle.x + x * (volume.width + kBetweenPlates), middle.y + y * (volume.depth + kBetweenPlates), 0.0};
        }

        // Names of parts, or pairs of them, in one line that stays readable.
        std::string listed(const std::vector<std::string>& items)
        {
            constexpr std::size_t kMostListed = 6;
            std::string           text;
            for (std::size_t i = 0; i < std::min(items.size(), kMostListed); ++i)
                text.append(i == 0 ? "" : ", ").append(items[i]);
            if (items.size() > kMostListed)
                text.append(" (+").append(std::to_string(items.size() - kMostListed)).append(")"); // how many more
            return text;
        }

        std::vector<std::string> warningsOf(const section::SectionResult& result)
        {
            const std::size_t        count      = result.parts.size();
            bool                     open       = false;
            bool                     overloaded = false;
            bool                     loose      = false;
            bool                     unsure     = false;
            std::vector<std::string> glued;
            std::vector<std::string> small;
            std::vector<std::string> weak;
            std::vector<std::string> large;
            const auto               pairOf = [&](const section::Issue& issue) { return partNumber(issue.part, count) + "\u2013" + partNumber(issue.other, count); }; // 1–2
            for (const auto& issue : result.issues)
                switch (issue.kind)
                {
                    case section::IssueKind::OpenSurface:
                        open = true;
                        break;
                    case section::IssueKind::NoJoint:
                        glued.push_back(pairOf(issue));
                        break;
                    case section::IssueKind::SmallPart:
                        small.push_back(partNumber(issue.part, count));
                        break;
                    case section::IssueKind::WeakJoint:
                        weak.push_back(pairOf(issue));
                        break;
                    case section::IssueKind::Overloaded:
                        overloaded = true;
                        break;
                    case section::IssueKind::TooLarge:
                        large.push_back(partNumber(issue.part, count));
                        break;
                    case section::IssueKind::LooseLoad:
                        loose = true;
                        break;
                    case section::IssueKind::UnsureLoad:
                        unsure = true;
                        break;
                    default:
                        break;
                }

            std::vector<std::string> warnings;
            if (open)
                warnings.push_back(tr("section.warning.open_surface"));
            if (loose)
                warnings.push_back(tr("section.warning.loose_load"));
            if (unsure)
                warnings.push_back(tr("section.warning.unsure_load"));
            if (overloaded)
                warnings.push_back(tr("section.warning.overloaded"));
            if (!weak.empty())
                warnings.push_back(tr("section.warning.weak_joint", {{"parts", listed(weak)}}));
            if (!glued.empty())
                warnings.push_back(tr("section.warning.no_joint", {{"parts", listed(glued)}}));
            if (!small.empty())
                warnings.push_back(tr("section.warning.small_part", {{"parts", listed(small)}}));
            if (!large.empty())
                warnings.push_back(tr("section.warning.too_large", {{"parts", listed(large)}}));
            return warnings;
        }

        std::string messageOf(section::Failure why)
        {
            switch (why)
            {
                case section::Failure::VolumeTooSmall:
                    return tr("tasks.error.section_volume");
                case section::Failure::TooManyParts:
                    return tr("tasks.error.section_parts");
                case section::Failure::CutMisses:
                    return tr("tasks.error.cut_misses");
                case section::Failure::NotAMesh:
                default:
                    return tr("tasks.error.section_mesh");
            }
        }

        // "Dovetails: 12", the most used first.
        std::vector<std::string> typesOf(const section::SectionResult& result)
        {
            std::map<std::string_view, std::size_t> counts;
            for (const auto& connection : result.connections)
                for (const auto& [type, count] : connection.types)
                    counts[type] += count;
            std::vector<std::pair<std::size_t, std::string_view>> sorted;
            sorted.reserve(counts.size());
            for (const auto& [type, count] : counts)
                sorted.emplace_back(count, type);
            std::ranges::stable_sort(sorted, std::ranges::greater{}, &std::pair<std::size_t, std::string_view>::first);
            std::vector<std::string> types;
            types.reserve(sorted.size());
            for (const auto& [count, type] : sorted)
                types.push_back(tr("section.joints_of_type", {{"type", tr("section.joint_type." + std::string(type))}, {"count", std::to_string(count)}}));
            return types;
        }

        // "8 dowels of 6 x 15 mm, printed with the parts"
        std::vector<std::string> piecesOf(const section::SectionResult& result)
        {
            std::vector<std::string> pieces;
            for (const auto& [piece, count] : service::looseCounts(result.loose))
                pieces.push_back(tr(piece.kind == section::LoosePiece::Kind::Magnet ? "section.pieces.magnets" : "section.pieces.dowels",
                                    {{"count", std::to_string(count)}, {"size", service::sizeOf(piece)}}));
            return pieces;
        }

        // The dowels printed on one plate, as one model around its own middle.
        struct Dowels
        {
            geometry::occt::Shape     shape;
            geometry::occt::Transform transform;
        };

        std::vector<Dowels> dowelsOf(const section::SectionResult& result, const std::function<section::Placement(const section::LooseItem&)>& where,
                                     bool byPlate, geometry::occt::Shape::Precision precision, std::vector<service::AssemblyPlan::Dowel>& places)
        {
            std::map<std::size_t, section::Mesh> meshes;
            for (const auto& item : result.loose)
                if (item.piece.kind == section::LoosePiece::Kind::Dowel)
                {
                    section::Mesh&      all   = meshes[byPlate ? item.plate : 0];
                    const auto          first = static_cast<std::uint32_t>(all.vertices.size());
                    const auto          place = where(item);
                    const section::Mesh one   = section::meshOf(item.piece);
                    for (const auto& p : one.vertices)
                        all.vertices.push_back(place(p));
                    std::ranges::transform(one.triangles, std::back_inserter(all.triangles), [&](const section::Triangle& t) {
                        return section::relabeled(t, [&](std::uint32_t v) { return v + first; });
                    });
                }
            std::vector<Dowels> dowels;
            places.resize(result.loose.size());
            for (auto& [plate, mesh] : meshes)
            {
                const section::Vec3 middle = section::bounds(mesh).center();
                for (std::size_t i = 0; i < result.loose.size(); ++i)
                    if (const auto& item = result.loose[i]; item.piece.kind == section::LoosePiece::Kind::Dowel && (byPlate ? item.plate : 0) == plate)
                        places[i] = {dowels.size(), section::Placement{{}, -middle}.after(where(item))};
                std::ranges::transform(mesh.vertices, mesh.vertices.begin(), [&](const section::Vec3& p) { return p - middle; });
                dowels.push_back({section::toShape(mesh, precision), section::toTransform({{}, middle})});
            }
            return dowels;
        }

        using PaintOfPart = std::shared_ptr<const service::Paint>;

        // The colours a part has from the model it was cut from, but on what the cut made.
        PaintOfPart paintOf(const section::SectionPart& part, const PaintTransfer& paint, const section::Monitor& monitor)
        {
            const auto& mesh = part.mesh;
            return paint.onto(
                mesh.triangles.size(),
                [&](std::size_t i) {
                    const auto& triangle = mesh.triangles[i];
                    if (triangle.cut != section::kModelSurface)
                        return geometry::paint::Spot{};
                    const auto [a, b, c] = mesh.corners(triangle);
                    return geometry::paint::Spot{part.assembled((a + b + c) * (1.0 / 3.0)), part.assembled.rotation * cross(b - a, c - a)};
                },
                monitor.parallelFor);
        }

        // What work() leaves to apply().
        struct Section
        {
            geometry::occt::Shape                     source;
            section::Placement                        placement;           // of the model in the scene
            section::Vec3                             middle;              // of the model there
            bool                                      accelerated = false; // with a GPU if there is one
            std::shared_ptr<section::Watcher>         watcher;
            section::SectionResult                    result; // the parts' meshes are given up once in shapes
            std::vector<geometry::occt::Shape>        shapes;
            std::vector<geometry::occt::Transform>    transforms;
            std::vector<Dowels>                       dowels;
            std::vector<service::AssemblyPlan::Dowel> dowelPlaces; // in those
            std::vector<section::Box3>                boxes;       // of the parts' meshes
            bool                                      isScaled = false;
            std::vector<StrainShades>                 shades;
            PaintTransfer                             paint; // of the model
            std::vector<PaintOfPart>                  paints;
            std::vector<std::size_t>                  forcesOn; // the part each force is on,
            std::vector<std::size_t>                  holdsOn;  // and each hold
        };

        // `loads` are in the scene.
        section::SectionSettings settingsOf(const SectionOptions& options, const section::Loads& loads)
        {
            section::SectionSettings settings;
            settings.volume               = options.volume;
            settings.margin               = options.margin;
            settings.joint                = options.joint.empty() ? nullptr : section::findJointType(options.joint);
            settings.joints.clearance     = options.clearance;
            settings.joints.material.core = options.core;
            settings.orient               = options.orient;
            if (options.countsLoads)
                settings.loads = loads;
            settings.loads.down = {0.0, 0.0, -1.0};
            settings.plane      = options.plane;
            return settings;
        }

        void split(Section& state, const SectionOptions& options, const section::Monitor& monitor)
        {
            auto mesh = section::fromShape(state.source, monitor);
            section::forEachItem(monitor, mesh.vertices.size(), [&](std::size_t i) { mesh.vertices[i] = state.placement(mesh.vertices[i]); });
            state.middle = section::bounds(mesh, monitor).center();

            const auto loads = section::relocated(options.loads, state.placement, state.placement.rotation);
            state.result     = section::sectionMesh(std::move(mesh), settingsOf(options, loads), monitor);

            auto&      parts     = state.result.parts;
            const auto precision = state.source.precision().value_or(geometry::occt::Shape::Precision::Single);
            state.shapes.resize(parts.size());
            state.transforms.resize(parts.size());
            state.boxes.resize(parts.size());
            if (state.result.strain && parts.size() > 1)
                state.shades.resize(parts.size());
            state.paints.resize(parts.size());
            if (!state.paint.isBlank() && parts.size() > 1)
                state.paint.prepare(monitor.parallelFor);
            if (parts.size() > 1)
            {
                std::vector<section::Vec3> points(loads.forces.size());
                std::ranges::transform(loads.forces, points.begin(), &section::Force::at);
                state.forcesOn = section::partsAt(parts, points, monitor);
                state.holdsOn  = section::partsAt(parts, loads.held, monitor);
            }
            section::Monitor quiet = monitor;
            quiet.progress         = {};
            monitor.forEach(parts.size(), [&](std::size_t i) {
                section::Placement where = parts[i].assembled;
                if (options.layout == SectionLayout::Plates)
                {
                    where      = parts[i].printed;
                    where.move = where.move + plateCenter(parts[i].plate, state.result.plates, options.volume, state.middle);
                }
                if (parts.size() == 1) // the model itself, moved: a part is centred on its origin, the model may not be
                    where = where.after({{}, -parts[i].assembled.move}).after(state.placement);
                else
                {
                    state.shapes[i] = section::toShape(parts[i].mesh, precision, quiet);
                    if (!state.paint.isBlank())
                        state.paints[i] = paintOf(parts[i], state.paint, quiet);
                }
                if (!state.shades.empty())
                {
                    auto drawing    = section::drawStrain(*state.result.strain, state.shapes[i], parts[i].assembled, state.result.strain->scale(), quiet);
                    state.shades[i] = std::make_shared<const StrainDrawing>(StrainDrawing{std::move(drawing.shape), std::move(drawing.shades)});
                }
                state.transforms[i] = section::toTransform(where);
                state.boxes[i]      = section::bounds(parts[i].mesh, quiet);
                parts[i].mesh       = {};
            });
            const bool onPlates = options.layout == SectionLayout::Plates;
            state.dowels        = dowelsOf(
                state.result,
                [&](const section::LooseItem& item) {
                    section::Placement where = onPlates ? item.printed : item.assembled;
                    if (onPlates)
                        where.move = where.move + plateCenter(item.plate, state.result.plates, options.volume, state.middle);
                    return where;
                },
                onPlates, precision, state.dowelPlaces);
        }

        // All an assembly guide needs, whatever becomes of the models. Shapes are handles: their triangles are not copied.
        std::shared_ptr<const service::AssemblyPlan> planOf(const std::string& name, const Section& state, const SectionOptions& options)
        {
            const auto& result = state.result;
            const auto  plan   = std::make_shared<service::AssemblyPlan>();
            plan->name         = name;
            plan->volume       = options.volume;
            plan->onPlates     = options.layout == SectionLayout::Plates;
            plan->plates       = result.plates;
            plan->connections  = result.connections;
            plan->loose        = result.loose;
            plan->dowels       = state.dowelPlaces;
            plan->model        = state.source;
            plan->source       = state.placement;
            plan->isScaled     = state.isScaled;
            for (std::size_t i = 0; i < result.parts.size(); ++i)
            {
                const auto& part = result.parts[i];
                plan->parts.push_back({partNumber(i, result.parts.size()), state.shapes[i], part.assembled, part.printed, part.plate, part.size, state.boxes[i]});
            }
            return plan;
        }

        // The file name for a model's name: what Windows, the strictest, accepts.
        std::string fileNameOf(const std::string& name)
        {
            std::string file = stemOf(name);
            for (char& c : file)
                if (static_cast<unsigned char>(c) < 0x20 || std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos)
                    c = '_';
            while (!file.empty() && (file.back() == '.' || file.back() == ' '))
                file.pop_back();
            constexpr std::array<std::string_view, 4> kDevices{"con", "prn", "aux", "nul"};
            const std::string                         lower  = lowercase(file.substr(0, file.find('.')));
            const bool                                device = std::ranges::find(kDevices, lower) != kDevices.end() ||
                                                               (lower.size() == 4 && (lower.starts_with("com") || lower.starts_with("lpt")) && lower[3] >= '0' && lower[3] <= '9');
            return file.empty() || device ? "_" + file : file;
        }

        // What prepare(), work() and apply() of sectionTask() do. First, on the UI thread: what to split.
        Problem take(Section& state, const service::SceneService& scene, service::ModelId id, const std::string& name)
        {
            const auto* model = scene.find(id);
            if (model == nullptr)
                return Problem(tr("tasks.error.model_gone", {{"name", name}}));
            state.source    = model->shape; // a handle copy: the triangulation is shared, not copied
            state.placement = section::fromTransform(model->transform);
            state.isScaled  = model->stretch != service::Linear{};
            state.paint.add(*model);
            // Small models are done before a GPU is even ready.
            state.accelerated = static_cast<std::size_t>(state.source.triangleCount()) >= kLargeSectionTriangles && service::SectionAccelerator::isWanted();
            return {};
        }

        // Then the split itself.
        void work(Section& state, const SectionOptions& options, TaskContext& context)
        {
            platform::telemetry::annotate("triangles", static_cast<double>(state.source.triangleCount()));
            try
            {
                auto& dispatcher  = platform::threading::Dispatcher::getInstance();
                auto& accelerator = service::SectionAccelerator::getInstance();
                if (state.accelerated) // needed once the cuts are made: it has the time
                    dispatcher.post([&accelerator] { accelerator.prepare(); });
                // Parts differ a lot in size: their threads help each other.
                platform::threading::LoopTeam::run(dispatcher, [&](platform::threading::LoopTeam& team) {
                    section::Monitor monitor = monitorOf(context, team);
                    monitor.watcher          = state.watcher.get();
                    if (state.accelerated)
                        monitor.accelerator = &accelerator;
                    split(state, options, monitor);
                });
            }
            catch (const section::SectionError& error)
            {
                platform::logger::clog("[section] ", error.what());
                throw std::runtime_error(messageOf(error.why));
            }
        }

        // What it gave, but for its models.
        SectionReport reportOf(Section& state, const SectionOptions& options)
        {
            const auto&   result = state.result;
            SectionReport report;
            report.byHand = options.plane.has_value();
            report.cuts   = result.cuts;
            report.plates = result.plates;
            for (const auto& connection : result.connections)
                report.joints += connection.joints;
            for (const auto& part : result.parts)
                report.supportVolume += part.cost.supportVolume;
            report.warnings = warningsOf(result);
            report.pieces   = piecesOf(result);
            if (options.joint == "auto")
                report.jointTypes = typesOf(result);
            if (result.strain)
            {
                report.strain = result.strain->worst();
                report.safety = section::Connection::kInfinity;
                for (const auto& connection : result.connections)
                    report.safety = std::min(report.safety, connection.safety);
                report.shades  = state.shades;
                report.isLoose = result.strain->field().isLoose();
                report.isSure  = result.strain->field().isSure();
            }
            report.forcesOn = state.forcesOn;
            report.holdsOn  = state.holdsOn;
            return report;
        }

        // The parts and the dowels join the scene.
        void addModels(Section& state, service::SceneService& scene, SceneEditor& editor, SectionReport& report)
        {
            const std::string stem = stemOf(report.name);
            for (std::size_t i = 0; i < state.shapes.size(); ++i)
            {
                const std::string      part  = tr("section.part_name", {{"name", stem}, {"number", partNumber(i, state.shapes.size())}});
                const service::ModelId added = scene.reserveId();
                editor.addModel(added, part, std::move(state.shapes[i]), {});
                if (state.paints[i])
                    editor.setForm(added, {scene.find(added)->shape, state.transforms[i], {}, state.paints[i]});
                else
                    editor.setTransform(added, state.transforms[i]);
                report.models.push_back(added);
            }
            for (std::size_t i = 0; i < state.dowels.size(); ++i)
            {
                const std::string      number = state.dowels.size() > 1 ? " " + partNumber(i, state.dowels.size()) : std::string();
                const service::ModelId added  = scene.reserveId();
                editor.addModel(added, tr("section.dowels_name", {{"name", stem}}) + number, std::move(state.dowels[i].shape), {});
                editor.setTransform(added, state.dowels[i].transform);
                report.dowels.push_back(added);
            }
        }

        struct Export
        {
            std::vector<service::SceneService::Model> models;
            std::vector<std::filesystem::path>        files;
            std::vector<std::filesystem::path>        temporaries; // written, and not renamed to files yet
        };

        // Writes the files of exportPartsTask() beside their destination.
        void write(Export& state, const std::filesystem::path& folder, TaskContext& context)
        {
            const double triangles = std::accumulate(state.models.begin(), state.models.end(), 0.0, [](double sum, const auto& model) { return sum + static_cast<double>(model.shape.triangleCount()); });
            platform::telemetry::annotate("triangles", triangles);

            std::error_code ec;
            std::filesystem::create_directories(folder, ec); // if it fails, so does writing below
            for (std::size_t i = 0; i < state.models.size(); ++i)
            {
                if (context.cancelled())
                    throw std::runtime_error(tr("tasks.error.export_cancelled"));
                auto written = service::writeSTLTemporary({state.models[i]}, state.files[i]);
                if (!written)
                    throw std::runtime_error(tr("tasks.error.export_failed", {{"path", geometry::occt::toUtf8(state.files[i])}}));
                state.temporaries.push_back(std::move(*written));
                context.setProgress(static_cast<double>(i + 1) / static_cast<double>(state.models.size()));
            }
        }
    } // namespace

    std::vector<service::ModelId> SectionReport::all() const
    {
        std::vector<service::ModelId> ids = models;
        ids.insert(ids.end(), dowels.begin(), dowels.end());
        return ids;
    }

    std::string sectionOperation(std::size_t triangles)
    {
        return triangles >= kLargeSectionTriangles ? kLargeSectionOperation : kSectionOperation;
    }

    bool isBeingSplit(const TaskManager& tasks, service::ModelId id)
    {
        return tasks.hasPending(kSectionOperation, id) || tasks.hasPending(kLargeSectionOperation, id);
    }

    std::vector<std::string> jointTypeIds()
    {
        std::vector<std::string> ids;
        std::ranges::transform(section::jointTypes(), std::back_inserter(ids), [](const section::JointType* type) { return std::string(type->id()); });
        return ids;
    }

    Task sectionTask(service::SceneService&                    scene,
                     SceneEditor&                              editor,
                     service::ModelId                          id,
                     const SectionOptions&                     options,
                     std::function<void(const SectionReport&)> done,
                     std::shared_ptr<service::SplitProgress>   progress)
    {
        if (!options.joint.empty() && section::findJointType(options.joint) == nullptr)
            throw std::invalid_argument("unknown joint type \"" + options.joint + "\"");

        const std::string name  = nameOf(scene, id);
        const auto*       model = scene.find(id);
        const auto        state = std::make_shared<Section>();
        state->watcher          = std::move(progress);

        Task task;
        task.name      = tr(options.plane ? "tasks.name.cut" : "tasks.name.section", {{"name", name}});
        task.operation = sectionOperation(model != nullptr ? static_cast<std::size_t>(model->shape.triangleCount()) : 0);
        task.writes    = {id};
        task.prepare   = [&scene, id, modelName = name, state] { return take(*state, scene, id, modelName); };
        task.work      = [state, options = options](TaskContext& context) { work(*state, options, context); };
        task.apply     = [&scene, &editor, id, modelName = name, state, options = options, done = std::move(done)] {
            SectionReport report = reportOf(*state, options);
            report.name          = modelName;
            report.source        = id;
            if (state->result.parts.size() == 1)
            {
                if (options.layout == SectionLayout::Plates)
                    editor.setTransform(id, state->transforms.front());
                report.models = {id};
            }
            else
            {
                report.assembly = planOf(stemOf(modelName), *state, options);
                addModels(*state, scene, editor, report);
                editor.removeModel(id);
            }
            platform::logger::clog("[section] '", modelName, "': ", state->result.parts.size(), " part(s), ", report.cuts, " cut(s), ", report.joints,
                                   " joint(s), ", report.plates, " plate(s), ", report.warnings.size(), " warning(s)");
            if (done)
                done(report);
        };
        return task;
    }

    std::vector<std::filesystem::path> partFiles(const service::SceneService&         scene,
                                                 const std::vector<service::ModelId>& ids,
                                                 const std::filesystem::path&         folder)
    {
        std::vector<std::string>           taken; // lowercase: Windows and macOS don't tell cases apart
        std::vector<std::filesystem::path> files;
        for (const auto id : ids)
        {
            const std::string base = fileNameOf(nameOf(scene, id));
            std::string       name = base;
            for (int suffix = 2; std::ranges::find(taken, lowercase(name)) != taken.end(); ++suffix)
                name = base + " (" + std::to_string(suffix) + ")";
            taken.push_back(lowercase(name));
            name += ".stl";
            files.push_back(folder / std::filesystem::path(std::u8string(name.begin(), name.end())));
        }
        return files;
    }

    Task exportPartsTask(const service::SceneService& scene, const std::vector<service::ModelId>& ids, const std::filesystem::path& folder)
    {
        const auto state = std::make_shared<Export>();

        Task task;
        task.name      = tr("tasks.name.export_parts", {{"count", std::to_string(ids.size())}});
        task.operation = kExportPartsOperation;
        task.reads     = ids;
        task.prepare   = [&scene, ids = ids, folder = folder, state] {
            for (const auto id : ids)
                if (const auto* model = scene.find(id))
                {
                    state->models.push_back(*model);
                    state->models.back().brep.reset(); // not needed, and must not outlive the model
                }
            if (state->models.empty() || state->models.size() != ids.size())
                return Problem(tr("tasks.error.no_model"));
            state->files = partFiles(scene, ids, folder);
            return Problem();
        };
        // As exportTask(): files are written beside their destination, and only replace it in apply().
        task.work = [state, folder = folder](TaskContext& context) {
            write(*state, folder, context);
        };
        task.apply = [state] {
            for (std::size_t i = 0; i < state->files.size(); ++i)
                if (!service::commitSTLTemporary(std::exchange(state->temporaries[i], {}), state->files[i]))
                    throw std::runtime_error(tr("tasks.error.export_failed", {{"path", geometry::occt::toUtf8(state->files[i])}}));
        };
        task.discard = [state] {
            for (const auto& temporary : state->temporaries)
                if (std::error_code ec; !temporary.empty())
                    std::filesystem::remove(temporary, ec);
        };
        return task;
    }
} // namespace application::tasks
