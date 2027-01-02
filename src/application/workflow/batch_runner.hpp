#pragma once

#include "application/service/printer_catalog.hpp"
#include "application/service/scene_service.hpp"
#include "application/tasks/scene_editor.hpp"
#include "application/tasks/section_tasks.hpp"
#include "application/tasks/split_history.hpp"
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
     * - "scale": gives models the size wanted, all together, without moving
     *   the middle of what they stand on. Either "percent" of their size now,
     *   or "width" (X), "depth" (Y) and "height" (Z): a number of
     *   millimeters, or a text with its unit, "mm", "cm", "m", "in" or "ft",
     *   e.g. { "scale": { "height": "12 cm" } }. With one of the three the
     *   others follow in proportion; with two, the last stays as it is.
     *   Optional "target" as for "transform".
     * - "paint": gives models a colour, as the Paint tool does. "colour" is
     *   "#RRGGBB", or "none" to take the paint off. "reach" is "model"
     *   (default), or "face", up to the edges around a point, or "brush", in
     *   a ball around it, "diameter" wide (10 mm). "at" is that point, in the
     *   scene, on the model. Optional "target" as for "transform".
     * - "convert": builds the B-Rep of a model, like an operation that needs
     *   it would. Arguments: an object whose optional "target" is a model
     *   index or "all" (default), e.g. { "convert": { "target": 0 } }.
     * - "pick": what clicking on a model costs: builds its click index (what
     *   the viewer builds in the background after each load), then casts
     *   "rays" lines (default 100) straight down through a grid over the
     *   model, as clicks seen from above. Optional "target" as for
     *   "convert", e.g. { "pick": { "target": 0, "rays": 1000 } }.
     * - "section": splits models into parts that fit a printer (see
     *   docs/SECTIONING.md). The parts replace the model, after the others.
     *   Needs either "printer", an id of the catalog, or "volume", [x, y, z]
     *   in millimeters (with "bed": "round" if it is). Optional: "target" as
     *   for "convert"; "joint", a joint type ("pegs", the default) or "none";
     *   "clearance" and "margin" in millimeters; "orient" (default true) to
     *   turn the parts to need less support; "layout", "plates" (default) or
     *   "assembled". What the model has to bear once assembled, for joints
     *   made for it: "forces", a list of { "at": [x, y, z], "newtons":
     *   [x, y, z] }, and "held", a list of points that can't move (it stands
     *   on its base without any), in the scene; "weight" (default false) to
     *   count its own.
     * - "cut": cuts models in two along a plane of the scene, where they are.
     *   "plane" is { "at": [x, y, z], "normal": [x, y, z] }: a point it goes
     *   through, and which way it faces. Optional: "target", "joint",
     *   "clearance", "forces", "held" and "weight", as for "section"; and a
     *   "printer" or "volume", to be told which parts are too large for it.
     * - "union": makes one model of several. "target" is "all" (default) or a
     *   list of model indices, at least two.
     * - "strain": works out how strained loads make models, in one piece: the
     *   same "target", "forces", "held" and "weight".
     * - "export": writes the scene to an STL file (like File > Export).
     * - "export_parts": writes each model to its own STL file in a folder,
     *   created if needed.
     * - "export_print": writes the models as 3MF files ready to slice, with
     *   their colours: "to" is the file, or, if they take several plates, what
     *   theirs are named after. Optional: "slicer", "prusaslicer" (default),
     *   "bambustudio" (and OrcaSlicer) or "any", without settings; the
     *   "printer" or "volume" whose plates they are put on; "layer" in
     *   millimeters (0.2), "walls" (3), "infill" in % (20), "infill_pattern"
     *   ("line", "grid", "triangles", "cubic", "honeycomb", "gyroid" or
     *   "concentric"; the first by default), "supports" and "brim" (false).
     *   With a "material" ("PLA", "PETG", "ABS", "ASA" or
     *   "TPU") it also sets the slicer's printer and filaments, with "nozzle"
     *   in millimeters (0.4), "temperature" and "bed_temperature" in °C.
     * - "assembly_guide": writes how to put the models split since the last
     *   "clear" back together, as a PDF file.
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
            std::string                 action;    ///< "open", "transform", "scale", "paint", "convert", "pick", "section", "cut", "union", "strain", "export", "export_parts", "export_print", "assembly_guide" or "clear".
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
         * @param printers The printers "section" steps can name.
         */
        BatchRunner(service::SceneService& scene, std::ostream& log, service::PrinterCatalog printers = {});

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
        void _scale(const nlohmann::json& args, const std::string& prefix);
        void _paint(const nlohmann::json& args, const std::string& prefix);
        void _convert(const nlohmann::json& args, const std::string& prefix);
        void _pick(const nlohmann::json& args, const std::string& prefix);
        void _section(const nlohmann::json& args, const std::string& prefix);
        void _cut(const nlohmann::json& args, const std::string& prefix);
        void _split(const std::string& action, const nlohmann::json& args, const std::string& prefix, tasks::SectionOptions options);
        void _union(const nlohmann::json& args, const std::string& prefix);
        void _strain(const nlohmann::json& args, const std::string& prefix);
        void _export(const nlohmann::json& args, const std::string& prefix, const std::filesystem::path& baseDir);
        void _exportParts(const nlohmann::json& args, const std::string& prefix, const std::filesystem::path& baseDir);
        void _exportPrint(const nlohmann::json& args, const std::string& prefix, const std::filesystem::path& baseDir);
        void _assemblyGuide(const nlohmann::json& args, const std::string& prefix, const std::filesystem::path& baseDir);

        service::SceneService&    _scene;
        std::ostream&             _log;
        service::PrinterCatalog   _printers;
        tasks::SceneServiceEditor _editor;
        tasks::TaskManager        _tasks;  // synchronous: the same tasks the GUI runs in the background
        tasks::SplitHistory       _splits; // for "assembly_guide"
    };
} // namespace application::workflow
