#include "batch_runner.hpp"

#include "application/tasks/model_tasks.hpp"
#include "geometry/occt/path.hpp"
#include "platform/threading/dispatcher.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <fstream>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <sstream>
#include <stdexcept>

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

    BatchRunner::BatchRunner(service::SceneService& scene, std::ostream& log)
        : _scene(scene)
        , _log(log)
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
        else if (action == "convert")
            _convert(args, prefix);
        else if (action == "pick")
            _pick(args, prefix);
        else if (action == "export")
            _export(args, prefix, baseDir);
        else if (action == "clear")
        {
            _run(tasks::clearTask(_scene, _editor));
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

    void BatchRunner::_export(const json& args, const std::string& prefix, const std::filesystem::path& baseDir)
    {
        const auto path = resolve(args, baseDir);
        if (_scene.empty())
            throw StepError("could not export to " + geometry::occt::toUtf8(path) + " (no model loaded)");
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
