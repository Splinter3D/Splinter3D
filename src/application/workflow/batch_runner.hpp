#pragma once

#include "application/service/scene_service.hpp"
#include "application/tasks/scene_editor.hpp"
#include "application/tasks/task.hpp"
#include "application/tasks/task_manager.hpp"
#include "platform/benchmark/benchmark.hpp"

#include <cstddef>
#include <filesystem>
#include <nlohmann/json_fwd.hpp>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

namespace application::workflow
{
    /**
     * @brief Runs a scripted, non-interactive scenario against a SceneService.
     *
     * Used by `splinter3D --batch <script.json>` (see app/cli/batch_mode.hpp)
     * and by the end-to-end tests. A script is a JSON object whose "steps"
     * array is executed in order, stopping at the first failure:
     *
     * @code{.json}
     * {
     *   "steps": [
     *     { "open": "models/cube.stl" },
     *     { "transform": { "target": 0, "move": [10, 0, 0], "rotate": [0, 0, 90] } },
     *     { "export": "out/cube.stl" },
     *     { "clear": true }
     *   ]
     * }
     * @endcode
     *
     * - "open": imports an STL file (like File > Open).
     * - "transform": sets a model's absolute placement, like the toolbar fields.
     *   "target" is a model index or "all" (default); "move" is in millimeters,
     *   "rotate" in degrees; omitted vectors are [0, 0, 0].
     * - "convert": builds the B-Rep of a model, like an operation that needs
     *   it would. Arguments: an object whose optional "target" is a model
     *   index or "all" (default), e.g. { "convert": { "target": 0 } }.
     * - "pick": what clicking on a model costs: builds its click index (what
     *   the viewer builds in the background after each load), then casts
     *   "rays" lines (default 100) straight down through a grid over the
     *   model, as clicks seen from above. Optional "target" as for
     *   "convert", e.g. { "pick": { "target": 0, "rays": 1000 } }.
     * - "export": writes the scene to an STL file (like File > Export).
     * - "clear": removes every model (like File > New).
     *
     * Relative paths are resolved against the script's directory.
     *
     * Every step is measured (platform::benchmark::measure()), and
     * reportJson() turns the measurements into the machine-readable report
     * `splinter3D --batch script.json --report out.json` writes, which the
     * performance CI compares between builds.
     */
    class BatchRunner
    {
      public:
        /** @brief What one completed step cost. */
        struct StepReport
        {
            std::size_t                 index = 0; ///< 1-based position of the step in the script.
            std::string                 action;    ///< "open", "transform", "convert", "pick", "export" or "clear".
            platform::benchmark::Report report;
        };

        struct Result
        {
            bool                    ok       = false;
            std::size_t             stepsRun = 0; ///< Steps that completed successfully.
            std::string             error;        ///< Why the run stopped, when !ok.
            std::vector<StepReport> steps;        ///< One per completed step, in order.
        };

        /// Version of the reportJson() format; bump it on any incompatible change.
        static constexpr int kReportFormat = 1;

        /**
         * @brief The run as JSON: {"format", "ok", "error" (when !ok), "steps":
         * [{"index", "action", "time_ms", "cpu_ms", "cpu_cores", "ram_bytes",
         * "page_faults", "voluntary_context_switches",
         * "involuntary_context_switches"}]}. A measurement that was not
         * available on this platform is left out.
         */
        [[nodiscard]] static std::string reportJson(const Result& result);

        /**
         * @param scene Scene the steps operate on.
         * @param log Receives one line per step.
         */
        BatchRunner(service::SceneService& scene, std::ostream& log);

        /**
         * @brief Runs a script given as JSON text.
         *
         * @param scriptJson The script: a JSON document listing the steps.
         * @param baseDir Directory relative paths are resolved against.
         */
        Result run(std::string_view scriptJson, const std::filesystem::path& baseDir);

        /**
         * @brief Reads and runs a script file; relative paths in it are
         * resolved against the file's own directory.
         */
        Result runFile(const std::filesystem::path& scriptPath);

      private:
        // Runs task inline; throws (with the task's error) if it failed.
        void _run(tasks::Task task);
        // Runs one step's action (throws on failure); one method per action.
        void _step(const std::string& action, const nlohmann::json& args, const std::string& prefix,
                   const std::filesystem::path& baseDir);
        void _open(const nlohmann::json& args, const std::string& prefix, const std::filesystem::path& baseDir);
        void _transform(const nlohmann::json& args, const std::string& prefix);
        void _convert(const nlohmann::json& args, const std::string& prefix);
        void _pick(const nlohmann::json& args, const std::string& prefix);
        void _export(const nlohmann::json& args, const std::string& prefix, const std::filesystem::path& baseDir);

        service::SceneService&    _scene;
        std::ostream&             _log;
        tasks::SceneServiceEditor _editor;
        tasks::TaskManager        _tasks; // synchronous: the same tasks the GUI runs in the background
    };
} // namespace application::workflow
