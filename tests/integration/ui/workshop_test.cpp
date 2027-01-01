#include "application/service/workshop.hpp"
#include "geometry/occt/stl_writer.hpp"
#include "geometry/section/mesh.hpp"
#include "platform/settings/settings_registry.hpp"
#include "support/meshes.hpp"
#include "support/temp_dir.hpp"
#include "support/wx_helpers.hpp"
#include "ui/framework/occt/drawing_quality.hpp"
#include "ui/framework/occt/model_viewer_panel.hpp"
#include "ui/framework/occt/workshop_scene.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <gp_Pnt.hxx>
#include <vector>
#include <wx/glcanvas.h>
#include <wx/image.h>
#include <wx/sizer.h>

using application::service::BuildVolume;
using application::service::Support;
using Catch::Approx;
using platform::settings::SettingsRegistry;
using tests::support::makeBox;
using tests::support::pumpUntil;
using ui::framework::occt::DrawingQuality;
using ui::framework::occt::kWorkshopSetting;
using ui::framework::occt::ModelViewerPanel;

namespace
{
    class WorkshopFixture
    {
      public:
        WorkshopFixture()
            : panel(new ModelViewerPanel(frame.get()))
        {
            auto* sizer = new wxBoxSizer(wxVERTICAL);
            sizer->Add(panel, 1, wxEXPAND);
            frame->SetSizer(sizer);
            frame.showAndWait();
            panel->UsePrinter({.width = 200.0, .depth = 200.0, .height = 200.0});
        }

        // Until the workshop that suits the models is there.
        [[nodiscard]] bool settle() const
        {
            const auto isThere = [this] {
                paint();
                panel->FitAll();
                return panel->GetWorkshop() != nullptr && panel->GetWorkshop()->isSettled();
            };
            return pumpUntil([this] { return panel->tasks().idle(); }, std::chrono::seconds(60)) && pumpUntil(isThere, std::chrono::seconds(60));
        }

        // The viewport exists from its first paint on, which no event loop is there to ask for.
        void paint() const
        {
            auto* canvas = tests::support::findDescendant<wxGLCanvas>(panel);
            canvas->Refresh();
            canvas->Update();
        }

        void addBox(double x, double y, double z) const
        {
            const auto file  = folder.path() / "box.stl";
            const auto shape = geometry::section::toShape(makeBox({0, 0, 0}, {x, y, z}));
            REQUIRE(geometry::occt::writeSTL({{.shape = &shape, .transform = {}}}, file));
            REQUIRE(panel->loadFile(file));
            REQUIRE(settle());
        }

        [[nodiscard]] Support support() const
        {
            REQUIRE(panel->GetWorkshop()->workshop() != nullptr);
            return panel->GetWorkshop()->workshop()->plan.support;
        }

        void drag(int x, int y) const
        {
            auto*      canvas = tests::support::findDescendant<wxGLCanvas>(panel);
            const auto send   = [canvas](wxEventType type, const wxPoint& at, bool isDown) {
                wxMouseEvent event(type);
                event.SetEventObject(canvas);
                event.SetPosition(at);
                event.SetLeftDown(isDown);
                canvas->ProcessWindowEvent(event);
            };
            const wxPoint corner(20, 20); // on nothing that can be dragged
            send(wxEVT_LEFT_DOWN, corner, true);
            send(wxEVT_MOTION, corner + wxPoint(x / 2, y / 2), true);
            send(wxEVT_MOTION, corner + wxPoint(x, y), true);
            send(wxEVT_LEFT_UP, corner + wxPoint(x, y), false);
        }

        tests::support::TempDir       folder;
        tests::support::ScopedFrame<> frame{nullptr, wxID_ANY, "Workshop test", wxDefaultPosition, wxSize(800, 600)};
        ModelViewerPanel*             panel;
    };

    // How many different colours a picture has: a plain background has few.
    std::size_t coloursOf(const wxImage& picture)
    {
        return picture.CountColours(100'000);
    }
} // namespace

TEST_CASE_METHOD(WorkshopFixture, "Workshop: models stand on what suits their size", "[integration][ui][viewer][workshop]")
{
    REQUIRE(settle());
    CHECK(support() == Support::Plate); // with nothing on it yet

    addBox(50.0, 50.0, 80.0);
    CHECK(support() == Support::Plate);
    CHECK(panel->GetWorkshop()->seat().x == Approx(25.0));
    CHECK(panel->GetWorkshop()->seat().z == Approx(0.0));

    panel->setTransform(0, {.moveX = 30.0, .moveZ = 12.0});
    REQUIRE(settle());
    CHECK(panel->GetWorkshop()->seat().x == Approx(25.0)); // moved on the plate, which stays
    CHECK(panel->GetWorkshop()->seat().z == Approx(12.0)); // and is right under it

    addBox(400.0, 300.0, 100.0);
    CHECK(support() == Support::Desk);
    addBox(200.0, 200.0, 1000.0);
    CHECK(support() == Support::Pedestal);
    addBox(3000.0, 200.0, 1000.0);
    CHECK(support() == Support::Floor);
    panel->SetModelVisibility(3, false); // only what is shown counts
    REQUIRE(settle());
    CHECK(support() == Support::Pedestal);

    panel->SetModelVisibility(2, false);
    panel->SetModelVisibility(1, false);
    panel->UsePrinter({.width = 40.0, .depth = 40.0, .height = 40.0});
    REQUIRE(settle());
    CHECK(support() == Support::Desk); // the first box does not fit that printer
}

TEST_CASE_METHOD(WorkshopFixture, "Workshop: it is shown, or not, as the setting says", "[integration][ui][viewer][workshop][settings]")
{
    addBox(50.0, 50.0, 80.0);
    const wxSize size(320, 240);
    const auto   around = coloursOf(panel->Capture(size));
    CHECK(around > 2000);

    SettingsRegistry::getInstance().set(kWorkshopSetting, "0");
    CHECK_FALSE(panel->GetWorkshop()->isOn());
    CHECK(panel->GetWorkshop()->workshop() == nullptr);
    panel->FitAll();
    CHECK(coloursOf(panel->Capture(size)) < around / 4);

    SettingsRegistry::getInstance().set(kWorkshopSetting, "1");
    REQUIRE(settle());
    CHECK(support() == Support::Plate);
    CHECK(coloursOf(panel->Capture(size)) > 2000);
}

TEST_CASE_METHOD(WorkshopFixture, "Workshop: the view turns around the models without leaning", "[integration][ui][viewer][workshop]")
{
    addBox(60.0, 40.0, 80.0);
    const gp_Pnt foot(30.0, 20.0, 0.0);
    const gp_Pnt top(30.0, 20.0, 80.0);
    const auto   isUpright = [&] { return std::abs(panel->ProjectToCanvas(foot).x - panel->ProjectToCanvas(top).x) <= 2 && panel->ProjectToCanvas(foot).y > panel->ProjectToCanvas(top).y; };
    CHECK(isUpright());
    for (const auto& [x, y] : std::vector<std::pair<int, int>>{{300, 40}, {-150, -90}, {500, 200}, {-400, -30}})
    {
        const wxPoint before = panel->ProjectToCanvas(gp_Pnt(0.0, 0.0, 0.0));
        drag(x, y);
        CHECK(panel->ProjectToCanvas(gp_Pnt(0.0, 0.0, 0.0)) != before);
        CHECK(isUpright());
    }

    // No further than right above, however far the mouse goes: still not upside down.
    drag(0, 2000);
    drag(0, 2000);
    CHECK(isUpright());
}

TEST_CASE_METHOD(WorkshopFixture, "Workshop: models are found under the mouse, and nothing of the room", "[integration][ui][viewer][workshop][selection]")
{
    addBox(60.0, 40.0, 80.0);
    REQUIRE(pumpUntil([this] { return panel->PickDataReady(); }, std::chrono::seconds(30)));
    CHECK(panel->PickModelAt(panel->ProjectToCanvas(gp_Pnt(30.0, 20.0, 40.0))) == 0);
    CHECK(panel->PickModelAt(wxPoint(5, 5)) == -1);

    panel->SimulateClick(panel->ProjectToCanvas(gp_Pnt(30.0, 20.0, 40.0)), false);
    CHECK(panel->GetSelectedIndices() == std::vector<int>{0});
    panel->SimulateClick(wxPoint(5, 5), false); // the wall
    CHECK(panel->GetSelectedIndices().empty());
}

TEST_CASE("DrawingQuality: gets lower only when drawing stays slow, and if that helps", "[integration][ui][viewer]")
{
    DrawingQuality quality;
    const auto     draw = [&](double milliseconds, std::size_t pictures = DrawingQuality::kSample) {
        bool hasChanged = false;
        for (std::size_t i = 0; i < pictures; ++i)
            hasChanged = quality.drawn(milliseconds) || hasChanged;
        return hasChanged;
    };
    const auto& levels = DrawingQuality::kLevels;

    CHECK(quality.level() == levels[0]);
    CHECK_FALSE(draw(12.0, 100));
    CHECK_FALSE(draw(400.0, 3)); // a few slow pictures: something else was going on
    CHECK_FALSE(draw(12.0, 6));
    CHECK(quality.level() == levels[0]);

    SECTION("it helps")
    {
        CHECK(draw(120.0));
        CHECK(quality.level() == levels[1]);
        CHECK(draw(70.0));
        CHECK(quality.level() == levels[2]);
        CHECK_FALSE(draw(30.0, 100)); // fast enough
        CHECK(quality.level() == levels[2]);
        quality.reset();
        CHECK(quality.level() == levels[0]);
    }
    SECTION("it does not: the models are what takes long")
    {
        CHECK(draw(120.0));
        CHECK(draw(118.0));
        CHECK(quality.level() == levels[0]);
        CHECK_FALSE(draw(120.0, 100));
        CHECK(quality.level() == levels[0]);
    }
    SECTION("never below the last level")
    {
        CHECK(draw(1000.0));
        CHECK(draw(500.0));
        CHECK(draw(250.0));
        CHECK_FALSE(draw(125.0, 100));
        CHECK(quality.level() == levels.back());
    }
}
