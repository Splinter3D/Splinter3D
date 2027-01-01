#include "application/service/gcode_file.hpp"
#include "application/service/print_file.hpp"
#include "application/service/print_settings.hpp"
#include "application/service/scene_service.hpp"
#include "application/workflow/batch_runner.hpp"
#include "geometry/section/mesh.hpp"
#include "support/meshes.hpp"
#include "support/temp_dir.hpp"

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <nlohmann/json.hpp>
#include <numbers>
#include <sstream>
#include <string>
#include <vector>

using application::service::BedShape;
using application::service::BuildVolume;
using application::service::kPrintMaterials;
using application::service::PrintEstimate;
using application::service::PrintSettings;
using application::service::SceneService;
using application::service::SliceError;
using application::service::Slicer;
using application::service::Vec3;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace
{
    struct Job
    {
        PrintSettings settings;
        PrintEstimate estimate;
        std::string   text;

        Job()
        {
            settings.slicer = Slicer::Splinter3D;
        }

        void slice(const Vec3& size)
        {
            SceneService scene;
            scene.add("box", geometry::section::toShape(tests::support::makeBox({0, 0, 0}, size)));
            const auto         plates = application::service::platesFor({{{0, 0, 0}, size}}, settings.volume, 5.0);
            std::ostringstream out;
            estimate = application::service::writeGcode(out, application::service::slicePlate({scene.models().begin(), scene.models().end()}, plates.at(0), settings, {}), settings);
            text     = out.str();
        }
    };

    // What a printer that follows the lines would do.
    struct Printer
    {
        double lowest   = 1e9;
        double highest  = -1e9;
        double filament = 0.0;
        double pulled   = 0.0; // back out of the nozzle
        double fastest  = 0.0; // while printing, mm/min

        explicit Printer(const std::string& text)
        {
            std::istringstream lines(text);
            for (std::string line; std::getline(lines, line);)
            {
                if (!line.starts_with("G1 ") && !line.starts_with("G0 "))
                    continue;
                std::istringstream words(line.substr(3));
                double             extruded = 0.0;
                double             speed    = 0.0;
                bool               isMoving = false;
                for (std::string word; words >> word;)
                {
                    const double value = std::stod(word.substr(1));
                    if (word[0] == 'E')
                        extruded = value;
                    if (word[0] == 'F')
                        speed = value;
                    if (word[0] == 'X' || word[0] == 'Y')
                    {
                        isMoving = true;
                        lowest   = std::min(lowest, value);
                        highest  = std::max(highest, value);
                    }
                }
                if (isMoving)
                {
                    filament += extruded;
                    if (extruded > 0.0)
                    {
                        CHECK(pulled == Approx(0.0).margin(1e-9)); // nothing is printed with the filament pulled back
                        fastest = std::max(fastest, speed);
                    }
                }
                else
                    pulled -= extruded;
            }
        }
    };
} // namespace

TEST_CASE("writeGcode: a printer makes the model, in the middle of the bed", "[unit][application][gcode]")
{
    Job job;
    job.settings.infill = 100;
    job.slice({20, 20, 10});
    const Printer printer(job.text);
    CHECK(printer.lowest > 90.0 + 10.0 - 3.5); // the skirt is 3 mm away
    CHECK(printer.highest < 110.0 + 10.0 + 3.5);
    const double area = 1.75 * 1.75 * std::numbers::pi / 4.0;
    CHECK(printer.filament * area == Approx(4000.0).epsilon(0.03));
    CHECK(job.estimate.layers == 50);
    CHECK(job.estimate.grams == Approx(4.0 * 1.24).epsilon(0.03));
    CHECK(job.estimate.seconds > 300.0);
    CHECK(job.estimate.lostShare() < 0.01);

    CHECK_THAT(job.text, ContainsSubstring("M190 S60"));
    CHECK_THAT(job.text, ContainsSubstring("M109 S215"));
    CHECK(job.text.find("M109") < job.text.find(" E"));
    CHECK_THAT(job.text, ContainsSubstring("M104 S0\nM140 S0"));
    CHECK_THAT(job.text, !ContainsSubstring("nan") && !ContainsSubstring("inf "));
}

TEST_CASE("writeGcode: a filament melts no faster than it can", "[unit][application][gcode]")
{
    Job job;
    job.settings.machine = PrintSettings::Machine{.nozzle = 0.6, .material = kPrintMaterials[4]}; // TPU
    job.settings.layer   = 0.3;
    job.slice({40, 40, 6});
    CHECK_THAT(job.text, ContainsSubstring("M109 S230"));
    CHECK(Printer(job.text).fastest <= 3.0 / (0.675 * 0.3) * 60.0 + 1.0);
}

TEST_CASE("slicePlate: says what it can't print", "[unit][application][gcode]")
{
    Job        job;
    const auto reasonOf = [&](const Vec3& size) {
        try
        {
            job.slice(size);
        }
        catch (const SliceError& error)
        {
            return std::string(error.reason() == SliceError::Reason::LayerTooHigh ? "layer" : "size");
        }
        return std::string();
    };
    CHECK(reasonOf({10, 10, 251}) == "size");
    CHECK(reasonOf({221, 10, 10}) == "size");
    CHECK(reasonOf({219, 10, 1}).empty());
    CHECK_THAT(job.text, !ContainsSubstring("TYPE:Skirt")); // it would leave the bed
    job.settings.volume = {.width = 100, .depth = 100, .height = 100, .shape = BedShape::Round};
    CHECK(reasonOf({80, 80, 1}) == "size");
    CHECK(reasonOf({60, 60, 1}).empty());
    job.settings.layer = 0.35;
    CHECK(reasonOf({10, 10, 10}) == "layer");

    job.settings.layer = 0.2;
    job.slice({20, 0.3, 5});
    CHECK(job.estimate.lostShare() == Approx(1.0));
}

TEST_CASE("Batch: infill has a type, and counts for what a model bears", "[unit][application][gcode][batch][infill]")
{
    const tests::support::TempDir folder;
    const std::string             cube = std::string(SPLINTER3D_TEST_ASSETS_DIR) + "/stl/binary/cube.stl";
    const auto                    run  = [&](const nlohmann::json& step) {
        std::ostringstream                 log;
        SceneService                       scene;
        application::workflow::BatchRunner runner{scene, log};
        const nlohmann::json               script = {{"steps", {{{"open", cube}}, {{"scale", {{"height", 40}}}}, step}}};
        const auto                         error  = runner.run(script.dump(), folder.path()).error;
        return error.empty() ? log.str().substr(log.str().rfind("[batch]")) : "error: " + error;
    };
    const auto print = [&](const char* pattern) { return run({{"export_print", {{"to", "cube.gcode"}, {"slicer", "splinter3d"}, {"infill_pattern", pattern}}}}); };
    CHECK_THAT(print("gyroid"), !ContainsSubstring("error"));
    CHECK_THAT(print("spaghetti"), ContainsSubstring("error"));
    const auto strain = [&](nlohmann::json args) {
        args["weight"] = true;
        return run({{"strain", args}});
    };
    CHECK_THAT(strain(nlohmann::json::object()), ContainsSubstring("% of what is safe"));
    CHECK(strain({{"walls", 2}, {"infill", 10}}) != strain(nlohmann::json::object()));
}

TEST_CASE("export_print: slices, and says how long it takes", "[unit][application][gcode][batch]")
{
    const tests::support::TempDir      folder;
    const std::string                  cube = std::string(SPLINTER3D_TEST_ASSETS_DIR) + "/stl/binary/cube.stl";
    std::ostringstream                 log;
    SceneService                       scene;
    application::workflow::BatchRunner runner{scene, log};
    const nlohmann::json               script = {{"steps", {{{"open", cube}}, {{"scale", {{"height", 20}}}}, {{"export_print", {{"to", "cube.gcode"}, {"slicer", "splinter3d"}}}}}}};
    REQUIRE(runner.run(script.dump(), folder.path()).error.empty());
    CHECK_THAT(log.str(), ContainsSubstring("100 layers"));
    std::ifstream     in(folder.path() / "cube.gcode");
    const std::string text{std::istreambuf_iterator<char>(in), {}};
    CHECK_THAT(text, ContainsSubstring(";TYPE:External perimeter"));
}
