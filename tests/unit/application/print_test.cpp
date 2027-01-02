#include "application/service/paint.hpp"
#include "application/service/print_file.hpp"
#include "application/service/print_settings.hpp"
#include "application/service/scene_service.hpp"
#include "application/tasks/print_tasks.hpp"
#include "application/tasks/task_manager.hpp"
#include "application/workflow/batch_runner.hpp"
#include "geometry/section/mesh.hpp"
#include "geometry/slicing/infill_stiffness.hpp"
#include "support/meshes.hpp"
#include "support/temp_dir.hpp"
#include "support/zip.hpp"

#include <algorithm>
#include <array>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <charconv>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using application::service::BedShape;
using application::service::Box3;
using application::service::kMostFilaments;
using application::service::kPaintColours;
using application::service::kPrintMaterials;
using application::service::Paint;
using application::service::paintingCode;
using application::service::platesFor;
using application::service::PrintPlate;
using application::service::PrintSettings;
using application::service::Rgb;
using application::service::SceneService;
using application::service::Slicer;
using application::service::Vec3;
using application::service::writePrintFile;
using application::tasks::plateFiles;
using application::workflow::BatchRunner;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::EndsWith;
using Catch::Matchers::StartsWith;
using geometry::section::toShape;
using tests::support::makeBox;
using tests::support::unzip;

namespace
{
    using Files = std::map<std::string, std::string>;

    constexpr const char* kModel = "3D/3dmodel.model";

    // The value of each attribute of that name, in order.
    std::vector<std::string> valuesOf(const std::string& xml, const std::string& tag, const std::string& attribute)
    {
        std::vector<std::string> values;
        for (std::size_t at = xml.find("<" + tag + " "); at != std::string::npos; at = xml.find("<" + tag + " ", at + 1))
        {
            const std::string element = xml.substr(at, xml.find('>', at) - at);
            const std::size_t from    = element.find(" " + attribute + "=\"");
            const std::size_t start   = from + attribute.size() + 3;
            values.push_back(from == std::string::npos ? std::string() : element.substr(start, element.find('"', start) - start));
        }
        return values;
    }

    std::vector<double> numbersOf(const std::string& text)
    {
        std::istringstream  in(text);
        std::vector<double> numbers;
        for (double number = 0.0; in >> number;)
            numbers.push_back(number);
        return numbers;
    }

    std::size_t countOf(const std::string& text, std::string_view what)
    {
        std::size_t count = 0;
        for (std::size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + 1))
            ++count;
        return count;
    }

    struct PrintFixture
    {
        SceneService  scene;
        PrintSettings settings;

        SceneService::Model& add(const std::string& name, const Vec3& size, const geometry::occt::Transform& where = {})
        {
            scene.add(name, toShape(makeBox({0, 0, 0}, size)));
            scene.setTransform(static_cast<int>(scene.size()) - 1, where);
            models.push_back(scene.models().back());
            return models.back();
        }

        Files write(const PrintPlate& plate)
        {
            std::ostringstream out;
            writePrintFile(out, models, plate, settings, {});
            return unzip(out.str());
        }

        Files write()
        {
            std::vector<Box3> boxes;
            for (const auto& model : models)
                boxes.push_back(application::service::boxAround(model.shape, application::service::placementOf(model.transform), {}));
            const auto plates = platesFor(boxes, settings.volume, 5.0);
            REQUIRE(plates.size() == 1);
            return write(plates.front());
        }

        std::vector<SceneService::Model> models;
    };

    Box3 boxAt(const Vec3& min, const Vec3& size)
    {
        return {min, min + size};
    }
} // namespace

TEST_CASE("Filaments as slicers number them on a triangle", "[application][print]")
{
    CHECK(paintingCode(1) == "4");
    CHECK(paintingCode(2) == "8");
    CHECK(paintingCode(3) == "0C");
    CHECK(paintingCode(4) == "1C");
    CHECK(paintingCode(5) == "2C");
    CHECK(paintingCode(kMostFilaments) == "DC");
}

TEST_CASE_METHOD(PrintFixture, "A 3MF file has the models where they print", "[application][print]")
{
    settings.volume = {.width = 200, .depth = 180, .height = 200};
    add("A <b> & \"c\".stl", {20, 30, 40}, {.moveX = 500, .moveZ = 12});
    add("upright.stl", {10, 10, 60}, {.moveX = 540, .moveZ = -3, .rotateY = 90});
    const auto files = write();
    CHECK(files.contains("[Content_Types].xml"));
    CHECK_THAT(files.at("_rels/.rels"), ContainsSubstring("Target=\"/3D/3dmodel.model\""));
    CHECK(files.contains("Metadata/Slic3r_PE_model.config"));
    CHECK_FALSE(files.contains("Metadata/Slic3r_PE.config")); // the printer is the slicer's

    const std::string& xml = files.at(kModel);
    CHECK_THAT(xml, StartsWith("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<model unit=\"millimeter\""));
    CHECK_THAT(xml, EndsWith("</build>\n</model>\n"));
    CHECK(valuesOf(xml, "object", "name") == std::vector<std::string>{"A &lt;b&gt; &amp; &quot;c&quot;.stl", "upright.stl"});
    CHECK(countOf(xml, "<vertex ") == 16); // shared by the triangles
    CHECK(countOf(xml, "<triangle ") == 24);

    // On the bed, in the middle of it, as they were next to each other.
    const auto transforms = valuesOf(xml, "item", "transform");
    REQUIRE(transforms.size() == 2);
    Box3                all;
    std::array<Box3, 2> boxes;
    const auto          xs = valuesOf(xml, "vertex", "x");
    const auto          ys = valuesOf(xml, "vertex", "y");
    const auto          zs = valuesOf(xml, "vertex", "z");
    for (std::size_t i = 0; i < xs.size(); ++i)
    {
        const auto matrix = numbersOf(transforms[i / 8]);
        REQUIRE(matrix.size() == 12);
        const Vec3 at{std::stod(xs[i]) + matrix[9], std::stod(ys[i]) + matrix[10], std::stod(zs[i]) + matrix[11]};
        boxes.at(i / 8).add(at);
        all.add(at);
    }
    CHECK(all.min.z == Approx(0.0).margin(1e-6));
    CHECK(boxes[1].min.z == Approx(0.0).margin(1e-6));
    CHECK(all.center().x == Approx(100.0));
    CHECK(all.center().y == Approx(90.0));
    CHECK(boxes[1].size().x == Approx(60.0));
    CHECK(boxes[1].size().z == Approx(10.0));
    CHECK(boxes[1].min.x - boxes[0].min.x == Approx(40.0));
}

TEST_CASE_METHOD(PrintFixture, "A 3MF file has the colours, for the standard and for the slicer", "[application][print][paint]")
{
    auto& model = add("painted.stl", {20, 20, 20});
    model.paint = std::make_shared<const Paint>(Paint(12).with({0, 1}, kPaintColours[3]).with({2}, kPaintColours[7]));
    add("plain.stl", {20, 20, 20}, {.moveX = 40});

    auto files = write();
    CHECK(valuesOf(files.at(kModel), "base", "displaycolor") == std::vector<std::string>{"#F9A339", "#E53935", "#1E88E5"});
    CHECK(valuesOf(files.at(kModel), "object", "pindex") == std::vector<std::string>{"0", "0"});
    auto painting = valuesOf(files.at(kModel), "triangle", "slic3rpe:mmu_segmentation");
    CHECK(std::vector(painting.begin(), painting.begin() + 4) == std::vector<std::string>{"8", "8", "0C", ""});
    CHECK(std::all_of(painting.begin() + 3, painting.end(), [](const std::string& code) { return code.empty(); }));
    CHECK(valuesOf(files.at(kModel), "triangle", "p1")[2] == "2");

    settings.slicer = Slicer::BambuStudio;
    files           = write();
    CHECK(valuesOf(files.at(kModel), "triangle", "paint_color")[2] == "0C");
    CHECK_THAT(files.at(kModel), ContainsSubstring("name=\"Application\">BambuStudio-"));
    CHECK(files.contains("Metadata/model_settings.config"));

    settings.slicer = Slicer::Any;
    files           = write();
    CHECK(files.size() == 3); // no settings
    CHECK(valuesOf(files.at(kModel), "triangle", "pid")[2] == "1");
    CHECK_THAT(files.at(kModel), !ContainsSubstring("paint_color") && !ContainsSubstring("slic3rpe") && ContainsSubstring("Splinter3D"));

    // A model all in one colour takes one filament, without painting.
    models.erase(models.begin() + 1);
    models.front().paint = std::make_shared<const Paint>(12, kPaintColours[6]);
    files                = write();
    CHECK(valuesOf(files.at(kModel), "base", "displaycolor") == std::vector<std::string>{"#43A047"});
    CHECK_THAT(files.at(kModel), !ContainsSubstring("p1="));
}

TEST_CASE_METHOD(PrintFixture, "More colours than filaments become the nearest", "[application][print][paint]")
{
    scene.add("many.stl", toShape(tests::support::makeSphere({0, 0, 0}, 10.0, 2)));
    models.push_back(scene.models().back());
    Paint paint(static_cast<std::size_t>(models.front().shape.triangleCount()));
    for (std::uint32_t i = 0; i < 40; ++i)
        paint = paint.with({i}, Rgb{static_cast<std::uint8_t>(6 * i), 0, 0});
    models.front().paint = std::make_shared<const Paint>(paint);
    const auto files     = write();
    CHECK(valuesOf(files.at(kModel), "base", "displaycolor").size() == kMostFilaments);
    const auto painting = valuesOf(files.at(kModel), "triangle", "slic3rpe:mmu_segmentation");
    CHECK(painting[39] == painting[14]); // the reddest there is
}

TEST_CASE_METHOD(PrintFixture, "A 3MF file says how to print", "[application][print]")
{
    add("part.stl", {20, 20, 20});
    settings.layer    = 0.15;
    settings.walls    = 4;
    settings.infill   = 35;
    settings.pattern  = geometry::slicing::Pattern::Gyroid;
    settings.supports = true;
    settings.brim     = true;

    const auto&       prusa  = write();
    const std::string object = prusa.at("Metadata/Slic3r_PE_model.config");
    for (const char* line : {R"(<object id="2" instances_count="1">)", R"(type="object" key="name" value="part.stl")", R"(key="extruder" value="1")", R"(key="layer_height" value="0.15")",
                             R"(key="perimeters" value="4")", R"(key="fill_density" value="35%")", R"(key="fill_pattern" value="gyroid")", R"(key="support_material" value="1")", R"(key="brim_width" value="5")", R"(<volume firstid="0" lastid="11">)"})
        CHECK_THAT(object, ContainsSubstring(line));

    settings.slicer   = Slicer::BambuStudio;
    const auto& bambu = write();
    for (const char* line : {R"(key="wall_loops" value="4")", R"(key="sparse_infill_density" value="35%")", R"(key="sparse_infill_pattern" value="gyroid")", R"(key="enable_support" value="1")", R"(key="brim_type" value="outer_only")"})
        CHECK_THAT(bambu.at("Metadata/model_settings.config"), ContainsSubstring(line));
    CHECK_FALSE(bambu.contains("Metadata/project_settings.config"));
}

TEST_CASE_METHOD(PrintFixture, "A 3MF file can set up the printer and the filaments", "[application][print]")
{
    auto& model      = add("part.stl", {20, 20, 20});
    model.paint      = std::make_shared<const Paint>(Paint(12).with({0}, kPaintColours[3]));
    settings.volume  = {.width = 250, .depth = 210, .height = 220};
    settings.machine = PrintSettings::Machine{.nozzle = 0.6, .material = kPrintMaterials[1]};

    const std::string project = write().at("Metadata/Slic3r_PE.config");
    for (const char* line : {"; bed_shape = 0x0,250x0,250x210,0x210\n", "; max_print_height = 220\n", "; nozzle_diameter = 0.6,0.6\n", "; filament_type = PETG;PETG\n",
                             "; filament_colour = #F9A339;#E53935\n", "; temperature = 240,240\n", "; bed_temperature = 80,80\n", "; single_extruder_multi_material = 1\n", "; layer_height = 0.2\n"})
        CHECK_THAT(project, ContainsSubstring(line));
    // PrusaSlicer stops reading at a line that is not "; key = value", or that is too short.
    std::istringstream lines(project.substr(project.find("\n\n") + 2));
    for (std::string line; std::getline(lines, line);)
    {
        CAPTURE(line);
        CHECK(line.size() >= 10);
        CHECK(line.starts_with("; "));
        CHECK(line.find(" = ") != std::string::npos);
    }

    settings.slicer       = Slicer::BambuStudio;
    settings.volume.shape = BedShape::Round;
    const auto json       = nlohmann::json::parse(write().at("Metadata/project_settings.config"));
    CHECK(json.at("filament_colour") == nlohmann::json{"#F9A339", "#E53935"});
    CHECK(json.at("filament_type") == nlohmann::json{"PETG", "PETG"});
    CHECK(json.at("nozzle_diameter") == nlohmann::json{"0.6"});
    CHECK(json.at("hot_plate_temp") == nlohmann::json{"80", "80"});
    CHECK(json.at("printable_area").size() == 72);
    CHECK(json.at("printable_area")[0] == "125x0");
}

TEST_CASE("coreOf: what is inside follows how it is printed", "[application][print]")
{
    PrintSettings settings;
    settings.infill  = 20;
    settings.pattern = geometry::slicing::Pattern::Gyroid;
    const auto core  = application::service::coreOf(settings);
    CHECK_FALSE(core.isSolid());
    CHECK(core.plastic == Approx(0.2));
    CHECK(core.stiffness == geometry::slicing::stiffnessOf(geometry::slicing::Pattern::Gyroid, 0.2));
    CHECK(core.walls == Approx(3 * 0.45));
    CHECK(core.caps == Approx(0.8));
    settings.infill = 100;
    CHECK(application::service::coreOf(settings).isSolid());
    settings.machine = PrintSettings::Machine{.nozzle = 0.6, .material = kPrintMaterials[1]};
    CHECK(application::service::coreOf(settings).walls == Approx(3 * 0.675));
}

TEST_CASE("platesFor: as they are if they can, else spread over plates", "[application][print]")
{
    const geometry::section::BuildVolume volume{.width = 100, .depth = 100, .height = 100};
    CHECK(platesFor({}, volume, 5.0).empty());

    // Next to each other: they stay so.
    const auto kept = platesFor({boxAt({500, 0, 3}, {40, 40, 10}), boxAt({545, 20, 9}, {40, 40, 10})}, volume, 5.0);
    REQUIRE(kept.size() == 1);
    CHECK(kept[0][1].center.x - kept[0][0].center.x == Approx(45.0));
    CHECK(kept[0][0].move.z == -3.0);
    CHECK(kept[0][1].move.z == -9.0);

    // One over the other, as parts put together: apart.
    const auto apart = platesFor({boxAt({0, 0, 0}, {40, 40, 10}), boxAt({0, 0, 10}, {40, 40, 10})}, volume, 5.0);
    REQUIRE(apart.size() == 1);
    CHECK(length(apart[0][0].center - apart[0][1].center) >= 45.0);

    // Too many for a plate, and one too large for any.
    const auto plates = platesFor({boxAt({0, 0, 0}, {90, 90, 10}), boxAt({0, 0, 0}, {300, 20, 10}), boxAt({0, 0, 0}, {80, 80, 10})}, volume, 5.0);
    REQUIRE(plates.size() == 3);
    CHECK(plates[2][0].model == 1);
    CHECK(plates[2][0].center.x == 50.0);
}

TEST_CASE("plateFiles: a file for each plate", "[application][print]")
{
    CHECK(plateFiles("out/model.3mf", 1) == std::vector<std::filesystem::path>{"out/model.3mf"});
    const auto files = plateFiles("out/model.3mf", 2);
    REQUIRE(files.size() == 2);
    CHECK(files[0].parent_path() == "out");
    CHECK(files[0] != files[1]);
    CHECK(files[1].extension() == ".3mf");
}

TEST_CASE("BatchRunner: export_print", "[application][batch][print]")
{
    const tests::support::TempDir folder;
    SceneService                  scene;
    std::ostringstream            log;
    BatchRunner                   runner{scene, log};
    const auto                    run = [&](const std::string& step) { return runner.run(R"({"steps": [{"export_print": )" + step + "}]}", folder.path()).error; };
    CHECK_THAT(run(R"({"to": "a.3mf"})"), ContainsSubstring("no model loaded"));
    scene.add("a.stl", toShape(makeBox({0, 0, 0}, {90, 90, 20})));
    scene.add("b.stl", toShape(makeBox({0, 0, 0}, {90, 90, 20})));

    CHECK(run(R"({"to": "sub/both.3mf", "volume": [200, 200, 200], "material": "ABS", "walls": 5})").empty());
    std::ifstream     in(folder.path() / "sub" / "both.3mf", std::ios::binary);
    const std::string bytes{std::istreambuf_iterator<char>(in), {}};
    in.close();
    const auto files = unzip(bytes);
    CHECK(countOf(files.at(kModel), "<item ") == 2);
    CHECK_THAT(files.at("Metadata/Slic3r_PE.config"), ContainsSubstring("; perimeters = 5\n") && ContainsSubstring("; temperature = 250\n"));
    CHECK_THAT(log.str(), ContainsSubstring("export_print 2 model(s) on 1 plate(s)"));

    CHECK(run(R"({"to": "each.3mf", "volume": [100, 100, 100], "slicer": "any"})").empty());
    CHECK_THAT(log.str(), ContainsSubstring("on 2 plate(s)"));
    CHECK(std::ranges::distance(std::filesystem::directory_iterator(folder.path()), std::filesystem::directory_iterator()) == 3);

    CHECK_THAT(runner.run(R"({"steps": [{"export": "a.3mf"}]})", folder.path()).error, ContainsSubstring("\"export_print\" is for 3MF"));
    CHECK_THAT(run(R"("a.3mf")"), ContainsSubstring("\"to\", a path"));
    CHECK_THAT(run(R"({"to": "a.3mf", "slicer": "cura"})"), ContainsSubstring("\"slicer\" must be"));
    CHECK_THAT(run(R"({"to": "a.3mf", "infill": 101})"), ContainsSubstring("\"infill\" must be a whole number from 0 to 100"));
    CHECK_THAT(run(R"({"to": "a.3mf", "walls": 2.5})"), ContainsSubstring("\"walls\" must be a whole number"));
    CHECK_THAT(run(R"({"to": "a.3mf", "layer": 0})"), ContainsSubstring("must be positive"));
    CHECK_THAT(run(R"({"to": "a.3mf", "material": "wood"})"), ContainsSubstring("\"material\" must be"));
}
