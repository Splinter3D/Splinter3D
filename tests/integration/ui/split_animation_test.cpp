#include "application/service/scene_geometry.hpp"
#include "application/tasks/section_tasks.hpp"
#include "geometry/occt/stl_writer.hpp"
#include "geometry/section/mesh.hpp"
#include "platform/settings/settings_registry.hpp"
#include "support/meshes.hpp"
#include "support/temp_dir.hpp"
#include "support/wx_helpers.hpp"
#include "ui/framework/occt/model_viewer_panel.hpp"
#include "ui/widgets/stage_bar/stage_bar.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <gp_Pnt.hxx>
#include <memory>
#include <optional>
#include <vector>
#include <wx/sizer.h>

using application::tasks::SectionLayout;
using application::tasks::SectionOptions;
using application::tasks::SectionReport;
using Catch::Approx;
using tests::support::pumpUntil;
using ui::framework::occt::ModelViewerPanel;
using ui::widgets::StageBar;

namespace
{
    class SplitAnimationFixture
    {
      public:
        SplitAnimationFixture()
            : panel(new ModelViewerPanel(frame.get()))
        {
            platform::settings::SettingsRegistry::getInstance().set("viewer.workshop", "0");
            auto* sizer = new wxBoxSizer(wxVERTICAL);
            sizer->Add(panel, 1, wxEXPAND);
            frame->SetSizer(sizer);
            frame.showAndWait();
            const auto file  = folder.path() / "bar.stl";
            const auto shape = geometry::section::toShape(tests::support::makeBox({0, 0, 0}, {40, 40, 300}));
            REQUIRE(geometry::occt::writeSTL({{.shape = &shape, .transform = {}}}, file));
            REQUIRE(panel->loadFile(file));
            REQUIRE(pumpUntil([this] { return panel->tasks().idle(); }, std::chrono::seconds(30)));
            options.volume = {.width = 120.0, .depth = 120.0, .height = 120.0};
        }

        // Splits it, without the time it takes going by on the screen.
        void split()
        {
            REQUIRE(panel->SplitModels({0}, options, [this](const std::optional<SectionReport>& result) { report = result; }) == 1);
            CHECK(panel->GetSplitStatus().has_value());
            REQUIRE(pumpUntil([this] { return report.has_value(); }, std::chrono::seconds(30)));
            CHECK_FALSE(panel->GetSplitStatus().has_value());
        }

        // Where a part is drawn, whatever the scene says.
        [[nodiscard]] application::service::Vec3 shownAt(int index) const
        {
            const auto box = panel->GetShownBounds(index);
            REQUIRE(box);
            return box->center();
        }

        [[nodiscard]] application::service::Vec3 placeOf(int index) const
        {
            const auto box = panel->GetBounds({index});
            REQUIRE(box);
            return box->center();
        }

        tests::support::TempDir       folder;
        tests::support::ScopedFrame<> frame{nullptr, wxID_ANY, "Split animation test", wxDefaultPosition, wxSize(640, 480)};
        ModelViewerPanel*             panel;
        SectionOptions                options;
        std::optional<SectionReport>  report;
    };
} // namespace

TEST_CASE_METHOD(SplitAnimationFixture, "Split animation: the parts go from where the model was to their plates", "[integration][ui][viewer][animation]")
{
    split();
    REQUIRE(report->models.size() >= 3);
    REQUIRE(report->assembly);
    const auto& parts = report->assembly->parts;
    REQUIRE(panel->AdvanceAnimations(0.0));
    for (int i = 0; i < static_cast<int>(parts.size()); ++i)
    {
        CHECK(length(shownAt(i) - parts[static_cast<std::size_t>(i)].assembled.move) < 1.0);
        CHECK(length(shownAt(i) - placeOf(i)) > 20.0);
    }

    // Somewhere between, higher than both: over the others.
    REQUIRE(panel->AdvanceAnimations(0.95));
    CHECK(length(shownAt(0) - placeOf(0)) > 1.0);
    CHECK(length(shownAt(0) - parts[0].assembled.move) > 1.0);

    int steps = 0;
    while (panel->AdvanceAnimations(0.1) && steps < 100)
        ++steps;
    CHECK(steps < 40);
    for (int i = 0; i < static_cast<int>(parts.size()); ++i)
        CHECK(length(shownAt(i) - placeOf(i)) < 1e-6);
    CHECK_FALSE(panel->AdvanceAnimations(0.1));
}

TEST_CASE_METHOD(SplitAnimationFixture, "Split animation: an edit has the parts where they are to be at once", "[integration][ui][viewer][animation]")
{
    split();
    REQUIRE(panel->AdvanceAnimations(0.5));
    panel->setTransform(0, {.moveX = 500.0});
    for (int i = 0; i < static_cast<int>(report->models.size()); ++i)
        CHECK(length(shownAt(i) - placeOf(i)) < 1e-6);

    panel->Undo();
    panel->Undo(); // the split: what was cut is back where it was, and stays there
    CHECK(panel->GetModelNames().size() == 1);
    while (panel->AdvanceAnimations(0.2))
    {
    }
    CHECK(length(shownAt(0) - application::service::Vec3{20.0, 20.0, 150.0}) < 1.0);
}

TEST_CASE_METHOD(SplitAnimationFixture, "Split animation: parts left in place move apart and back", "[integration][ui][viewer][animation]")
{
    options.layout = SectionLayout::Assembled;
    split();
    const auto last = static_cast<int>(report->models.size()) - 1;
    REQUIRE(panel->AdvanceAnimations(0.0));
    CHECK(length(shownAt(0) - placeOf(0)) < 1e-6);
    REQUIRE(panel->AdvanceAnimations(0.45 + 0.5));
    CHECK(length(shownAt(0) - shownAt(last)) > length(placeOf(0) - placeOf(last)) + 5.0);
    while (panel->AdvanceAnimations(0.2))
    {
    }
    CHECK(length(shownAt(0) - placeOf(0)) < 1e-6);
}

TEST_CASE_METHOD(SplitAnimationFixture, "Split animation: none if the user wants none", "[integration][ui][viewer][animation][settings]")
{
    platform::settings::SettingsRegistry::getInstance().set(ui::framework::occt::kAnimationsSetting, "0");
    split();
    CHECK_FALSE(panel->AdvanceAnimations(0.0));
    CHECK(length(shownAt(0) - placeOf(0)) < 1e-6);
}

TEST_CASE("StageBar: fills smoothly, and never goes back", "[integration][ui][widgets]")
{
    const tests::support::ScopedFrame<> frame{nullptr, wxID_ANY, "Stage bar test"};
    auto*                               bar = new StageBar(frame.get(), {0.5, 0.65, 1.0});
    CHECK(bar->GetShown() == 0.0);
    bar->SetDone(0.4);
    CHECK(bar->GetShown() == 0.0);
    bar->Advance(0.05);
    CHECK(bar->GetShown() > 0.0);
    CHECK(bar->GetShown() < 0.4);
    bar->SetDone(0.1);
    for (int i = 0; i < 100; ++i)
        bar->Advance(0.05);
    CHECK(bar->GetShown() == Approx(0.4));
    bar->SetDone(7.0);
    for (int i = 0; i < 100; ++i)
        bar->Advance(0.05);
    CHECK(bar->GetShown() == Approx(1.0));
    bar->Reset();
    CHECK(bar->GetShown() == 0.0);
}
