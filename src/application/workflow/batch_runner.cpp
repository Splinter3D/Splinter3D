#include "batch_runner.hpp"

#include "application/service/length_unit.hpp"
#include "application/service/paint.hpp"
#include "application/tasks/guide_tasks.hpp"
#include "application/tasks/model_tasks.hpp"
#include "application/tasks/paint_tasks.hpp"
#include "application/tasks/print_tasks.hpp"
#include "application/tasks/scale_tasks.hpp"
#include "application/tasks/strain_tasks.hpp"
#include "application/tasks/union_tasks.hpp"
#include "geometry/occt/path.hpp"
#include "platform/threading/dispatcher.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <fstream>
#include <iomanip>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace application::workflow
{
    namespace
    {
        using nlohmann::json;

        // JSON text is UTF-8, but std::filesystem::path(std::string) assumes the
        // native narrow encoding (the ANSI code page on Windows).
        std::filesystem::path pathFromUtf8(const std::string& utf8)
        {
            return {std::u8string(utf8.begin(), utf8.end())};
        }

        // A step failed for a reason worth reporting as-is (bad arguments, I/O...).
        struct StepError : std::runtime_error
        {
            using std::runtime_error::runtime_error;
        };

        std::filesystem::path resolve(const json& value, const std::filesystem::path& baseDir)
        {
            if (!value.is_string() || value.get<std::string>().empty())
                throw StepError("expected a non-empty path string");
            const std::filesystem::path path = pathFromUtf8(value.get<std::string>());
            return path.is_absolute() ? path : baseDir / path;
        }

        std::array<double, 3> vector3(const json& args, const char* key)
        {
            if (!args.contains(key))
                return {0.0, 0.0, 0.0};
            const json& value = args.at(key);
            if (!value.is_array() || value.size() != 3 ||
                !std::ranges::all_of(value, [](const json& v) { return v.is_number(); }))
                throw StepError(std::string("\"") + key + "\" must be an array of 3 numbers");
            return {value[0].get<double>(), value[1].get<double>(), value[2].get<double>()};
        }

        // Ids of the models a "transform" or "convert" step targets.
        std::vector<service::ModelId> targets(const service::SceneService& scene, int index)
        {
            const bool all = index == service::SceneService::kAllModels;
            if (scene.empty() || (!all && (index < 0 || static_cast<std::size_t>(index) >= scene.size())))
                throw StepError("no such target (" + std::to_string(scene.size()) + " model(s) loaded)");
            return all ? scene.ids() : std::vector<service::ModelId>{scene.models()[static_cast<std::size_t>(index)].id};
        }

        std::string targetName(int index)
        {
            return index == service::SceneService::kAllModels ? std::string("all") : std::to_string(index);
        }

        // How many rays a "pick" step casts: "rays", default 100.
        std::size_t rayCount(const json& args)
        {
            if (!args.contains("rays"))
                return 100;
            const json& value = args.at("rays");
            if (!value.is_number_integer() || value.get<long long>() < 1 || value.get<long long>() > 1'000'000)
                throw StepError("\"rays\" must be an integer from 1 to 1000000");
            return static_cast<std::size_t>(value.get<long long>());
        }

        // Casts `rays` lines straight down (-Z) through a grid over the
        // index's box, as clicks on the model seen from above; the hits.
        std::size_t castRays(const service::MeshPickIndex& index, std::size_t rays)
        {
            const auto  box  = index.bounds();
            const auto  side = static_cast<std::size_t>(std::ceil(std::sqrt(static_cast<double>(rays))));
            std::size_t hits = 0;
            for (std::size_t ray = 0; ray < rays; ++ray)
            {
                // Cell centres, so no ray grazes the box's edge.
                const std::size_t           column = ray % side;
                const std::size_t           row    = ray / side;
                const double                u      = (static_cast<double>(column) + 0.5) / static_cast<double>(side);
                const double                v      = (static_cast<double>(row) + 0.5) / static_cast<double>(side);
                const std::array<double, 3> origin{box[0] + u * (box[3] - box[0]), box[1] + v * (box[4] - box[1]), box[5] + 1.0};
                if (index.intersect(origin, {0.0, 0.0, -1.0}))
                    ++hits;
            }
            return hits;
        }

        // An optional string of a step, one of a few.
        std::string choice(const json& args, const char* key, const std::vector<std::string>& choices)
        {
            if (!args.contains(key))
                return choices.front();
            const json& value = args.at(key);
            if (value.is_string() && std::ranges::find(choices, value.get<std::string>()) != choices.end())
                return value.get<std::string>();
            std::string message = std::string("\"") + key + "\" must be ";
            for (std::size_t i = 0; i < choices.size(); ++i)
            {
                if (i > 0)
                    message.append(i + 1 == choices.size() ? " or " : ", ");
                message.append("\"")
                    .append(choices[i])
                    .append("\"");
            }
            throw StepError(message);
        }

        // With one digit after the dot.
        std::string rounded(double value)
        {
            std::ostringstream text;
            text << std::fixed << std::setprecision(1) << value;
            return text.str();
        }

        bool isOn(const json& args, const char* key, bool fallback)
        {
            if (!args.contains(key))
                return fallback;
            if (!args.at(key).is_boolean())
                throw StepError(std::string("\"") + key + "\" must be true or false");
            return args.at(key).get<bool>();
        }

        service::Vec3 point(const json& value, const char* what)
        {
            if (!value.is_array() || value.size() != 3 || !std::ranges::all_of(value, [](const json& v) { return v.is_number(); }))
                throw StepError(std::string(what) + " must be an array of 3 numbers");
            return {value[0].get<double>(), value[1].get<double>(), value[2].get<double>()};
        }

        // What a "section", "cut" or "strain" step says models bear, in the scene.
        service::Loads loadsOf(const json& args)
        {
            const auto list = [&](const char* key) {
                if (args.contains(key) && !args.at(key).is_array())
                    throw StepError(std::string("\"") + key + "\" must be a list");
                return args.contains(key) ? args.at(key) : json::array();
            };
            service::Loads loads;
            for (const auto& force : list("forces"))
            {
                if (!force.is_object() || !force.contains("at") || !force.contains("newtons"))
                    throw StepError(R"(each of "forces" must be an object with "at" and "newtons")");
                loads.forces.push_back({point(force.at("at"), "\"at\""), point(force.at("newtons"), "\"newtons\"")});
            }
            for (const auto& held : list("held"))
                loads.held.push_back(point(held, "each of \"held\""));
            loads.weight = isOn(args, "weight", false);
            return loads;
        }

        // "12.3 % of what is safe"
        std::string strainText(double strain)
        {
            return rounded(strain * 100.0) + " % of what is safe";
        }

        double millimeters(const json& args, const char* key, double fallback)
        {
            if (!args.contains(key))
                return fallback;
            const json& value = args.at(key);
            if (!value.is_number() || value.get<double>() < 0.0)
                throw StepError(std::string("\"") + key + "\" must be a number of millimeters");
            return value.get<double>();
        }

        // The printer a step names, or its size, and the gap around joints it takes.
        void readPrinter(const json& args, const service::PrinterCatalog& printers, tasks::SectionOptions& options)
        {
            if (args.contains("printer") == args.contains("volume"))
                throw StepError(R"(either "printer" or "volume" is needed)");
            if (args.contains("printer"))
            {
                const json&       value   = args.at("printer");
                const std::string id      = value.is_string() ? value.get<std::string>() : value.dump();
                const auto*       printer = printers.find(id);
                if (printer == nullptr)
                    throw StepError("unknown printer \"" + id + R"(" (see assets/printers/catalog.json, or give a "volume"))");
                options.volume    = printer->volume;
                options.clearance = service::defaultClearance(printer->technology);
            }
            else
            {
                const auto size = vector3(args, "volume");
                if (!std::ranges::all_of(size, [](double side) { return side > 0.0; }))
                    throw StepError("\"volume\" must be positive");
                options.volume = {size[0], size[1], size[2], service::BedShape::Rectangular};
                if (choice(args, "bed", {"rectangular", "round"}) == "round")
                {
                    if (size[0] != size[1])
                        throw StepError("a round bed is as wide as it is deep: \"volume\" is [diameter, diameter, height]");
                    options.volume.shape = service::BedShape::Round;
                }
            }
        }

        int whole(const json& args, const char* key, int smallest, int largest, int fallback)
        {
            if (!args.contains(key))
                return fallback;
            const json& value = args.at(key);
            if (!value.is_number_integer() || value.get<double>() < smallest || value.get<double>() > largest)
                throw StepError(std::string("\"") + key + "\" must be a whole number from " + std::to_string(smallest) + " to " + std::to_string(largest));
            return value.get<int>();
        }

        service::InfillPattern infillPattern(const json& args)
        {
            const std::vector<std::string> patterns(service::kInfillPatternIds.begin(), service::kInfillPatternIds.end());
            return static_cast<service::InfillPattern>(std::ranges::find(patterns, choice(args, "infill_pattern", patterns)) - patterns.begin());
        }

        // What an "export_print" step asks for.
        service::PrintSettings printSettings(const json& args, const service::PrinterCatalog& printers)
        {
            tasks::SectionOptions printer;
            if (args.contains("printer") || args.contains("volume"))
                readPrinter(args, printers, printer);

            service::PrintSettings         settings;
            const std::vector<std::string> slicers(service::kSlicerIds.begin(), service::kSlicerIds.end());
            settings.slicer   = static_cast<service::Slicer>(std::ranges::find(slicers, choice(args, "slicer", slicers)) - slicers.begin());
            settings.volume   = printer.volume;
            settings.layer    = millimeters(args, "layer", settings.layer);
            settings.walls    = whole(args, "walls", 1, 50, settings.walls);
            settings.infill   = whole(args, "infill", 0, 100, settings.infill);
            settings.pattern  = infillPattern(args);
            settings.supports = isOn(args, "supports", settings.supports);
            settings.brim     = isOn(args, "brim", settings.brim);
            if (args.contains("material"))
            {
                service::PrintSettings::Machine machine;
                std::vector<std::string>        names;
                std::ranges::transform(service::kPrintMaterials, std::back_inserter(names), [](const service::PrintMaterial& material) { return std::string(material.id); });
                machine.material        = service::kPrintMaterials.at(static_cast<std::size_t>(std::ranges::find(names, choice(args, "material", names)) - names.begin()));
                machine.nozzle          = millimeters(args, "nozzle", machine.nozzle);
                machine.material.nozzle = whole(args, "temperature", 150, 500, machine.material.nozzle);
                machine.material.bed    = whole(args, "bed_temperature", 0, 200, machine.material.bed);
                settings.machine        = machine;
            }
            if (settings.layer <= 0.0 || (settings.machine && settings.machine->nozzle <= 0.0))
                throw StepError(R"("layer" and "nozzle" must be positive)");
            return settings;
        }

        // What a "section", "cut" or "strain" step says is inside of models: they are solid if it says nothing.
        geometry::section::Core coreOf(const json& args)
        {
            if (!args.contains("walls") && !args.contains("infill") && !args.contains("infill_pattern"))
                return {};
            service::PrintSettings settings;
            settings.walls   = whole(args, "walls", 1, 50, settings.walls);
            settings.infill  = whole(args, "infill", 0, 100, settings.infill);
            settings.pattern = infillPattern(args);
            return service::coreOf(settings);
        }

        // The joints a "section" or "cut" step asks for.
        void readJoints(const json& args, tasks::SectionOptions& options)
        {
            auto joints = tasks::jointTypeIds();
            joints.emplace_back("none");
            const std::string joint = choice(args, "joint", joints);
            options.joint           = joint == "none" ? std::string() : joint;
            options.clearance       = millimeters(args, "clearance", options.clearance);
        }

        // What a "section" step asks for.
        tasks::SectionOptions sectionOptions(const json& args, const service::PrinterCatalog& printers)
        {
            tasks::SectionOptions options;
            readPrinter(args, printers, options);
            readJoints(args, options);
            options.margin = millimeters(args, "margin", options.margin);
            options.layout = choice(args, "layout", {"plates", "assembled"}) == "plates" ? tasks::SectionLayout::Plates : tasks::SectionLayout::Assembled;
            options.orient = isOn(args, "orient", options.orient);
            return options;
        }

        // What a "cut" step asks for.
        tasks::SectionOptions cutOptions(const json& args, const service::PrinterCatalog& printers)
        {
            constexpr double      kAnySize = 1e6; // mm: nothing is too large for no printer in particular
            tasks::SectionOptions options;
            options.volume = {kAnySize, kAnySize, kAnySize, service::BedShape::Rectangular};
            if (args.contains("printer") || args.contains("volume"))
                readPrinter(args, printers, options);
            readJoints(args, options);
            options.layout = tasks::SectionLayout::Assembled;

            if (!args.contains("plane") || !args.at("plane").is_object() || !args.at("plane").contains("at") || !args.at("plane").contains("normal"))
                throw StepError(R"("plane" must be an object with "at" and "normal")");
            const auto   at     = point(args.at("plane").at("at"), "\"at\"");
            const auto   normal = point(args.at("plane").at("normal"), "\"normal\"");
            const double length = std::hypot(normal.x, normal.y, normal.z);
            if (!(length > 0.0))
                throw StepError(R"("normal" can't be [0, 0, 0])");
            options.plane = service::Plane{{normal.x / length, normal.y / length, normal.z / length}, (at.x * normal.x + at.y * normal.y + at.z * normal.z) / length};
            return options;
        }

        // The models a "union" step makes one of.
        std::vector<service::ModelId> unionTargets(const service::SceneService& scene, const json& args)
        {
            if (!args.contains("target") || args.at("target") == "all")
                return scene.ids();
            const json& list = args.at("target");
            if (!list.is_array())
                throw StepError(R"("target" must be a list of model indices or "all")");
            std::vector<service::ModelId> ids;
            for (const json& index : list)
            {
                if (!index.is_number_integer() || index.get<long long>() < 0 || std::cmp_greater_equal(index.get<long long>(), scene.size()))
                    throw StepError("no such target (" + std::to_string(scene.size()) + " model(s) loaded)");
                const auto id = scene.models()[index.get<std::size_t>()].id;
                if (std::ranges::find(ids, id) != ids.end())
                    throw StepError("the same target twice");
                ids.push_back(id);
            }
            return ids;
        }

        // How many times as large a "scale" step makes models that are `size` now.
        service::Vec3 scaleFactors(const json& args, const service::Vec3& size)
        {
            const std::array<const char*, 3> sides{"width", "depth", "height"};
            const auto                       given = std::ranges::count_if(sides, [&](const char* side) { return args.contains(side); });
            if (args.contains("percent") == (given > 0))
                throw StepError(R"(either "percent" or some of "width", "depth" and "height" are needed)");
            if (args.contains("percent"))
            {
                const json& value = args.at("percent");
                if (!value.is_number() || !(value.get<double>() > 0.0))
                    throw StepError(R"("percent" must be a positive number)");
                const double factor = value.get<double>() / 100.0;
                return {factor, factor, factor};
            }
            std::array<double, 3> factors{1.0, 1.0, 1.0};
            for (std::size_t axis = 0; axis < sides.size(); ++axis)
            {
                if (!args.contains(sides.at(axis)))
                    continue;
                const json& value  = args.at(sides.at(axis));
                const auto  wanted = value.is_string() ? service::parseLength(value.get<std::string>()) : std::optional(value.is_number() ? value.get<double>() : 0.0);
                if (!wanted || !(*wanted > 0.0))
                    throw StepError(std::string("\"") + sides.at(axis) + R"(" must be a length, such as 120 (in millimeters), "12 cm" or "4.5 in")");
                if (!(size[axis] > 0.0))
                    throw StepError(std::string("what is flat can't be given a ") + sides.at(axis));
                factors.at(axis) = *wanted / size[axis];
                if (given == 1) // in proportion
                    factors.fill(factors.at(axis));
            }
            return {factors[0], factors[1], factors[2]};
        }

        // The colour a "paint" step gives; none takes the paint off.
        std::optional<service::Rgb> colourOf(const json& args)
        {
            const json& value = args.contains("colour") ? args.at("colour") : json();
            if (value == "none")
                return std::nullopt;
            const auto colour = value.is_string() ? service::rgbOf(value.get<std::string>()) : std::nullopt;
            if (!colour)
                throw StepError(R"("colour" must be a text such as "#1E88E5", or "none")");
            return colour;
        }

        // What a "paint" step covers of a model that it does not paint whole: a stroke, or the triangle to fill around.
        struct PaintSpot
        {
            std::shared_ptr<const service::MeshPickIndex> index;
            service::Vec3                                 at; // on the model, in its coordinates
            std::uint32_t                                 triangle = 0;
        };

        PaintSpot paintSpot(const json& args, const service::SceneService::Model& model)
        {
            constexpr double kReach = 1.0; // mm
            if (!args.contains("at"))
                throw StepError(R"("at" is needed: a point of the model)");
            const auto at    = point(args.at("at"), "\"at\"");
            const auto place = service::placementOf(model.transform);
            PaintSpot  spot{platform::threading::Dispatcher::getInstance().run(service::kPickIndexOperation, [&] { return service::buildPickIndex(model.shape); }), inverse(place.rotation) * (at - place.move)};
            const auto found = spot.index ? spot.index->closest({spot.at.x, spot.at.y, spot.at.z}, {}, kReach) : std::nullopt;
            if (!found)
                throw StepError("model '" + model.name + "' is not within 1 mm of \"at\"");
            spot.triangle = *found;
            return spot;
        }

        int target(const json& args)
        {
            if (!args.contains("target"))
                return service::SceneService::kAllModels;
            const json& value = args.at("target");
            if (value == "all")
                return service::SceneService::kAllModels;
            if (value.is_number_integer() && value.get<long long>() >= 0)
                return static_cast<int>(value.get<long long>());
            throw StepError(R"("target" must be a model index or "all")");
        }
    } // namespace

    BatchRunner::BatchRunner(service::SceneService& scene, std::ostream& log, service::PrinterCatalog printers)
        : _scene(scene)
        , _log(log)
        , _printers(std::move(printers))
        , _editor(scene)
    { }

    void BatchRunner::_run(tasks::Task task)
    {
        const tasks::TaskId id       = _tasks.submit(std::move(task));
        const auto          snapshot = _tasks.snapshot(id);
        if (!snapshot || snapshot->state != tasks::TaskState::Failed)
            return;
        _tasks.dismiss(id);
        throw StepError(snapshot->error);
    }

    BatchRunner::Result BatchRunner::runFile(const std::filesystem::path& scriptPath)
    {
        const std::ifstream file(scriptPath);
        if (!file)
            return {false, 0, "cannot read script " + geometry::occt::toUtf8(scriptPath), {}};

        std::ostringstream content;
        content << file.rdbuf();
        return run(content.str(), scriptPath.parent_path());
    }

    BatchRunner::Result BatchRunner::run(std::string_view scriptJson, const std::filesystem::path& baseDir)
    {
        Result result;

        json script;
        try
        {
            script = json::parse(scriptJson);
        }
        catch (const json::parse_error& error)
        {
            result.error = std::string("invalid JSON: ") + error.what();
            return result;
        }
        if (!script.is_object() || !script.contains("steps") || !script.at("steps").is_array())
        {
            result.error = "script must be an object with a \"steps\" array";
            return result;
        }

        const json&       steps = script.at("steps");
        const std::size_t total = steps.size();
        for (std::size_t i = 0; i < total; ++i)
        {
            const json&       step   = steps[i];
            const std::string prefix = "step " + std::to_string(i + 1) + "/" + std::to_string(total);

            if (!step.is_object() || step.size() != 1)
            {
                result.error = prefix + ": each step must be an object with exactly one action";
                return result;
            }
            const auto         entry  = step.begin();
            const std::string& action = entry.key();
            const json&        args   = entry.value();

            std::optional<platform::benchmark::Report> report;
            try
            {
                platform::benchmark::measure(&report, platform::benchmark::Metrics::NOFPS,
                                             [&] { _step(action, args, prefix, baseDir); });
            }
            catch (const std::exception& error)
            {
                result.error = prefix;
                result.error.append(" (").append(action).append("): ").append(error.what());
                return result;
            }
            ++result.stepsRun;
            result.steps.push_back({i + 1, action, report.value_or(platform::benchmark::Report{})});
        }

        result.ok = true;
        return result;
    }

    void BatchRunner::_step(const std::string& action, const json& args, const std::string& prefix,
                            const std::filesystem::path& baseDir)
    {
        if (action == "open")
            _open(args, prefix, baseDir);
        else if (action == "transform")
            _transform(args, prefix);
        else if (action == "scale")
            _scale(args, prefix);
        else if (action == "paint")
            _paint(args, prefix);
        else if (action == "convert")
            _convert(args, prefix);
        else if (action == "pick")
            _pick(args, prefix);
        else if (action == "section")
            _section(args, prefix);
        else if (action == "cut")
            _cut(args, prefix);
        else if (action == "union")
            _union(args, prefix);
        else if (action == "strain")
            _strain(args, prefix);
        else if (action == "export")
            _export(args, prefix, baseDir);
        else if (action == "export_parts")
            _exportParts(args, prefix, baseDir);
        else if (action == "export_print")
            _exportPrint(args, prefix, baseDir);
        else if (action == "assembly_guide")
            _assemblyGuide(args, prefix, baseDir);
        else if (action == "clear")
        {
            _run(tasks::clearTask(_scene, _editor));
            _splits = {};
            _log << "[batch] " << prefix << ": clear\n";
        }
        else
            throw StepError("unknown action \"" + action + "\"");
    }

    void BatchRunner::_open(const json& args, const std::string& prefix, const std::filesystem::path& baseDir)
    {
        const auto path = resolve(args, baseDir);
        _run(tasks::importTask(_scene, _editor, path));
        const std::size_t index = _scene.size() - 1;
        _log << "[batch] " << prefix << ": open " << geometry::occt::toUtf8(path) << " -> model " << index << " '"
             << _scene.models()[index].name << "' in "
             << platform::benchmark::formatMilliseconds(_scene.models()[index].loadDuration) << "\n";
    }

    void BatchRunner::_transform(const json& args, const std::string& prefix)
    {
        if (!args.is_object())
            throw StepError("expected an object");
        const auto                      move   = vector3(args, "move");
        const auto                      rotate = vector3(args, "rotate");
        const int                       index  = target(args);
        const geometry::occt::Transform transform{move[0], move[1], move[2], rotate[0], rotate[1], rotate[2]};
        for (const auto id : targets(_scene, index))
            _run(tasks::moveTask(_scene, _editor, id, transform));
        _log << "[batch] " << prefix << ": transform " << targetName(index) << "\n";
    }

    void BatchRunner::_scale(const json& args, const std::string& prefix)
    {
        if (!args.is_object())
            throw StepError("expected an object");
        const int  index = target(args);
        const auto ids   = targets(_scene, index);
        const auto box   = tasks::boxAround(_scene, ids);
        if (!box)
            throw StepError("there is nothing to scale");
        const auto factors = scaleFactors(args, box->size());
        _run(tasks::scaleTask(_scene, _editor, ids, factors));
        const auto size = tasks::boxAround(_scene, ids).value_or(service::Box3{}).size();
        _log << "[batch] " << prefix << ": scale " << targetName(index) << " to " << rounded(size.x) << " x " << rounded(size.y) << " x " << rounded(size.z) << " mm\n";
    }

    void BatchRunner::_paint(const json& args, const std::string& prefix)
    {
        if (!args.is_object())
            throw StepError("expected an object");
        const int         index    = target(args);
        const auto        colour   = colourOf(args);
        const std::string reach    = choice(args, "reach", {"model", "face", "brush"});
        const double      diameter = millimeters(args, "diameter", service::PaintTool{}.diameter);
        for (const auto id : targets(_scene, index))
        {
            const auto& model = *_scene.find(id);
            if (reach == "model")
            {
                _run(tasks::fillTask(_scene, _editor, id, std::nullopt, colour));
                continue;
            }
            const auto spot = paintSpot(args, model);
            if (reach == "face")
            {
                _run(tasks::fillTask(_scene, _editor, id, spot.triangle, colour));
                continue;
            }
            const auto [a, b, c] = spot.index->cornersOf(spot.triangle);
            const auto normal    = cross(service::Vec3{b[0] - a[0], b[1] - a[1], b[2] - a[2]}, service::Vec3{c[0] - a[0], c[1] - a[1], c[2] - a[2]});
            const auto stroke    = std::make_shared<service::Stroke>(model.shape, spot.index, diameter / 2.0);
            stroke->dab(spot.at, normal);
            _run(tasks::strokeTask(_scene, _editor, id, stroke, colour));
        }
        _log << "[batch] " << prefix << ": paint " << targetName(index) << " (" << reach << ") " << (colour ? service::hexOf(*colour) : std::string("none")) << "\n";
    }

    void BatchRunner::_convert(const json& args, const std::string& prefix)
    {
        if (!args.is_object())
            throw StepError("expected an object");
        const int index = target(args);
        for (const auto id : targets(_scene, index))
            _run(tasks::convertTask(_scene, _editor, id));
        _log << "[batch] " << prefix << ": convert " << targetName(index) << "\n";
    }

    void BatchRunner::_pick(const json& args, const std::string& prefix)
    {
        // What a first click on a model waits for (its click index, built in
        // the background once per mesh), then the clicks themselves.
        if (!args.is_object())
            throw StepError("expected an object");
        const int         index = target(args);
        const std::size_t rays  = rayCount(args);
        for (const auto id : targets(_scene, index))
        {
            const auto*                                         model     = _scene.find(id);
            const auto                                          start     = std::chrono::steady_clock::now();
            const std::shared_ptr<const service::MeshPickIndex> pickIndex = platform::threading::Dispatcher::getInstance().run(
                service::kPickIndexOperation, [&] { return service::buildPickIndex(model->shape); });
            const auto built = std::chrono::steady_clock::now();
            if (!pickIndex)
                throw StepError("model '" + model->name + "' has no triangles to pick");
            const std::size_t hits = castRays(*pickIndex, rays);
            const auto        done = std::chrono::steady_clock::now();
            _log << "[batch] " << prefix << ": pick '" << model->name << "': index built in "
                 << platform::benchmark::formatMilliseconds(built - start) << ", " << rays << " ray(s) in "
                 << platform::benchmark::formatMilliseconds(done - built) << " (" << hits << " hit the model)\n";
        }
    }

    void BatchRunner::_section(const json& args, const std::string& prefix)
    {
        if (!args.is_object())
            throw StepError("expected an object");
        _split("section", args, prefix, sectionOptions(args, _printers));
    }

    void BatchRunner::_cut(const json& args, const std::string& prefix)
    {
        if (!args.is_object())
            throw StepError("expected an object");
        _split("cut", args, prefix, cutOptions(args, _printers));
    }

    void BatchRunner::_split(const std::string& action, const json& args, const std::string& prefix, tasks::SectionOptions options)
    {
        const auto loads = loadsOf(args);
        options.core     = coreOf(args);
        for (const auto id : targets(_scene, target(args)))
        {
            options.loads = service::toModel(loads, _scene.find(id)->transform);
            _run(tasks::sectionTask(_scene, _editor, id, options, [&](const tasks::SectionReport& report) {
                _log << "[batch] " << prefix << ": " << action << " '" << report.name << "' -> " << report.models.size() << " part(s), ";
                if (report.byHand)
                    _log << report.joints << " joint(s)\n";
                else
                    _log << report.cuts << " cut(s), " << report.joints << " joint(s), " << report.plates << " plate(s), "
                         << std::llround(report.supportVolume) << " mm3 of support\n";
                for (const auto& type : report.jointTypes)
                    _log << "[batch] " << prefix << ": joints: " << type << "\n";
                for (const auto& piece : report.pieces)
                    _log << "[batch] " << prefix << ": needs " << piece << "\n";
                if (report.safety > 0.0) // infinite if no joint bears anything
                    _log << "[batch] " << prefix << ": the weakest joint holds " << (std::isinf(report.safety) ? std::string("any number of") : rounded(report.safety))
                         << " times the load, the model bears " << strainText(report.strain) << "\n";
                _splits.add(report);
                for (const auto& warning : report.warnings)
                    _log << "[batch] " << prefix << ": warning: " << warning << "\n";
            }));
        }
    }

    void BatchRunner::_union(const json& args, const std::string& prefix)
    {
        if (!args.is_object())
            throw StepError("expected an object");
        _run(tasks::unionTask(_scene, _editor, unionTargets(_scene, args), [&](const tasks::UnionReport& report) {
            _log << "[batch] " << prefix << ": union of " << report.sources.size() << " model(s) -> '" << report.name << "', " << report.solids << " solid(s)\n";
        }));
    }

    void BatchRunner::_strain(const json& args, const std::string& prefix)
    {
        if (!args.is_object())
            throw StepError("expected an object");
        const auto loads = loadsOf(args);
        if (loads.empty())
            throw StepError(R"("forces" or "weight" is needed)");
        for (const auto id : targets(_scene, target(args)))
            _run(tasks::strainTask(_scene, id, service::toModel(loads, _scene.find(id)->transform), coreOf(args), [&](const tasks::StrainReport& report) {
                _log << "[batch] " << prefix << ": strain in '" << report.name << "': " << strainText(report.worst) << " at [" << rounded(report.worstAt.x) << ", " << rounded(report.worstAt.y) << ", " << rounded(report.worstAt.z) << "]" << (report.isLoose ? ", but for what is not attached" : "")
                     << (report.isSure ? "" : "; not reliable: too thin, or held by too little") << "\n";
            }));
    }

    void BatchRunner::_exportParts(const json& args, const std::string& prefix, const std::filesystem::path& baseDir)
    {
        const auto folder = resolve(args, baseDir);
        if (_scene.empty())
            throw StepError("could not export to " + geometry::occt::toUtf8(folder) + " (no model loaded)");
        const std::size_t count = _scene.size();
        _run(tasks::exportPartsTask(_scene, _scene.ids(), folder));
        _log << "[batch] " << prefix << ": export_parts " << count << " file(s) to " << geometry::occt::toUtf8(folder) << "\n";
    }

    void BatchRunner::_exportPrint(const json& args, const std::string& prefix, const std::filesystem::path& baseDir)
    {
        if (!args.is_object() || !args.contains("to"))
            throw StepError(R"(expected an object with "to", a path)");
        const auto file     = resolve(args.at("to"), baseDir);
        const auto settings = printSettings(args, _printers);
        if (_scene.empty())
            throw StepError("could not export to " + geometry::occt::toUtf8(file) + " (no model loaded)");
        _run(tasks::printTask(_scene, _scene.ids(), settings, file, [&](const tasks::PrintReport& report) {
            _log << "[batch] " << prefix << ": export_print " << report.models << " model(s) on " << report.files.size() << " plate(s) to " << geometry::occt::toUtf8(report.files.front()) << (report.files.size() > 1 ? "..." : "");
            if (report.estimate)
                _log << ", " << report.estimate->layers << " layers, " << std::lround(report.estimate->seconds / 60.0) << " min, " << std::lround(report.estimate->grams) << " g";
            if (report.estimate && report.estimate->lostShare() >= service::kLostWorthTelling)
                _log << ", " << std::lround(report.estimate->lostShare() * 100.0) << "% too thin to print";
            _log << "\n";
        }));
    }

    void BatchRunner::_assemblyGuide(const json& args, const std::string& prefix, const std::filesystem::path& baseDir)
    {
        const auto file  = resolve(args, baseDir);
        const auto plans = _splits.plans(_scene.ids());
        if (plans.empty())
            throw StepError("no model was split");
        _run(tasks::assemblyGuideTask(plans, file));
        _log << "[batch] " << prefix << ": assembly_guide of " << plans.size() << " model(s) to " << geometry::occt::toUtf8(file) << "\n";
    }

    void BatchRunner::_export(const json& args, const std::string& prefix, const std::filesystem::path& baseDir)
    {
        const auto path = resolve(args, baseDir);
        if (_scene.empty())
            throw StepError("could not export to " + geometry::occt::toUtf8(path) + " (no model loaded)");
        if (path.extension() == ".3mf")
            throw StepError(R"("export" writes STL files: "export_print" is for 3MF ones)");
        _run(tasks::exportTask(_scene, path));
        _log << "[batch] " << prefix << ": export " << geometry::occt::toUtf8(path) << "\n";
    }

    std::string BatchRunner::reportJson(const Result& result)
    {
        json steps = json::array();
        for (const auto& step : result.steps)
        {
            const auto& measured = step.report;
            json        entry    = {{"index", step.index}, {"action", step.action}};
            if (measured.time)
                entry["time_ms"] = measured.time->count();
            if (measured.cpuTime)
                entry["cpu_ms"] = measured.cpuTime->count();
            if (measured.cpuCores)
                entry["cpu_cores"] = *measured.cpuCores;
            if (measured.ramBytes)
                entry["ram_bytes"] = *measured.ramBytes;
            if (measured.pageFaults)
                entry["page_faults"] = *measured.pageFaults;
            if (measured.voluntaryContextSwitches)
                entry["voluntary_context_switches"] = *measured.voluntaryContextSwitches;
            if (measured.involuntaryContextSwitches)
                entry["involuntary_context_switches"] = *measured.involuntaryContextSwitches;
            steps.push_back(std::move(entry));
        }

        json report = {{"format", kReportFormat}, {"ok", result.ok}, {"steps", std::move(steps)}};
        if (!result.ok)
            report["error"] = result.error;
        return report.dump(2);
    }
} // namespace application::workflow
