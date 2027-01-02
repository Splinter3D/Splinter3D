#include "application/tasks/edit_tasks.hpp"
#include "application/tasks/task.hpp"
#include "geometry/occt/shape.hpp"
#include "geometry/occt/transform.hpp"
#include "platform/logger/logger.hpp"
#include "platform/settings/settings_registry.hpp"
#include "support/telemetry_capture.hpp"
#include "support/temp_dir.hpp"
#include "support/wx_helpers.hpp"
#include "ui/framework/occt/model_viewer_panel.hpp"

#include <array>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <gp_Pnt.hxx>
#include <iostream>
#include <numeric>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#include <wx/glcanvas.h>
#include <wx/sizer.h>

// Exercises the real OCCT viewer (OpenGL context, AIS presentations, manipulator)
// inside a shown frame. On headless Linux this needs Xvfb + Mesa (see Tests.py).

using Catch::Approx;
using Catch::Matchers::ContainsSubstring;
using tests::support::ScopedFrame;
using ui::framework::occt::ModelViewerPanel;

namespace
{
    const std::filesystem::path kCube = std::filesystem::path(SPLINTER3D_TEST_ASSETS_DIR) / "stl" / "ascii" / "cube.stl";

    class ViewerFixture
    {
      public:
        ViewerFixture()
            : frame(nullptr, wxID_ANY, "ModelViewerPanel test", wxDefaultPosition, wxSize(640, 480))
            , panel(new ModelViewerPanel(frame.get()))
        {
            auto* sizer = new wxBoxSizer(wxVERTICAL);
            sizer->Add(panel, 1, wxEXPAND);
            frame->SetSizer(sizer);
            frame.showAndWait();

            panel->SetOnModelStateChanged([this](bool hasModel) { states.push_back(hasModel); });
            // A real dialog would block the test until someone clicks it.
            panel->SetConfirmConvertLoaded([](ModelViewerPanel::LoadedModelsQuestion, std::size_t) {
                FAIL_CHECK("unexpected \"convert loaded models?\" dialog");
                return false;
            });
        }

        // A task that holds `id` until cancelled: anything later on that model queues behind it.
        application::tasks::TaskId hold(application::service::ModelId id)
        {
            application::tasks::Task task;
            task.name      = "hold";
            task.operation = "test.hold";
            task.writes    = {id};
            task.work      = [](application::tasks::TaskContext& context) {
                while (!context.cancelled())
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
            };
            task.apply = [] { };
            return panel->tasks().submit(std::move(task));
        }

        // Waits until every task the panel started is over (tasks apply on the
        // UI thread, through events this pumps).
        bool settle()
        {
            return tests::support::pumpUntil([this] { return panel->tasks().idle(); });
        }

        ScopedFrame<>     frame;
        ModelViewerPanel* panel;
        std::vector<bool> states;
    };
} // namespace

TEST_CASE_METHOD(ViewerFixture, "ModelViewerPanel: loading models", "[integration][ui][viewer]")
{
    REQUIRE_FALSE(panel->hasModel());

    REQUIRE(panel->loadFile(kCube));
    REQUIRE(panel->loadFile(kCube));
    REQUIRE(settle());

    CHECK(panel->hasModel());
    CHECK(panel->GetModelNames() == std::vector<wxString>{"cube.stl", "cube.stl (2)"});
    CHECK(states == std::vector<bool>{true, true});
}

TEST_CASE_METHOD(ViewerFixture, "ModelViewerPanel: a failed load changes nothing", "[integration][ui][viewer]")
{
    REQUIRE(panel->loadFile(kCube.parent_path() / "missing.stl"));
    REQUIRE(settle());

    CHECK_FALSE(panel->hasModel());
    CHECK(states.empty());
    const auto cards = panel->tasks().snapshots();
    REQUIRE(cards.size() == 1);
    CHECK(cards[0].state == application::tasks::TaskState::Failed);
    CHECK_FALSE(cards[0].error.empty());
}

TEST_CASE_METHOD(ViewerFixture, "ModelViewerPanel: transforms are applied per target", "[integration][ui][viewer]")
{
    panel->loadFile(kCube);
    REQUIRE(settle());
    panel->loadFile(kCube);
    REQUIRE(settle());

    panel->setTransform(1, {10, 20, 30, 0, 0, 90});
    CHECK(panel->GetTransform(0) == ModelViewerPanel::TransformValues{});
    CHECK(panel->GetTransform(1) == ModelViewerPanel::TransformValues{10, 20, 30, 0, 0, 90});

    panel->setTransform(-1, {1, 2, 3, 4, 5, 6});
    CHECK(panel->GetTransform(0) == ModelViewerPanel::TransformValues{1, 2, 3, 4, 5, 6});
    CHECK(panel->GetTransform(1) == ModelViewerPanel::TransformValues{1, 2, 3, 4, 5, 6});
}

TEST_CASE_METHOD(ViewerFixture, "ModelViewerPanel: gizmo can be shown, switched and hidden", "[integration][ui][viewer]")
{
    panel->loadFile(kCube);
    REQUIRE(settle());

    // Builds/attaches a fresh AIS_Manipulator each time (see setGizmoTarget());
    // a stale-selection bug here used to segfault inside OCCT.
    panel->SetGizmoState(0, ModelViewerPanel::GizmoTool::Move);
    panel->SetGizmoState(0, ModelViewerPanel::GizmoTool::Rotate);
    panel->setTransform(0, {5, 0, 0, 0, 0, 45}); // repositions the visible gizmo
    panel->SetGizmoState(-1, ModelViewerPanel::GizmoTool::Move);
    panel->SetGizmoState(0, ModelViewerPanel::GizmoTool::None);
    tests::support::pumpEvents();

    CHECK(panel->GetTransform(0) == ModelViewerPanel::TransformValues{5, 0, 0, 0, 0, 45});
}

TEST_CASE_METHOD(ViewerFixture, "ModelViewerPanel: export and new file", "[integration][ui][viewer]")
{
    tests::support::TempDir tmp;
    const auto              output = tmp.path() / "export.stl";

    CHECK_FALSE(panel->exportFile(output)); // nothing loaded yet

    panel->loadFile(kCube);
    REQUIRE(settle());
    CHECK(panel->exportFile(output));
    REQUIRE(settle());
    CHECK(std::filesystem::file_size(output) > 0);

    panel->newFile();
    REQUIRE(settle());
    CHECK_FALSE(panel->hasModel());
    CHECK(panel->GetModelNames().empty());
    CHECK(states == std::vector<bool>{true, false});
}

namespace
{
    // Sends a mouse event to the viewer's GL canvas, as the user's mouse would.
    void sendMouse(wxWindow* canvas, wxEventType type, int x, int y, int wheelRotation = 0)
    {
        wxMouseEvent event(type);
        event.SetEventObject(canvas);
        event.SetPosition(wxPoint(x, y));
        event.m_x = x;
        event.m_y = y;
        if (type == wxEVT_MOTION)
            event.m_leftDown = true;
        event.m_wheelRotation = wheelRotation;
        event.m_wheelDelta    = 120;
        canvas->HandleWindowEvent(event);
    }
} // namespace

TEST_CASE_METHOD(ViewerFixture, "ModelViewerPanel: camera controls never move the model", "[integration][ui][viewer]")
{
    auto* canvas = tests::support::findDescendant<wxGLCanvas>(panel);
    REQUIRE(canvas != nullptr);
    panel->loadFile(kCube);
    REQUIRE(settle());
    panel->setTransform(0, {1, 2, 3, 0, 0, 0});

    SECTION("left drag orbits")
    {
        sendMouse(canvas, wxEVT_LEFT_DOWN, 100, 100);
        sendMouse(canvas, wxEVT_MOTION, 140, 120);
        sendMouse(canvas, wxEVT_MOTION, 180, 140);
        sendMouse(canvas, wxEVT_LEFT_UP, 180, 140);
    }

    SECTION("middle drag pans")
    {
        sendMouse(canvas, wxEVT_MIDDLE_DOWN, 100, 100);
        sendMouse(canvas, wxEVT_MOTION, 130, 90);
        sendMouse(canvas, wxEVT_MIDDLE_UP, 130, 90);
    }

    SECTION("wheel zooms in and out")
    {
        for (int i = 0; i < 30; ++i) // past the zoom clamp
            sendMouse(canvas, wxEVT_MOUSEWHEEL, 100, 100, 120);
        sendMouse(canvas, wxEVT_MOUSEWHEEL, 100, 100, -120);
        // Trackpad-sized deltas (well below one notch) and empty events.
        sendMouse(canvas, wxEVT_MOUSEWHEEL, 100, 100, 3);
        sendMouse(canvas, wxEVT_MOUSEWHEEL, 100, 100, -3);
        sendMouse(canvas, wxEVT_MOUSEWHEEL, 100, 100, 0);
    }

    SECTION("moving without a button pressed does nothing")
    {
        wxMouseEvent move(wxEVT_MOTION);
        move.SetEventObject(canvas);
        canvas->HandleWindowEvent(move);
    }

    SECTION("resizing")
    {
        frame->SetSize(800, 600);
        tests::support::pumpEvents();
    }

    SECTION("dragging with the gizmo active but missing it falls back to orbiting")
    {
        panel->SetGizmoState(0, ModelViewerPanel::GizmoTool::Move);
        sendMouse(canvas, wxEVT_LEFT_DOWN, 5, 5); // a corner, far from the gizmo
        sendMouse(canvas, wxEVT_MOTION, 40, 30);
        sendMouse(canvas, wxEVT_LEFT_UP, 40, 30);
    }

    tests::support::pumpEvents();
    CHECK_FALSE(canvas->HasCapture());
    CHECK(panel->GetTransform(0) == ModelViewerPanel::TransformValues{1, 2, 3, 0, 0, 0});
}

TEST_CASE_METHOD(ViewerFixture, "ModelViewerPanel: what is under the pointer follows a middle drag", "[integration][ui][viewer]")
{
    const std::string workshop = GENERATE("0", "1");
    CAPTURE(workshop);
    platform::settings::SettingsRegistry::getInstance().set("viewer.workshop", workshop);
    auto* canvas = tests::support::findDescendant<wxGLCanvas>(panel);
    REQUIRE(canvas != nullptr);
    panel->loadFile(kCube);
    REQUIRE(settle());
    const auto box = panel->GetShownBounds(0);
    REQUIRE(box.has_value());
    const gp_Pnt  middle((box->min.x + box->max.x) / 2, (box->min.y + box->max.y) / 2, (box->min.z + box->max.z) / 2);
    const wxPoint before = panel->ProjectToCanvas(middle);

    const auto isMovedBy = [&](int x, int y) {
        const wxPoint moved = panel->ProjectToCanvas(middle) - before;
        CAPTURE(moved.x, moved.y, x, y);
        CHECK(std::abs(moved.x - x) <= 6);
        CHECK(std::abs(moved.y - y) <= 6);
    };
    sendMouse(canvas, wxEVT_MIDDLE_DOWN, 100, 100);
    for (int step = 1; step <= 10; ++step) // many small moves, as a mouse sends them
        sendMouse(canvas, wxEVT_MOTION, 100 + 6 * step, 100 + 4 * step);
    isMovedBy(60, 40);

    // The wheel turned with the button held: the drag goes on from there.
    sendMouse(canvas, wxEVT_MOUSEWHEEL, 160, 140, 120);
    const wxPoint zoomed = panel->ProjectToCanvas(middle) - before;
    for (int step = 1; step <= 10; ++step)
        sendMouse(canvas, wxEVT_MOTION, 160 - 6 * step, 140 - 4 * step);
    sendMouse(canvas, wxEVT_MIDDLE_UP, 100, 100);
    isMovedBy(zoomed.x - 60, zoomed.y - 40);
    CHECK_FALSE(canvas->HasCapture());
}

TEST_CASE("ModelViewerPanel: mouse input before any model is loaded is harmless", "[integration][ui][viewer]")
{
    ScopedFrame<> frame(nullptr, wxID_ANY, "Uninitialized viewer", wxDefaultPosition, wxSize(320, 240));
    auto*         panel  = new ModelViewerPanel(frame.get());
    auto*         canvas = tests::support::findDescendant<wxGLCanvas>(panel);
    REQUIRE(canvas != nullptr);

    // Not shown, so the OCCT viewer was never created: handlers must bail out.
    sendMouse(canvas, wxEVT_MOTION, 10, 10);
    sendMouse(canvas, wxEVT_MOUSEWHEEL, 10, 10, 120);
    panel->setTransform(0, {1, 0, 0, 0, 0, 0});
    panel->SetGizmoState(0, ModelViewerPanel::GizmoTool::Move);

    CHECK_FALSE(panel->hasModel());
    CHECK(panel->GetModelNames().empty());
}

TEST_CASE_METHOD(ViewerFixture, "ModelViewerPanel: logs import and display times", "[integration][ui][viewer]")
{
    std::ostringstream captured;
    std::streambuf*    previous = std::clog.rdbuf(captured.rdbuf());
    platform::logger::logger::setDebug(true); // what Bootstrap does in the app

    const bool loaded = panel->loadFile(kCube);
    REQUIRE(settle());

    platform::logger::logger::setDebug(false);
    std::clog.rdbuf(previous);

    REQUIRE(loaded);
    const std::string log = captured.str();
    CHECK_THAT(log, ContainsSubstring("[scene] imported 'cube.stl' from ") && ContainsSubstring(" ms"));
    CHECK_THAT(log, ContainsSubstring("[viewer] displayed 'cube.stl' (time ") && ContainsSubstring(", total "));
}

TEST_CASE_METHOD(ViewerFixture, "ModelViewerPanel: tells telemetry the display step and the time to model shown",
                 "[integration][ui][viewer][telemetry]")
{
    tests::support::TelemetryCapture capture;
    REQUIRE(panel->loadFile(kCube));
    REQUIRE(tests::support::pumpUntil([this] { return panel->tasks().idle() && panel->DisplayReady() && panel->PickDataReady(); }));
    // A run's sample is recorded just after it hands its result to the UI thread.
    REQUIRE(tests::support::pumpUntil([&capture] { return !capture.samples("viewer.pick_index").empty(); }));

    const auto imports = capture.samples("model.import");
    const auto display = capture.samples("viewer.display");
    const auto shown   = capture.samples("model.shown");
    const auto index   = capture.samples("viewer.pick_index");
    REQUIRE(imports.size() == 1);
    REQUIRE(display.size() == 1);
    REQUIRE(shown.size() == 1);
    CHECK(display[0].at("attributes").at("triangles") == 12.0);
    CHECK(display[0].contains("wall_ms"));
    CHECK(shown[0].at("attributes").at("triangles") == 12.0);
    // Import plus display: never shorter than the import alone.
    CHECK(shown[0].at("wall_ms").get<double>() >= imports[0].at("wall_ms").get<double>());
    REQUIRE(index.size() == 1);
    CHECK(index[0].at("attributes").at("triangles") == 12.0);
}

TEST_CASE_METHOD(ViewerFixture, "ModelViewerPanel: a large mesh is prepared for display in the background", "[integration][ui][viewer]")
{
    // A 388 x 388 grid, two triangles per square (301 088): over the size
    // the UI thread prepares at once.
    const tests::support::TempDir dir;
    const auto                    file = dir.path() / "grid.stl";
    constexpr std::uint32_t       size = 388;
    {
        std::ofstream        out(file, std::ios::binary);
        std::array<char, 80> header{};
        out.write(header.data(), header.size());
        const std::uint32_t triangles = 2 * size * size;
        out.write(reinterpret_cast<const char*>(&triangles), sizeof(triangles)); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast)
        const auto facet = [&out](std::array<float, 9> corners) {
            const std::array<float, 3> normal{0.0F, 0.0F, 1.0F};
            const std::uint16_t        attribute = 0;
            out.write(reinterpret_cast<const char*>(normal.data()), sizeof(normal));   // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast)
            out.write(reinterpret_cast<const char*>(corners.data()), sizeof(corners)); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast)
            out.write(reinterpret_cast<const char*>(&attribute), sizeof(attribute));   // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast)
        };
        for (std::uint32_t row = 0; row < size; ++row)
            for (std::uint32_t column = 0; column < size; ++column)
            {
                const auto x = static_cast<float>(column);
                const auto y = static_cast<float>(row);
                facet({x, y, 0.0F, x + 1.0F, y, 0.0F, x + 1.0F, y + 1.0F, 0.0F});
                facet({x, y, 0.0F, x + 1.0F, y + 1.0F, 0.0F, x, y + 1.0F, 0.0F});
            }
    }

    tests::support::TelemetryCapture telemetry;
    std::ostringstream               captured;
    std::streambuf*                  previous = std::clog.rdbuf(captured.rdbuf());
    platform::logger::logger::setDebug(true);
    REQUIRE(panel->loadFile(file));
    const bool shown = tests::support::pumpUntil([this] { return panel->tasks().idle() && panel->DisplayReady(); },
                                                 std::chrono::seconds(60));
    platform::logger::logger::setDebug(false);
    std::clog.rdbuf(previous);

    REQUIRE(shown);
    CHECK(panel->hasModel());
    CHECK_THAT(captured.str(), ContainsSubstring("[viewer] displayed 'grid.stl' (time ") &&
                                   ContainsSubstring("; prepared in background "));
    REQUIRE(tests::support::pumpUntil([&telemetry] { return !telemetry.samples("viewer.display.prepare").empty(); })); // recorded just after the hand-over
    const auto prepared = telemetry.samples("viewer.display.prepare");
    REQUIRE(prepared.size() == 1);
    CHECK(prepared[0].at("attributes").at("triangles") == static_cast<double>(2 * size * size));

    // Hidden and shown again: still drawn (the prepared data was used once).
    panel->SetModelVisibility(0, false);
    panel->SetModelVisibility(0, true);
    CHECK(panel->GetModelVisibility() == std::vector<bool>{true});
    panel->FitAll();
    REQUIRE(tests::support::pumpUntil([this] { return panel->PickDataReady(); }, std::chrono::seconds(60)));
    CHECK(panel->PickModelAt(wxPoint(panel->GetClientSize().x / 2, panel->GetClientSize().y / 2)) == 0);
}

TEST_CASE_METHOD(ViewerFixture, "ModelViewerPanel: show and hide models", "[integration][ui][viewer]")
{
    panel->loadFile(kCube);
    panel->loadFile(kCube);
    REQUIRE(settle());
    REQUIRE(panel->GetModelVisibility() == std::vector<bool>{true, true});

    panel->SetModelVisibility(0, false);
    CHECK(panel->GetModelVisibility() == std::vector<bool>{false, true});

    panel->SetModelVisibility(0, true);
    CHECK(panel->GetModelVisibility() == std::vector<bool>{true, true});

    // Out of range: ignored.
    panel->SetModelVisibility(5, false);
    panel->SetModelVisibility(-1, false);
    CHECK(panel->GetModelVisibility() == std::vector<bool>{true, true});

    // A hidden model stays in the scene and keeps its transform.
    panel->SetModelVisibility(1, false);
    panel->setTransform(1, {3, 0, 0, 0, 0, 0});
    CHECK(panel->GetModelNames().size() == 2);
    CHECK(panel->GetTransform(1).moveX == 3.0);
}

TEST_CASE_METHOD(ViewerFixture, "ModelViewerPanel: removing a model", "[integration][ui][viewer]")
{
    tests::support::TempDir tmp;
    panel->loadFile(kCube);
    panel->loadFile(kCube);
    panel->loadFile(kCube);
    REQUIRE(settle());
    panel->setTransform(2, {7, 0, 0, 0, 0, 0});
    panel->SetModelVisibility(2, false);
    states.clear();

    panel->RemoveModel(1);

    CHECK(panel->GetModelNames() == std::vector<wxString>{"cube.stl", "cube.stl (3)"});
    // The models after it shift down with their transform and visibility.
    CHECK(panel->GetTransform(1).moveX == 7.0);
    CHECK(panel->GetModelVisibility() == std::vector<bool>{true, false});
    CHECK(states == std::vector<bool>{true});

    // The scene and the viewport stay in step: export sees 2 cubes.
    REQUIRE(panel->exportFile(tmp.path() / "out.stl"));
    REQUIRE(settle());
    CHECK(geometry::occt::Shape::fromSTL(tmp.path() / "out.stl").isNull() == false);

    panel->RemoveModel(9); // nothing removed (the state is still re-notified)
    CHECK(panel->GetModelNames().size() == 2);
    panel->RemoveModel(0);
    panel->RemoveModel(0);
    CHECK_FALSE(panel->hasModel());
    CHECK(states == std::vector<bool>{true, true, true, false});
}

TEST_CASE_METHOD(ViewerFixture, "ModelViewerPanel: removing the gizmo's model hides the gizmo", "[integration][ui][viewer]")
{
    panel->loadFile(kCube);
    panel->loadFile(kCube);
    REQUIRE(settle());
    panel->SetGizmoState(1, ModelViewerPanel::GizmoTool::Move);

    panel->RemoveModel(1);
    // The gizmo must not point at a removed (or shifted) model any more.
    panel->setTransform(0, {1, 0, 0, 0, 0, 0});
    panel->SetGizmoState(0, ModelViewerPanel::GizmoTool::Rotate);

    CHECK(panel->GetTransform(0).moveX == 1.0);
}

TEST_CASE_METHOD(ViewerFixture, "ModelViewerPanel: focusing a model keeps visibility", "[integration][ui][viewer]")
{
    panel->loadFile(kCube);
    panel->loadFile(kCube);
    REQUIRE(settle());
    panel->setTransform(1, {100, 0, 0, 0, 0, 0});
    panel->SetModelVisibility(0, false);

    panel->FocusModel(1);
    panel->FocusModel(0); // a hidden model can be framed too
    panel->FocusModel(4); // ignored

    CHECK(panel->GetModelVisibility() == std::vector<bool>{false, true});
}

TEST_CASE("ModelViewerPanel: model management before the viewer exists is harmless", "[integration][ui][viewer]")
{
    ScopedFrame<> frame(nullptr, wxID_ANY, "Uninitialized viewer", wxDefaultPosition, wxSize(320, 240));
    auto*         panel = new ModelViewerPanel(frame.get());

    panel->SetModelVisibility(0, false);
    panel->RemoveModel(0);
    panel->FocusModel(0);

    CHECK(panel->GetModelVisibility().empty());
}

TEST_CASE_METHOD(ViewerFixture, "ModelViewerPanel: loadFile returns before the model is loaded", "[integration][ui][viewer][tasks]")
{
    REQUIRE(panel->loadFile(kCube));
    CHECK_FALSE(panel->hasModel()); // still importing in the background
    REQUIRE(settle());
    CHECK(panel->hasModel());
}

TEST_CASE_METHOD(ViewerFixture, "ModelViewerPanel: cancelling an import adds nothing", "[integration][ui][viewer][tasks]")
{
    REQUIRE(panel->loadFile(kCube));
    const auto cards = panel->tasks().snapshots();
    REQUIRE(cards.size() == 1);
    panel->tasks().cancel(cards[0].id);
    REQUIRE(settle());
    CHECK_FALSE(panel->hasModel());
    CHECK(states.empty());
}

TEST_CASE_METHOD(ViewerFixture, "ModelViewerPanel: a cancelled export leaves no file", "[integration][ui][viewer][tasks]")
{
    tests::support::TempDir tmp;
    const auto              output = tmp.path() / "out.stl";
    panel->loadFile(kCube);
    REQUIRE(settle());

    const auto holder = hold(panel->GetModelIds().front());
    REQUIRE(panel->exportFile(output)); // queued behind the holder
    const auto cards = panel->tasks().snapshots();
    REQUIRE(cards.size() == 2);
    panel->tasks().cancel(cards[1].id);
    panel->tasks().cancel(holder);
    REQUIRE(settle());

    CHECK_FALSE(std::filesystem::exists(output));
    CHECK_FALSE(tests::support::hasTemporaryFiles(tmp.path()));
}

TEST_CASE_METHOD(ViewerFixture, "ModelViewerPanel: a move on a busy model waits for it", "[integration][ui][viewer][tasks]")
{
    panel->loadFile(kCube);
    REQUIRE(settle());

    const auto holder = hold(panel->GetModelIds().front());
    panel->setTransform(0, {5, 0, 0, 0, 0, 0});
    CHECK(panel->GetTransform(0).moveX == 0.0); // queued behind the holder
    CHECK(panel->tasks().pending() == 2);

    panel->tasks().cancel(holder); // the next task on the model goes ahead
    REQUIRE(settle());
    CHECK(panel->GetTransform(0).moveX == 5.0);
}

TEST_CASE("ModelViewerPanel: destroying the panel with a running task is safe", "[integration][ui][viewer][tasks]")
{
    ScopedFrame<> frame(nullptr, wxID_ANY, "Busy viewer", wxDefaultPosition, wxSize(320, 240));
    auto*         panel = new ModelViewerPanel(frame.get());
    auto*         sizer = new wxBoxSizer(wxVERTICAL);
    sizer->Add(panel, 1, wxEXPAND);
    frame->SetSizer(sizer);
    frame.showAndWait();

    REQUIRE(panel->loadFile(kCube));
    CHECK(panel->tasks().pending() == 1);
    // ScopedFrame destroys the frame here, with the import possibly still running.
}

TEST_CASE_METHOD(ViewerFixture, "ModelViewerPanel: exporting right after opening waits for the import", "[integration][ui][viewer][tasks]")
{
    tests::support::TempDir tmp;
    const auto              output = tmp.path() / "out.stl";
    REQUIRE(panel->loadFile(kCube));
    REQUIRE(panel->exportFile(output)); // the cube is still being read
    REQUIRE(settle());
    CHECK(std::filesystem::exists(output));
}

TEST_CASE_METHOD(ViewerFixture, "ModelViewerPanel: dragging the gizmo of a busy model previews, then queues", "[integration][ui][viewer][tasks]")
{
    panel->loadFile(kCube);
    REQUIRE(settle());
    const auto holder = hold(panel->GetModelIds().front());

    panel->SimulateGizmoDrag(0, ModelViewerPanel::TransformValues{5, 0, 0, 0, 0, 0});
    CHECK(panel->GetTransform(0).moveX == 5.0); // the toolbar follows the preview
    CHECK(panel->tasks().pending() == 1);       // nothing queued while dragging

    panel->SimulateGizmoRelease();
    CHECK(panel->GetTransform(0).moveX == 0.0); // back where the scene has it...
    CHECK(panel->tasks().pending() == 2);       // ...with the move queued

    panel->tasks().cancel(holder);
    REQUIRE(settle());
    CHECK(panel->GetTransform(0).moveX == 5.0);
}

TEST_CASE_METHOD(ViewerFixture, "ModelViewerPanel: losing the mouse mid-drag ends the drag", "[integration][ui][viewer][tasks]")
{
    auto* canvas = tests::support::findDescendant<wxGLCanvas>(panel);
    panel->loadFile(kCube);
    REQUIRE(settle());
    const auto holder = hold(panel->GetModelIds().front());

    panel->SimulateGizmoDrag(0, ModelViewerPanel::TransformValues{5, 0, 0, 0, 0, 0});
    wxMouseCaptureLostEvent lost(canvas->GetId());
    lost.SetEventObject(canvas);
    canvas->HandleWindowEvent(lost);
    CHECK(panel->tasks().pending() == 2); // the previewed move was queued
    CHECK(panel->GetTransform(0).moveX == 0.0);

    panel->tasks().cancel(holder);
    REQUIRE(settle());
}

TEST_CASE_METHOD(ViewerFixture, "ModelViewerPanel: an import finishing mid-orbit leaves the camera alone", "[integration][ui][viewer][tasks]")
{
    auto* canvas = tests::support::findDescendant<wxGLCanvas>(panel);
    panel->loadFile(kCube);
    REQUIRE(settle());
    sendMouse(canvas, wxEVT_MIDDLE_DOWN, 100, 100); // pan the camera away from the fitted view
    sendMouse(canvas, wxEVT_MOTION, 160, 140);
    sendMouse(canvas, wxEVT_MIDDLE_UP, 160, 140);
    const auto panned = panel->CameraEye();

    // Once the press grabs the mouse, GTK sends the canvas the real pointer's
    // motion, which would orbit the camera: the press alone is the orbit here.
    int        realMotions = 0;
    const auto swallow     = [&realMotions](wxMouseEvent&) { ++realMotions; };
    canvas->Bind(wxEVT_MOTION, swallow);
    sendMouse(canvas, wxEVT_LEFT_DOWN, 100, 100); // orbiting...
    panel->loadFile(kCube);
    REQUIRE(settle()); // ...when the import lands
    INFO("pointer motions swallowed: " << realMotions);
    CHECK(panel->CameraEye() == panned);
    sendMouse(canvas, wxEVT_LEFT_UP, 100, 100);
    canvas->Unbind(wxEVT_MOTION, swallow);
}

TEST_CASE_METHOD(ViewerFixture, "ModelViewerPanel: importing never converts to a B-Rep", "[integration][ui][viewer][tasks]")
{
    std::vector<std::string> names;
    panel->tasks().setListener([&](const application::tasks::TaskSnapshot& snapshot, bool removed) {
        if (!removed)
            names.push_back(snapshot.name);
    });
    REQUIRE(panel->loadFile(kCube));
    REQUIRE(settle());
    panel->setTransform(0, {1, 0, 0, 0, 0, 0});
    tests::support::TempDir tmp;
    REQUIRE(panel->exportFile(tmp.path() / "out.stl"));
    REQUIRE(settle());

    for (const auto& name : names)
        CHECK(name.rfind("Convert", 0) != 0);
    CHECK(panel->GetModelIds().size() == 1);
}

TEST_CASE_METHOD(ViewerFixture, "ModelViewerPanel: imports in the mesh precision setting", "[integration][ui][viewer][settings]")
{
    auto& settings = platform::settings::SettingsRegistry::getInstance();
    settings.set(ui::framework::occt::kMeshPrecisionSetting, "double");
    REQUIRE(panel->loadFile(kCube));
    REQUIRE(settle());
    REQUIRE(panel->Scene().size() == 1);
    CHECK(panel->Scene().models()[0].shape.precision() == geometry::occt::Shape::Precision::Double);
}

TEST_CASE_METHOD(ViewerFixture, "ModelViewerPanel: computes the B-Rep on import when set", "[integration][ui][viewer][settings]")
{
    auto& settings = platform::settings::SettingsRegistry::getInstance();
    REQUIRE(panel->loadFile(kCube));
    REQUIRE(settle());
    CHECK(panel->Scene().brep(panel->GetModelIds()[0]) == nullptr); // off by default

    std::size_t asked = 0;
    panel->SetConfirmConvertLoaded([&](ModelViewerPanel::LoadedModelsQuestion, std::size_t models) {
        asked = models;
        return false; // only new imports
    });
    settings.set(ui::framework::occt::kComputeBRepSetting, "1");
    CHECK(asked == 1);
    REQUIRE(panel->loadFile(kCube));
    REQUIRE(settle());
    REQUIRE(panel->Scene().size() == 2);
    CHECK(panel->Scene().brep(panel->GetModelIds()[0]) == nullptr);
    CHECK(panel->Scene().brep(panel->GetModelIds()[1]) != nullptr);
}

TEST_CASE_METHOD(ViewerFixture, "ModelViewerPanel: changing the precision offers to convert loaded models", "[integration][ui][viewer][settings]")
{
    auto& settings = platform::settings::SettingsRegistry::getInstance();
    settings.reset(ui::framework::occt::kMeshPrecisionSetting); // the registry outlives each section's run
    REQUIRE(panel->loadFile(kCube));
    REQUIRE(settle());
    const auto& model = panel->Scene().models()[0];

    std::size_t asked   = 0;
    bool        convert = false;
    panel->SetConfirmConvertLoaded([&](ModelViewerPanel::LoadedModelsQuestion question, std::size_t models) {
        CHECK(question == ModelViewerPanel::LoadedModelsQuestion::Precision);
        asked = models;
        return convert;
    });

    SECTION("kept as is")
    {
        settings.set(ui::framework::occt::kMeshPrecisionSetting, "double");
        REQUIRE(settle());
        CHECK(asked == 1);
        CHECK(model.shape.precision() == geometry::occt::Shape::Precision::Single);
    }
    SECTION("converted, placement kept")
    {
        panel->setTransform(0, {4.0, 0, 0, 0, 0, 0});
        convert = true;
        settings.set(ui::framework::occt::kMeshPrecisionSetting, "double");
        REQUIRE(settle());
        CHECK(asked == 1);
        CHECK(panel->Scene().models()[0].shape.precision() == geometry::occt::Shape::Precision::Double);
        CHECK(panel->GetTransform(0).moveX == 4.0);

        asked = 0;
        settings.set(ui::framework::occt::kMeshPrecisionSetting, "double"); // unchanged: nothing asked
        CHECK(asked == 0);
    }
}

TEST_CASE_METHOD(ViewerFixture, "ModelViewerPanel: turning B-Reps on import on offers to convert loaded models", "[integration][ui][viewer][settings]")
{
    auto& settings = platform::settings::SettingsRegistry::getInstance();
    settings.reset(ui::framework::occt::kComputeBRepSetting); // the registry outlives each section's run
    REQUIRE(panel->loadFile(kCube));
    REQUIRE(panel->loadFile(kCube));
    REQUIRE(settle());
    const auto ids = panel->GetModelIds();
    REQUIRE(ids.size() == 2);

    std::size_t asked   = 0;
    bool        convert = false;
    panel->SetConfirmConvertLoaded([&](ModelViewerPanel::LoadedModelsQuestion question, std::size_t models) {
        CHECK(question == ModelViewerPanel::LoadedModelsQuestion::BRep);
        asked = models;
        return convert;
    });

    SECTION("kept as is")
    {
        settings.set(ui::framework::occt::kComputeBRepSetting, "1");
        REQUIRE(settle());
        CHECK(asked == 2);
        CHECK(panel->Scene().brep(ids[0]) == nullptr);
    }
    SECTION("converted; models that have one aren't asked about again")
    {
        convert = true;
        settings.set(ui::framework::occt::kComputeBRepSetting, "1");
        REQUIRE(settle());
        CHECK(asked == 2);
        CHECK(panel->Scene().brep(ids[0]) != nullptr);
        CHECK(panel->Scene().brep(ids[1]) != nullptr);

        asked = 0;
        settings.set(ui::framework::occt::kComputeBRepSetting, "0"); // turning it off asks nothing
        settings.set(ui::framework::occt::kComputeBRepSetting, "1"); // nothing left to convert
        CHECK(asked == 0);
    }
}

namespace
{
    // Two unit cubes side by side (the second moved to x=3), framed in the view.
    class SelectionFixture : public ViewerFixture
    {
      public:
        SelectionFixture()
        {
            panel->loadFile(kCube);
            REQUIRE(settle());
            panel->loadFile(kCube);
            REQUIRE(settle());
            panel->setTransform(1, {3, 0, 0, 0, 0, 0});
            REQUIRE(tests::support::pumpUntil([this] { return panel->PickDataReady(); }));
            panel->FitAll();
            panel->SetOnSelectionChanged([this] { ++selectionChanges; });
            panel->SetOnBackgroundClicked([this] { ++backgroundClicks; });
        }

        // Where the centre of model i's unit cube shows on the canvas.
        wxPoint centreOf(int i) const
        {
            const auto t = panel->GetTransform(i);
            return panel->ProjectToCanvas(gp_Pnt(t.moveX + 0.5, t.moveY + 0.5, t.moveZ + 0.5));
        }

        int selectionChanges = 0;
        int backgroundClicks = 0;
    };

    const wxPoint kCorner(2, 2);
} // namespace

TEST_CASE_METHOD(SelectionFixture, "ModelViewerPanel: picking finds the model under a point", "[integration][ui][viewer][selection]")
{
    CHECK(panel->PickModelAt(centreOf(0)) == 0);
    CHECK(panel->PickModelAt(centreOf(1)) == 1);
    CHECK(panel->PickModelAt(kCorner) == -1);
}

TEST_CASE_METHOD(SelectionFixture, "ModelViewerPanel: clicks select, replace, toggle and clear", "[integration][ui][viewer][selection]")
{
    panel->SimulateClick(centreOf(0), false);
    CHECK(panel->GetSelectedIndices() == std::vector<int>{0});
    CHECK(panel->IsHighlighted(0));
    CHECK_FALSE(panel->IsHighlighted(1));

    panel->SimulateClick(centreOf(1), false);
    CHECK(panel->GetSelectedIndices() == std::vector<int>{1});
    CHECK_FALSE(panel->IsHighlighted(0));
    CHECK(panel->IsHighlighted(1));

    panel->SimulateClick(centreOf(0), true);
    CHECK(panel->GetSelectedIndices() == std::vector<int>{1, 0});
    panel->SimulateClick(centreOf(1), true);
    CHECK(panel->GetSelectedIndices() == std::vector<int>{0});

    panel->SimulateClick(kCorner, true); // toggle on nothing: kept
    CHECK(panel->GetSelectedIndices() == std::vector<int>{0});
    CHECK(backgroundClicks == 0);

    panel->SimulateClick(kCorner, false);
    CHECK(panel->GetSelectedIndices().empty());
    CHECK_FALSE(panel->IsHighlighted(0));
    CHECK(backgroundClicks == 1);
    CHECK(selectionChanges == 5);
}

TEST_CASE_METHOD(SelectionFixture, "ModelViewerPanel: a force is edited, and put elsewhere with a click", "[integration][ui][viewer][loads]")
{
    using application::service::ForceDirection;
    using application::service::LoadTool;
    const wxPoint top   = panel->ProjectToCanvas(gp_Pnt(3.5, 0.5, 1.0)); // of the second cube
    const wxPoint front = panel->ProjectToCanvas(gp_Pnt(3.5, 0.0, 0.5));
    panel->SetLoadTool(LoadTool::Force, ForceDirection::Into, 25.0);
    panel->SimulateClick(top, false);
    panel->SetLoadTool(LoadTool::None, ForceDirection::Into, 25.0);
    int changes = 0;
    panel->SetOnLoadsChanged([&] { ++changes; });
    REQUIRE(panel->GetLoads().size() == 1);
    CHECK(panel->GetLoads()[0].way == ForceDirection::Into);

    panel->EditLoad(panel->GetLoads()[0], ForceDirection::OutOf, 180.0);
    CHECK(changes == 1);
    CHECK(panel->GetLoads()[0].direction.z == Approx(1.0));
    CHECK(panel->GetLoads()[0].newtons == Approx(180.0));

    panel->MoveLoad(panel->GetLoads()[0]);
    panel->SimulateClick(kCorner, false);     // beside every model,
    panel->SimulateClick(centreOf(0), false); // or on another: it waits
    CHECK(changes == 1);
    panel->SimulateClick(front, false);
    CHECK(changes == 2);
    REQUIRE(panel->GetLoads().size() == 1);
    CHECK(panel->GetLoads()[0].direction.y == Approx(-1.0)); // out of the front now
    CHECK(panel->GetLoads()[0].newtons == Approx(180.0));
    CHECK(panel->GetSelectedIndices().empty());

    // Once: clicks select again. So they do if it is given up.
    panel->SimulateClick(front, false);
    CHECK(panel->GetSelectedIndices() == std::vector<int>{1});
    panel->MoveLoad(panel->GetLoads()[0]);
    panel->SetPickTool({});
    panel->SimulateClick(centreOf(0), false);
    CHECK(panel->GetSelectedIndices() == std::vector<int>{0});
    CHECK(changes == 2);
}

TEST_CASE_METHOD(SelectionFixture, "ModelViewerPanel: clicks put forces and holds on models", "[integration][ui][viewer][loads]")
{
    using application::service::ForceDirection;
    using application::service::LoadTool;
    int changes = 0;
    panel->SetOnLoadsChanged([&] { ++changes; });
    const wxPoint top = panel->ProjectToCanvas(gp_Pnt(3.5, 0.5, 1.0)); // of the second cube

    panel->SetLoadTool(LoadTool::Force, ForceDirection::Into, 25.0);
    panel->SimulateClick(top, false);
    CHECK(panel->GetSelectedIndices().empty());
    panel->SimulateClick(kCorner, false); // beside every model
    CHECK(changes == 1);
    panel->SetLoadTool(LoadTool::Hold, ForceDirection::Into, 25.0);
    panel->SimulateClick(panel->ProjectToCanvas(gp_Pnt(3.5, 0.0, 0.5)), false); // its front
    CHECK(changes == 2);

    auto rows = panel->GetLoads();
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].isForce);
    CHECK(rows[0].model == panel->GetModelIds()[1]);
    CHECK(rows[0].newtons == Approx(25.0));
    CHECK(rows[0].direction.z == Approx(-1.0)); // into the top
    CHECK_FALSE(rows[1].isForce);

    // They go where their model goes.
    panel->setTransform(1, {3, 0, 0, 90, 0, 0});
    CHECK(panel->GetLoads()[0].direction.y == Approx(1.0));
    panel->SetLoadNewtons(rows[0], 40.0);
    CHECK(panel->GetLoads()[0].newtons == Approx(40.0));
    CHECK(panel->DuplicateModels({1}, 1) == std::vector<int>{2});
    CHECK(panel->GetLoads().size() == 4);

    // Not undo steps, but back with their model.
    panel->RemoveModels({1, 2});
    REQUIRE(settle());
    CHECK(panel->GetLoads().empty());
    REQUIRE(panel->Undo());
    rows = panel->GetLoads();
    REQUIRE(rows.size() == 4);
    panel->RemoveLoad(rows[0]);
    CHECK(panel->GetLoads().size() == 3);

    // Without the tool, clicks select again.
    panel->SetLoadTool(LoadTool::None, ForceDirection::Down, 0.0);
    panel->SimulateClick(centreOf(0), false);
    CHECK(panel->GetSelectedIndices() == std::vector<int>{0});
}

TEST_CASE_METHOD(SelectionFixture, "ModelViewerPanel: tells where models are clicked, and edits them in one undo step", "[integration][ui][viewer][edit]")
{
    using application::service::ModelId;
    using application::service::SurfacePoint;
    std::vector<std::pair<ModelId, SurfacePoint>> clicks;
    const wxPoint                                 top = panel->ProjectToCanvas(gp_Pnt(3.5, 0.5, 1.0)); // of the second cube
    const auto                                    ids = panel->GetModelIds();

    panel->SetPickTool([&](ModelId id, const SurfacePoint& where) { clicks.emplace_back(id, where); });
    panel->SimulateClick(top, false);
    panel->SimulateClick(kCorner, false); // beside every model
    CHECK(panel->GetSelectedIndices().empty());
    REQUIRE(clicks.size() == 1);
    CHECK(clicks[0].first == ids[1]);
    CHECK(clicks[0].second.at.z == Approx(1.0));
    CHECK(clicks[0].second.normal.z == Approx(1.0));
    panel->ShowPoints({clicks[0].second.at, {0, 0, 0}, {0, 0, 0}}); // twice the same one
    panel->ShowPoints({});

    // One left aside is not there, though it is still shown to be.
    panel->SetAside(ids[1]);
    panel->SimulateClick(top, false);
    CHECK(clicks.size() == 1);
    CHECK(panel->GetModelVisibility() == std::vector<bool>{true, true});
    CHECK(panel->PickModelAt(top) == -1);
    panel->SetAside(std::nullopt);
    CHECK(panel->PickModelAt(top) == 1);

    panel->Edit([&](auto& scene, auto& editor) { return application::tasks::drillTask(scene, editor, ids[1], clicks[0].second, {.diameter = 0.5, .depth = 0.5}); });
    // Close by, behind: the farther it is, the smaller the hole is in the view, and a click is only as precise as a pixel.
    panel->Edit([&](auto& scene, auto& editor) { return application::tasks::solidTask(scene, editor, {}, {-20, 0, 0}); });
    REQUIRE(settle());
    CHECK(panel->GetModelIds().size() == 3);
    panel->SimulateClick(panel->ProjectToCanvas(gp_Pnt(3.5, 0.5, 1.0)), false); // into the hole; the view shows the new one as well
    REQUIRE(clicks.size() == 2);
    CHECK(clicks[1].second.at.z < 0.95); // its wall, seen from the side
    REQUIRE(panel->Undo());
    REQUIRE(panel->Undo());
    REQUIRE(settle());
    CHECK(panel->GetModelIds() == ids);
    CHECK(tests::support::pumpUntil([&] { // clicks land once the background work on its shape is over
        panel->SimulateClick(panel->ProjectToCanvas(gp_Pnt(3.5, 0.5, 1.0)), false);
        return clicks.back().second.at.z > 0.999;
    }));

    panel->SetPickTool(nullptr);
    panel->SimulateClick(panel->ProjectToCanvas(gp_Pnt(3.5, 0.5, 1.0)), false);
    CHECK(panel->GetSelectedIndices() == std::vector<int>{1});
    panel->setTransform(1, {3, 0, 0, 0, 0, 0});
    const auto before = *panel->GetBounds({1});
    panel->MirrorModels(1, 0);
    REQUIRE(settle());
    CHECK(panel->GetBounds({1})->min.x == Approx(before.min.x).margin(1e-5));
    CHECK(panel->CanUndo());
}

TEST_CASE_METHOD(SelectionFixture, "ModelViewerPanel: draws how strained models are, for as long as asked", "[integration][ui][viewer][loads]")
{
    using application::service::ForceDirection;
    using application::service::LoadTool;
    std::vector<application::tasks::StrainReport> reports;
    const auto                                    worked = [&](std::size_t count) {
        return tests::support::pumpUntil([&, count] {
            tests::support::pumpTimers(); // it waits a little for more changes
            return reports.size() >= count && panel->tasks().idle();
        });
    };
    panel->ShowStrain(false, [&](const application::tasks::StrainReport& report) { reports.push_back(report); });
    tests::support::pumpEvents();
    CHECK(panel->tasks().idle()); // nothing to bear yet
    CHECK_FALSE(panel->IsStrainDrawn(0));

    panel->SetLoadTool(LoadTool::Force, ForceDirection::Down, 25.0);
    panel->SimulateClick(panel->ProjectToCanvas(gp_Pnt(0.5, 0.5, 1.0)), false);
    REQUIRE(worked(1));
    CHECK(panel->IsStrainDrawn(0));
    CHECK_FALSE(panel->IsStrainDrawn(1));
    CHECK(reports[0].model == panel->GetModelIds()[0]);
    CHECK(reports[0].worst > 0.0);

    // Twice the force, twice the strain; and it can be selected and hidden meanwhile.
    panel->SetLoadNewtons(panel->GetLoads()[0], 50.0);
    panel->SelectOnly(0);
    CHECK(panel->IsHighlighted(0));
    REQUIRE(worked(2));
    CHECK(reports[1].worst == Approx(2.0 * reports[0].worst).epsilon(1e-3));
    panel->ClearSelection();
    CHECK_FALSE(panel->IsHighlighted(0));
    panel->SetModelVisibility(0, false);
    panel->SetModelVisibility(0, true);

    // On its side, it stands on another face.
    panel->setTransform(0, {0, 0, 0, 0, 90, 0});
    REQUIRE(worked(3));
    panel->ShowStrain(true, [&](const application::tasks::StrainReport& report) { reports.push_back(report); });
    REQUIRE(worked(5)); // both have a weight
    CHECK(panel->IsStrainDrawn(1));
    CHECK(reports.back().worst < 1e-3);

    panel->HideStrain();
    CHECK_FALSE(panel->IsStrainDrawn(0));
    CHECK_FALSE(panel->IsStrainDrawn(1));
}

TEST_CASE_METHOD(SelectionFixture, "ModelViewerPanel: click threshold", "[integration][ui][viewer][selection]")
{
    auto* canvas = tests::support::findDescendant<wxGLCanvas>(panel);
    REQUIRE(canvas != nullptr);
    const wxPoint c0 = centreOf(0);

    // A little jitter is still a click.
    sendMouse(canvas, wxEVT_LEFT_DOWN, c0.x, c0.y);
    sendMouse(canvas, wxEVT_MOTION, c0.x + 2, c0.y + 2);
    sendMouse(canvas, wxEVT_LEFT_UP, c0.x + 2, c0.y + 2);
    CHECK(panel->GetSelectedIndices() == std::vector<int>{0});

    // Further is an orbit: the selection stays.
    panel->ClearSelection();
    sendMouse(canvas, wxEVT_LEFT_DOWN, c0.x, c0.y);
    sendMouse(canvas, wxEVT_MOTION, c0.x + 10, c0.y);
    sendMouse(canvas, wxEVT_LEFT_UP, c0.x + 10, c0.y);
    CHECK(panel->GetSelectedIndices().empty());
    tests::support::pumpEvents();
    CHECK_FALSE(canvas->HasCapture());
}

TEST_CASE_METHOD(SelectionFixture, "ModelViewerPanel: hidden models can't be picked and leave the selection when hidden", "[integration][ui][viewer][selection]")
{
    const wxPoint c0 = centreOf(0);
    panel->SelectOnly(0);
    panel->SetModelVisibility(0, false);
    CHECK(panel->GetSelectedIndices().empty());
    CHECK(panel->PickModelAt(c0) == -1);
}

TEST_CASE_METHOD(SelectionFixture, "ModelViewerPanel: hidden models can be selected, and stay hidden", "[integration][ui][viewer][selection]")
{
    panel->SetModelVisibility(0, false);
    panel->SelectOnly(0);
    CHECK(panel->GetSelectedIndices() == std::vector<int>{0});
    panel->ToggleSelected(1);
    CHECK(panel->GetSelectedIndices() == std::vector<int>{0, 1});
    panel->Select({1, 0});
    CHECK(panel->GetSelectedIndices() == std::vector<int>{1, 0});
    CHECK(panel->GetModelVisibility() == std::vector<bool>{false, true});

    panel->SetModelVisibility(0, true); // shown again: still selected, highlighted
    CHECK(panel->GetSelectedIndices() == std::vector<int>{1, 0});
    CHECK(panel->IsHighlighted(0));
}

TEST_CASE_METHOD(SelectionFixture, "ModelViewerPanel: the cutting plane is dragged by its arrow", "[integration][ui][viewer][cut]")
{
    using application::service::Box3;
    using application::service::CutPlacement;
    using application::service::Vec3;
    std::vector<Vec3> dragged;
    panel->SetOnCutPlaneDragged([&](const Vec3& through) { dragged.push_back(through); });
    const auto box = panel->GetBounds({0, 1});
    REQUIRE(box);
    CHECK(box->min.x == Approx(0.0).margin(1e-6));
    CHECK(box->max.x == Approx(4.0));
    CHECK_FALSE(panel->GetBounds({}));

    const auto at        = [&](double x) { return panel->ProjectToCanvas(gp_Pnt(x, 0.5, 0.5)); };
    auto       placement = CutPlacement::across(*box);
    CHECK_FALSE(panel->SimulateCutDrag(at(2.0), at(2.5))); // not there yet
    panel->ShowCutPlane(placement, *box);
    CHECK(panel->IsCutPlaneShown());
    REQUIRE(panel->SimulateCutDrag(at(2.0), at(2.5)));
    REQUIRE(dragged.size() == 1);
    CHECK(dragged[0].x == Approx(2.5).margin(0.03));
    CHECK(dragged[0].y == Approx(0.5)); // along the arrow only
    // Taken by its tip, it moves as far as the mouse does.
    REQUIRE(panel->SimulateCutDrag(at(2.4), at(2.1)));
    CHECK(dragged[1].x == Approx(1.7).margin(0.05));

    // Beside it, a press is for the models; a click through the plane picks them.
    CHECK_FALSE(panel->SimulateCutDrag(kCorner, at(2.5)));
    CHECK(panel->PickModelAt(centreOf(1)) == 1);

    CHECK(panel->ModelsAcross(placement.plane(*box), {0, 1}).empty()); // between the cubes
    placement.position = 3.5;
    CHECK(panel->ModelsAcross(placement.plane(*box), {0, 1}) == std::vector<int>{1});
    panel->setTransform(0, {3, 0, 0, 0, 0, 0}); // where a model is counts, not where it was made
    CHECK(panel->ModelsAcross(placement.plane(*box), {0, 1}) == std::vector<int>{0, 1});

    panel->HideCutPlane();
    CHECK_FALSE(panel->IsCutPlaneShown());
    CHECK_FALSE(panel->SimulateCutDrag(at(2.0), at(2.5)));
}

TEST_CASE_METHOD(SelectionFixture, "ModelViewerPanel: painting models, and undoing it", "[integration][ui][viewer][paint]")
{
    using application::service::PaintReach;
    constexpr auto kRed    = application::service::kPaintColours[3];
    constexpr auto kBlue   = application::service::kPaintColours[7];
    const auto     counts  = [this](int model) { return panel->GetPaint(model) ? panel->GetPaint(model)->counts() : std::vector<std::size_t>{}; };
    const auto     on      = [this](double x, double y) { return panel->ProjectToCanvas(gp_Pnt(x, y, 1.0)); };
    const auto     painted = [&](int model) { const auto each = counts(model); return std::accumulate(each.begin() + (each.empty() ? 0 : 1), each.end(), std::size_t{0}); };
    REQUIRE(tests::support::pumpUntil([this] { return panel->PickDataReady(); }));

    // A stroke along the top of the second cube: round ends, one undo step.
    panel->SetPaintTool(application::service::PaintTool{PaintReach::Brush, kRed, 0.2});
    REQUIRE(panel->SimulateStroke({on(3.3, 0.5), on(3.7, 0.5)}));
    REQUIRE(settle());
    CHECK(counts(0).empty());
    CHECK(painted(1) > 20);
    CHECK(panel->GetPaint(1)->colours() == std::vector{kRed});
    CHECK(panel->GetSelectedIndices().empty()); // the left button paints now

    // Beside the models it does nothing, nor does the same stroke again.
    CHECK_FALSE(panel->SimulateStroke({wxPoint(1, 1), wxPoint(5, 5)}));
    const auto before = counts(1);

    // A click on a face, then on a whole model.
    panel->SetPaintTool(application::service::PaintTool{PaintReach::Face, kBlue, 0.2});
    panel->SimulateClick(on(0.5, 0.5), false);
    REQUIRE(settle());
    CHECK(counts(0) == std::vector<std::size_t>{10, 2});
    panel->SetPaintTool(application::service::PaintTool{PaintReach::Model, kBlue, 0.2});
    panel->SimulateClick(on(3.5, 0.5), false);
    REQUIRE(settle());
    CHECK(painted(1) == panel->GetPaint(1)->size());

    REQUIRE(panel->Undo());
    CHECK(counts(1) == before);
    REQUIRE(panel->Undo());
    CHECK(counts(0).empty());
    REQUIRE(panel->Undo());
    CHECK(counts(1).empty());
    REQUIRE(panel->Redo());
    CHECK(counts(1) == before);

    // Copies have it too; clearing takes it off both at once.
    REQUIRE(panel->DuplicateModels({1}, 1) == std::vector<int>{2});
    REQUIRE(settle());
    CHECK(counts(2) == before);
    panel->ClearPaint(application::service::SceneService::kAllModels);
    REQUIRE(settle());
    CHECK(counts(1).empty());
    CHECK(counts(2).empty());
    REQUIRE(panel->Undo());
    CHECK(counts(1) == before);
    CHECK(counts(2) == before);

    // Put away, clicks select again.
    panel->SetPaintTool(std::nullopt);
    panel->SimulateClick(on(0.5, 0.5), false);
    CHECK(panel->GetSelectedIndices() == std::vector<int>{0});
}

TEST_CASE_METHOD(SelectionFixture, "ModelViewerPanel: scaling models, and undoing it", "[integration][ui][viewer][scale]")
{
    using application::service::SceneService;
    const auto checkSize = [this](int target, double x, double y, double z, double percent) {
        CAPTURE(target);
        const auto size = panel->GetSize(target);
        REQUIRE(size.has_value());
        CHECK(size->millimeters[0] == Approx(x));
        CHECK(size->millimeters[1] == Approx(y));
        CHECK(size->millimeters[2] == Approx(z));
        CHECK(size->percent == Approx(percent));
    };
    checkSize(SceneService::kAllModels, 4, 1, 1, 100);
    CHECK_FALSE(panel->GetSize(7).has_value());
    CHECK_FALSE(panel->GetSize(ModelViewerPanel::kSelectionTarget).has_value());

    // A force on the top of the second cube follows it.
    panel->SetLoadTool(application::service::LoadTool::Force, application::service::ForceDirection::Down, 25.0);
    panel->SimulateClick(panel->ProjectToCanvas(gp_Pnt(3.5, 0.5, 1.0)), false);
    REQUIRE(panel->GetLoads().size() == 1);
    const auto forceHeight = [this] { return panel->SnapshotModels().loads.of(panel->GetModelIds()[1]).forces.at(0).at.z; };
    CHECK(forceHeight() == Approx(1.0));

    panel->ScaleModels(1, {2, 2, 4});
    REQUIRE(settle());
    checkSize(1, 2, 2, 4, 100 * std::cbrt(16.0));
    checkSize(0, 1, 1, 1, 100);
    CHECK(panel->GetTransform(1).moveX == Approx(2.5)); // it grew around its middle
    CHECK(panel->GetLoads().size() == 1);
    CHECK(forceHeight() == Approx(4.0));

    // Clicks find it at its new size.
    REQUIRE(tests::support::pumpUntil([this] { return panel->PickDataReady(); }));
    panel->FitAll();
    CHECK(panel->PickModelAt(panel->ProjectToCanvas(gp_Pnt(3.5, 0.5, 3.9))) == 1);

    REQUIRE(panel->Undo());
    checkSize(1, 1, 1, 1, 100);
    CHECK(panel->GetTransform(1).moveX == Approx(3.0));
    CHECK(forceHeight() == Approx(1.0));
    REQUIRE(panel->Redo());
    checkSize(1, 2, 2, 4, 100 * std::cbrt(16.0));
    CHECK(forceHeight() == Approx(4.0));

    // Copies are as large.
    REQUIRE(panel->DuplicateModels({1}, 1) == std::vector<int>{2});
    checkSize(2, 2, 2, 4, 100 * std::cbrt(16.0));

    // Several at once, and out of reach.
    panel->Select({0, 1});
    panel->ScaleModels(ModelViewerPanel::kSelectionTarget, {0.5, 0.5, 0.5});
    REQUIRE(settle());
    checkSize(0, 0.5, 0.5, 0.5, 50);
    panel->ScaleModels(12, {2, 2, 2});
    CHECK(panel->tasks().idle());
}

TEST_CASE_METHOD(SelectionFixture, "ModelViewerPanel: DuplicateModels adds copies in place", "[integration][ui][viewer]")
{
    panel->SetModelVisibility(0, false);
    const auto added = panel->DuplicateModels({1, 0}, 2);
    CHECK(added == std::vector<int>{2, 3, 4, 5});
    CHECK(panel->GetModelNames() == std::vector<wxString>{"cube.stl", "cube.stl (2)", "cube.stl (3)", "cube.stl (4)",
                                                          "cube.stl (5)", "cube.stl (6)"});
    // Copies of model 1 (moved to x = 3) then of model 0, twice; hidden copies of the hidden one.
    CHECK(panel->GetTransform(2).moveX == 3);
    CHECK(panel->GetTransform(3).moveX == 0);
    CHECK(panel->GetTransform(4).moveX == 3);
    CHECK(panel->GetModelVisibility() == std::vector<bool>{false, true, true, false, true, false});

    CHECK(panel->DuplicateModels({}, 3).empty());
    CHECK(panel->DuplicateModels({0}, 0).empty());
    CHECK(panel->DuplicateModels({9}, 1).empty()); // no such model
    CHECK(panel->GetModelNames().size() == 6);
}

TEST_CASE_METHOD(SelectionFixture, "ModelViewerPanel: Select picks several models at once, skipping unknown ones", "[integration][ui][viewer][selection]")
{
    int changes = 0;
    panel->SetOnSelectionChanged([&] { ++changes; });
    panel->Select({1, 0});
    CHECK(panel->GetSelectedIndices() == std::vector<int>{1, 0});
    CHECK(panel->IsHighlighted(0));
    CHECK(panel->IsHighlighted(1));
    CHECK(changes == 1);

    changes = 0;
    panel->Select({7}); // no such model
    CHECK(panel->GetSelectedIndices().empty());
    CHECK(changes == 1);
}

TEST_CASE_METHOD(SelectionFixture, "ModelViewerPanel: removed models leave the selection", "[integration][ui][viewer][selection]")
{
    panel->SelectOnly(0);
    panel->ToggleSelected(1);
    panel->RemoveModel(0);
    REQUIRE(settle());
    CHECK(panel->GetSelectedIndices() == std::vector<int>{0}); // the former model 1
    CHECK(panel->IsHighlighted(0));
}

TEST_CASE_METHOD(SelectionFixture, "ModelViewerPanel: highlight survives a re-display", "[integration][ui][viewer][selection]")
{
    panel->SelectOnly(0);
    panel->FocusModel(1); // erases and re-displays every model

    auto& settings = platform::settings::SettingsRegistry::getInstance();
    settings.reset(ui::framework::occt::kMeshPrecisionSetting);
    panel->SetConfirmConvertLoaded([](ModelViewerPanel::LoadedModelsQuestion, std::size_t) { return true; });
    settings.set(ui::framework::occt::kMeshPrecisionSetting, "double"); // swaps each presentation's shape
    REQUIRE(settle());
    settings.reset(ui::framework::occt::kMeshPrecisionSetting);
    REQUIRE(settle());

    CHECK(panel->IsHighlighted(0));
    CHECK_FALSE(panel->IsHighlighted(1));
}

TEST_CASE_METHOD(SelectionFixture, "ModelViewerPanel: gizmo hit wins over model pick", "[integration][ui][viewer][selection]")
{
    // Put model 1 right behind the middle of the gizmo's X arrow on model 0.
    const wxPoint origin   = panel->ProjectToCanvas(gp_Pnt(0, 0, 0));
    const wxPoint unitX    = panel->ProjectToCanvas(gp_Pnt(1, 0, 0));
    const double  pxPerMm  = std::hypot(unitX.x - origin.x, unitX.y - origin.y);
    const double  onArrowX = 40.0 / pxPerMm; // the arrow is 80 px long
    panel->setTransform(1, {onArrowX - 0.5, -0.5, -0.5, 0, 0, 0});
    const wxPoint target = panel->ProjectToCanvas(gp_Pnt(onArrowX, 0, 0));
    REQUIRE(panel->PickModelAt(target) == 1);

    panel->SelectOnly(0);
    panel->SetGizmoState(0, ModelViewerPanel::GizmoTool::Move);
    panel->SimulateClick(target, false);

    CHECK(panel->GetSelectedIndices() == std::vector<int>{0});
    CHECK(backgroundClicks == 0);
}

namespace
{
    constexpr int kGroup = ModelViewerPanel::kSelectionTarget;

    void requireMove(const ModelViewerPanel::TransformValues& t, double x, double y, double z)
    {
        CHECK_THAT(t.moveX, Catch::Matchers::WithinAbs(x, 1e-6));
        CHECK_THAT(t.moveY, Catch::Matchers::WithinAbs(y, 1e-6));
        CHECK_THAT(t.moveZ, Catch::Matchers::WithinAbs(z, 1e-6));
    }

    void requireSamePlacement(const ModelViewerPanel::TransformValues& actual, const ModelViewerPanel::TransformValues& expected)
    {
        for (const gp_Pnt& p : {gp_Pnt(0, 0, 0), gp_Pnt(1, 0, 0), gp_Pnt(0, 1, 0), gp_Pnt(0, 0, 1)})
        {
            const gp_Pnt a = p.Transformed(geometry::occt::toTrsf(actual));
            const gp_Pnt e = p.Transformed(geometry::occt::toTrsf(expected));
            CHECK(a.Distance(e) < 1e-6);
        }
    }
} // namespace

TEST_CASE_METHOD(SelectionFixture, "ModelViewerPanel: group move", "[integration][ui][viewer][selection]")
{
    panel->SelectOnly(0);
    panel->ToggleSelected(1);
    panel->setTransform(kGroup, {10, 0, 0, 0, 0, 0});
    REQUIRE(settle());
    requireMove(panel->GetTransform(0), 10, 0, 0);
    requireMove(panel->GetTransform(1), 13, 0, 0);
    CHECK(panel->GetTransform(kGroup) == ModelViewerPanel::TransformValues{10, 0, 0, 0, 0, 0});
}

TEST_CASE_METHOD(SelectionFixture, "ModelViewerPanel: group rotate around the shared centre", "[integration][ui][viewer][selection]")
{
    // Boxes [0,1]^3 and [3,4]x[0,1]^2: centre (2, 0.5, 0.5).
    panel->SelectOnly(0);
    panel->ToggleSelected(1);
    panel->setTransform(kGroup, {0, 0, 0, 0, 0, 180});
    REQUIRE(settle());
    requireMove(panel->GetTransform(0), 4, 1, 0);
    requireMove(panel->GetTransform(1), 1, 1, 0);
}

TEST_CASE_METHOD(SelectionFixture, "ModelViewerPanel: group offsets combine and survive tool switches", "[integration][ui][viewer][selection]")
{
    panel->SelectOnly(0);
    panel->ToggleSelected(1);
    panel->SetGizmoState(kGroup, ModelViewerPanel::GizmoTool::Rotate);
    panel->setTransform(kGroup, {0, 0, 0, 0, 0, 90});
    REQUIRE(settle());
    panel->SetGizmoState(kGroup, ModelViewerPanel::GizmoTool::Move);
    panel->setTransform(kGroup, {5, 0, 0, 0, 0, 90});
    REQUIRE(settle());

    const gp_Pnt                            pivot(2, 0.5, 0.5);
    const ModelViewerPanel::TransformValues offset{5, 0, 0, 0, 0, 90};
    requireSamePlacement(panel->GetTransform(0), geometry::occt::placeInGroup({}, pivot, offset));
    requireSamePlacement(panel->GetTransform(1), geometry::occt::placeInGroup({3, 0, 0, 0, 0, 0}, pivot, offset));
    CHECK(panel->GetTransform(kGroup) == offset);
}

TEST_CASE_METHOD(SelectionFixture, "ModelViewerPanel: a selection change resets the group offset", "[integration][ui][viewer][selection]")
{
    panel->SelectOnly(0);
    panel->ToggleSelected(1);
    panel->setTransform(kGroup, {10, 0, 0, 0, 0, 0});
    REQUIRE(settle());

    panel->ToggleSelected(1);
    panel->ToggleSelected(1);
    CHECK(panel->GetTransform(kGroup) == ModelViewerPanel::TransformValues{});
    requireMove(panel->GetTransform(0), 10, 0, 0); // the models stay where they went

    panel->setTransform(kGroup, {1, 0, 0, 0, 0, 0}); // from the new starting point
    REQUIRE(settle());
    requireMove(panel->GetTransform(0), 11, 0, 0);
}

TEST_CASE_METHOD(SelectionFixture, "ModelViewerPanel: a group move on a busy model is queued", "[integration][ui][viewer][selection][tasks]")
{
    panel->SelectOnly(0);
    panel->ToggleSelected(1);
    const auto holder = hold(panel->GetModelIds()[1]);

    panel->setTransform(kGroup, {10, 0, 0, 0, 0, 0});
    tests::support::pumpEvents();
    requireMove(panel->GetTransform(1), 3, 0, 0);

    panel->tasks().cancel(holder);
    REQUIRE(settle());
    requireMove(panel->GetTransform(0), 10, 0, 0);
    requireMove(panel->GetTransform(1), 13, 0, 0);
}

TEST_CASE_METHOD(SelectionFixture, "ModelViewerPanel: dragging the group gizmo", "[integration][ui][viewer][selection]")
{
    panel->SelectOnly(0);
    panel->ToggleSelected(1);
    panel->SetGizmoState(kGroup, ModelViewerPanel::GizmoTool::Move);

    panel->SimulateGizmoDrag(kGroup, ModelViewerPanel::TransformValues{3, 0, 0, 0, 0, 0});
    panel->SimulateGizmoRelease();
    REQUIRE(settle());
    requireMove(panel->GetTransform(0), 3, 0, 0);
    requireMove(panel->GetTransform(1), 6, 0, 0);
    CHECK(panel->GetTransform(kGroup) == ModelViewerPanel::TransformValues{3, 0, 0, 0, 0, 0});
}

TEST_CASE_METHOD(SelectionFixture, "ModelViewerPanel: the group target needs two selected models", "[integration][ui][viewer][selection]")
{
    panel->SelectOnly(0);
    panel->setTransform(kGroup, {10, 0, 0, 0, 0, 0});
    REQUIRE(settle());
    requireMove(panel->GetTransform(0), 0, 0, 0);
    CHECK(panel->GetTransform(kGroup) == ModelViewerPanel::TransformValues{});
    panel->SetGizmoState(kGroup, ModelViewerPanel::GizmoTool::Move); // nothing to show; harmless
}

TEST_CASE_METHOD(SelectionFixture, "ModelViewerPanel: a new group starts from moves still queued", "[integration][ui][viewer][selection][tasks]")
{
    panel->SelectOnly(0);
    panel->ToggleSelected(1);
    const auto holder = hold(panel->GetModelIds()[1]);
    panel->setTransform(kGroup, {10, 0, 0, 0, 0, 0}); // model 1's move waits

    panel->ToggleSelected(1); // a new selection: a new starting point
    panel->ToggleSelected(1);
    panel->setTransform(kGroup, {0, 5, 0, 0, 0, 0});

    panel->tasks().cancel(holder);
    REQUIRE(settle());
    requireMove(panel->GetTransform(0), 10, 5, 0);
    requireMove(panel->GetTransform(1), 13, 5, 0); // the first move isn't undone
}

TEST_CASE_METHOD(SelectionFixture, "ModelViewerPanel: pressing next to the gizmo leaves no hover highlight", "[integration][ui][viewer][selection]")
{
    auto*         canvas = tests::support::findDescendant<wxGLCanvas>(panel);
    const wxPoint c1     = centreOf(1);
    REQUIRE(panel->PickModelAt(c1) == 1); // model 1 is pickable from now on
    panel->SetGizmoState(0, ModelViewerPanel::GizmoTool::Move);

    sendMouse(canvas, wxEVT_LEFT_DOWN, c1.x, c1.y); // misses the gizmo: an orbit starts
    CHECK_FALSE(panel->HasHoverHighlight());
    sendMouse(canvas, wxEVT_LEFT_UP, c1.x, c1.y);
}

TEST_CASE_METHOD(SelectionFixture, "ModelViewerPanel: the model in front is picked", "[integration][ui][viewer][selection]")
{
    // The view looks along -(1,-1,1): move model 1 straight behind model 0, then in front.
    panel->setTransform(1, {-3, 3, -3, 0, 0, 0});
    REQUIRE(settle());
    CHECK(panel->PickModelAt(centreOf(0)) == 0);
    panel->setTransform(1, {3, -3, 3, 0, 0, 0});
    REQUIRE(settle());
    CHECK(panel->PickModelAt(centreOf(0)) == 1);
}

TEST_CASE_METHOD(SelectionFixture, "ModelViewerPanel: click data is rebuilt for a new mesh", "[integration][ui][viewer][selection][settings]")
{
    auto& settings = platform::settings::SettingsRegistry::getInstance();
    settings.reset(ui::framework::occt::kMeshPrecisionSetting);
    panel->SetConfirmConvertLoaded([](ModelViewerPanel::LoadedModelsQuestion, std::size_t) { return true; });
    settings.set(ui::framework::occt::kMeshPrecisionSetting, "double");
    REQUIRE(settle());
    REQUIRE(tests::support::pumpUntil([this] { return panel->PickDataReady(); }));
    settings.reset(ui::framework::occt::kMeshPrecisionSetting);
    REQUIRE(settle());
    REQUIRE(tests::support::pumpUntil([this] { return panel->PickDataReady(); }));

    CHECK(panel->PickModelAt(centreOf(0)) == 0);
    CHECK(panel->PickModelAt(centreOf(1)) == 1);
}

TEST_CASE_METHOD(SelectionFixture, "ModelViewerPanel: models are picked again after hiding, showing and focusing", "[integration][ui][viewer][selection]")
{
    REQUIRE(panel->PickModelAt(centreOf(0)) == 0);
    panel->SetModelVisibility(0, false);
    panel->SetModelVisibility(0, true);
    CHECK(panel->PickModelAt(centreOf(0)) == 0);
    panel->FocusModel(1);
    panel->FitAll();
    CHECK(panel->PickModelAt(centreOf(0)) == 0);
    CHECK(panel->PickModelAt(centreOf(1)) == 1);
}

TEST_CASE_METHOD(SelectionFixture, "ModelViewerPanel: a release far from the press is not a click", "[integration][ui][viewer][selection]")
{
    auto*         canvas = tests::support::findDescendant<wxGLCanvas>(panel);
    const wxPoint c0     = centreOf(0);
    // A fast flick: no motion event between press and release.
    sendMouse(canvas, wxEVT_LEFT_DOWN, c0.x - 20, c0.y);
    sendMouse(canvas, wxEVT_LEFT_UP, c0.x, c0.y);
    CHECK(panel->GetSelectedIndices().empty());
}

TEST_CASE_METHOD(SelectionFixture, "ModelViewerPanel: on a removal listeners hear of the new models before the new selection", "[integration][ui][viewer][selection]")
{
    panel->SelectOnly(0);
    std::vector<std::string> heard;
    std::size_t              modelsWhenSelectionChanged = 0;
    panel->SetOnModelStateChanged([&](bool) { heard.emplace_back("models"); });
    panel->SetOnSelectionChanged([&] {
        heard.emplace_back("selection");
        modelsWhenSelectionChanged = panel->GetModelNames().size();
    });
    panel->RemoveModel(0);
    REQUIRE(settle());
    CHECK(heard == std::vector<std::string>{"models", "selection"});
    CHECK(modelsWhenSelectionChanged == 1);
}

TEST_CASE_METHOD(ViewerFixture, "ModelViewerPanel: undo and redo imports, moves and removals", "[integration][ui][viewer][history]")
{
    CHECK_FALSE(panel->CanUndo());
    CHECK_FALSE(panel->CanRedo());
    panel->loadFile(kCube);
    REQUIRE(settle());
    panel->loadFile(kCube);
    REQUIRE(settle());
    const auto ids = panel->GetModelIds();
    panel->setTransform(1, {5, 0, 0, 0, 0, 0});
    panel->SetModelVisibility(1, false); // not an edit
    panel->RemoveModel(0);
    REQUIRE(settle());
    REQUIRE(panel->GetModelNames() == std::vector<wxString>{"cube.stl (2)"});

    REQUIRE(panel->Undo()); // the removal: back where it was, as it was
    CHECK(panel->GetModelNames() == std::vector<wxString>{"cube.stl", "cube.stl (2)"});
    CHECK(panel->GetModelIds() == ids);
    CHECK(panel->GetModelVisibility() == std::vector<bool>{true, false});
    CHECK(panel->GetTransform(1).moveX == 5.0);
    REQUIRE(panel->Undo()); // the move
    CHECK(panel->GetTransform(1).moveX == 0.0);
    REQUIRE(panel->Undo()); // the second import
    CHECK(panel->GetModelNames() == std::vector<wxString>{"cube.stl"});
    REQUIRE(panel->Undo()); // the first
    CHECK_FALSE(panel->hasModel());
    CHECK_FALSE(panel->CanUndo());
    CHECK_FALSE(panel->Undo());

    for (int step = 0; step < 4; ++step)
        REQUIRE(panel->Redo());
    CHECK_FALSE(panel->CanRedo());
    CHECK(panel->GetModelNames() == std::vector<wxString>{"cube.stl (2)"});
    CHECK(panel->GetModelIds() == std::vector<application::service::ModelId>{ids[1]});
    CHECK(panel->GetTransform(0).moveX == 5.0);
    CHECK(panel->GetModelVisibility() == std::vector<bool>{false});

    // The models put back are real: they export.
    tests::support::TempDir tmp;
    REQUIRE(panel->Undo());
    REQUIRE(panel->exportFile(tmp.path() / "out.stl"));
    REQUIRE(settle());
    CHECK(std::filesystem::exists(tmp.path() / "out.stl"));
}

TEST_CASE_METHOD(ViewerFixture, "ModelViewerPanel: a burst of field edits and a gizmo drag are one step each", "[integration][ui][viewer][history]")
{
    panel->loadFile(kCube);
    REQUIRE(settle());

    panel->setTransform(0, {1, 0, 0, 0, 0, 0});
    panel->setTransform(0, {2, 0, 0, 0, 0, 0});
    panel->setTransform(0, {3, 0, 0, 0, 0, 0});
    panel->setTransform(0, {3, 0, 0, 0, 0, 0}); // no change: no step
    REQUIRE(panel->Undo());
    CHECK(panel->GetTransform(0).moveX == 0.0);
    REQUIRE(panel->CanRedo());

    panel->SimulateGizmoDrag(0, {4, 0, 0, 0, 0, 0});
    CHECK_FALSE(panel->CanUndo()); // not mid-drag
    panel->SimulateGizmoDrag(0, {6, 0, 0, 0, 0, 0});
    panel->SimulateGizmoRelease();
    CHECK_FALSE(panel->CanRedo()); // the drag replaced it
    CHECK(panel->GetTransform(0).moveX == 6.0);

    REQUIRE(panel->Undo());
    CHECK(panel->GetTransform(0).moveX == 0.0);
    REQUIRE(panel->Redo());
    CHECK(panel->GetTransform(0).moveX == 6.0);
}

TEST_CASE_METHOD(ViewerFixture, "ModelViewerPanel: no undo while a task still changes a model", "[integration][ui][viewer][history][tasks]")
{
    panel->loadFile(kCube);
    REQUIRE(settle());

    const auto holder = hold(panel->GetModelIds().front());
    CHECK_FALSE(panel->CanUndo());
    CHECK_FALSE(panel->Undo());
    CHECK(panel->hasModel());

    panel->tasks().cancel(holder);
    REQUIRE(settle());
    CHECK(panel->CanUndo());
}

TEST_CASE_METHOD(SelectionFixture, "ModelViewerPanel: undo a duplication, a group move and clearing the scene", "[integration][ui][viewer][history][selection]")
{
    REQUIRE(panel->DuplicateModels({0, 1}, 2).size() == 4);
    REQUIRE(panel->Undo()); // every copy at once
    CHECK(panel->GetModelNames() == std::vector<wxString>{"cube.stl", "cube.stl (2)"});

    panel->SelectOnly(0);
    panel->ToggleSelected(1);
    panel->setTransform(kGroup, {10, 0, 0, 0, 0, 0});
    REQUIRE(settle());
    REQUIRE(panel->Undo());
    requireMove(panel->GetTransform(0), 0, 0, 0);
    requireMove(panel->GetTransform(1), 3, 0, 0);
    // The group starts again from where the models are back.
    CHECK(panel->GetTransform(kGroup) == ModelViewerPanel::TransformValues{});
    panel->setTransform(kGroup, {1, 0, 0, 0, 0, 0});
    requireMove(panel->GetTransform(1), 4, 0, 0);

    panel->newFile();
    REQUIRE(settle());
    REQUIRE_FALSE(panel->hasModel());
    REQUIRE(panel->Undo());
    CHECK(panel->GetModelNames() == std::vector<wxString>{"cube.stl", "cube.stl (2)"});
    requireMove(panel->GetTransform(1), 4, 0, 0);
    // Put back models can be picked again.
    REQUIRE(tests::support::pumpUntil([this] { return panel->PickDataReady(); }));
    panel->FitAll();
    CHECK(panel->PickModelAt(centreOf(1)) == 1);
}
