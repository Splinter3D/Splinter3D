#include "application/service/assembly_show.hpp"
#include "application/tasks/section_tasks.hpp"
#include "application/tasks/split_history.hpp"
#include "geometry/occt/stl_writer.hpp"
#include "geometry/section/mesh.hpp"
#include "platform/settings/settings_registry.hpp"
#include "support/meshes.hpp"
#include "support/temp_dir.hpp"
#include "support/wx_helpers.hpp"
#include "ui/framework/occt/model_viewer_panel.hpp"
#include "ui/framework/occt/workshop_scene.hpp"
#include "ui/panels/assembly_bar/assembly_bar.hpp"
#include "ui/widgets/timeline/timeline.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstddef>
#include <functional>
#include <gp_Pnt.hxx>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <wx/button.h>
#include <wx/choice.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/tglbtn.h>

using application::service::AssemblyShow;
using application::service::Box3;
using application::service::Vec3;
using application::tasks::SectionOptions;
using application::tasks::SectionReport;
using application::tasks::SplitHistory;
using Catch::Approx;
using tests::support::findDescendant;
using tests::support::findDescendants;
using tests::support::pumpUntil;
using ui::framework::occt::ModelViewerPanel;
using ui::panels::AssemblyBar;
using ui::widgets::Timeline;

namespace
{
    class AssemblyFixture
    {
      public:
        AssemblyFixture()
            : panel(new ModelViewerPanel(frame.get()))
        {
            platform::settings::SettingsRegistry::getInstance().set("viewer.workshop", "0");
            AssemblyBar::Actions actions;
            actions.show   = [this] { return panel->GetAssembly(); };
            actions.change = [this](const std::function<void(AssemblyShow&)>& change) { panel->ChangeAssembly(change); };
            actions.close  = [this] { panel->EndAssembly(); };
            bar            = new AssemblyBar(frame.get(), std::move(actions));
            panel->SetOnAssemblyChanged([this] { bar->Follow(); });
            auto* sizer = new wxBoxSizer(wxVERTICAL);
            sizer->Add(panel, 1, wxEXPAND);
            sizer->Add(bar, 0, wxEXPAND);
            frame->SetSizer(sizer);
            frame.showAndWait();
            options.volume = {.width = 120.0, .depth = 120.0, .height = 120.0};
        }

        ~AssemblyFixture()
        {
            panel->SetOnAssemblyChanged({});
        }

        AssemblyFixture(const AssemblyFixture&)            = delete;
        AssemblyFixture& operator=(const AssemblyFixture&) = delete;
        AssemblyFixture(AssemblyFixture&&)                 = delete;
        AssemblyFixture& operator=(AssemblyFixture&&)      = delete;

        // Loads a bar, and splits it.
        void split()
        {
            const auto file  = folder.path() / "bar.stl";
            const auto shape = geometry::section::toShape(tests::support::makeBox({0, 0, 0}, {40, 40, 300}));
            REQUIRE(geometry::occt::writeSTL({{.shape = &shape, .transform = {}}}, file));
            REQUIRE(panel->loadFile(file));
            REQUIRE(pumpUntil([this] { return panel->tasks().idle(); }, std::chrono::seconds(30)));
            REQUIRE(panel->SplitModels({0}, options, [this](const std::optional<SectionReport>& result) { report = result; }) == 1);
            REQUIRE(pumpUntil([this] { return report.has_value(); }, std::chrono::seconds(30)));
            history.add(*report);
            while (panel->AdvanceAnimations(1.0))
                continue;
        }

        // The same with the movement stopped at its start.
        void play()
        {
            split();
            for (std::size_t i = 0; i < report->models.size(); ++i)
                places.push_back(*panel->GetShownBounds(static_cast<int>(i)));
            REQUIRE(panel->PlayAssembly(history));
            panel->ChangeAssembly([](AssemblyShow& show) {
                show.pause();
                show.seek(0.0);
            });
        }

        // The box around every model as they are drawn.
        [[nodiscard]] Box3 shown() const
        {
            Box3 all;
            for (std::size_t i = 0; i < panel->GetModelIds().size(); ++i)
                all.add(*panel->GetShownBounds(static_cast<int>(i)));
            return all;
        }

        // Whether each part is drawn where it was before.
        [[nodiscard]] bool areBack() const
        {
            for (std::size_t i = 0; i < places.size(); ++i)
                if (length(panel->GetShownBounds(static_cast<int>(i))->center() - places[i].center()) > 0.01)
                    return false;
            return true;
        }

        [[nodiscard]] wxButton* button(std::size_t index) const // previous, play, next, close
        {
            return findDescendants<wxButton>(bar).at(index);
        }

        static void click(wxWindow* control, wxEventType type = wxEVT_BUTTON)
        {
            wxCommandEvent event(type, control->GetId());
            event.SetEventObject(control);
            control->ProcessWindowEvent(event);
        }

        tests::support::ScopedFrame<wxFrame> frame{nullptr, wxID_ANY, "assembly", wxDefaultPosition, wxSize(900, 700)};
        tests::support::TempDir              folder;
        ModelViewerPanel*                    panel = nullptr;
        AssemblyBar*                         bar   = nullptr;
        SectionOptions                       options;
        SplitHistory                         history;
        std::optional<SectionReport>         report;
        std::vector<Box3>                    places;
    };
} // namespace

TEST_CASE_METHOD(AssemblyFixture, "Assembly animation: the parts become the model, and go back to their plates", "[integration][ui][occt][animation]")
{
    play();
    CHECK(areBack());
    const double duration = panel->GetAssembly()->duration();
    REQUIRE(duration > 1.0);

    panel->ChangeAssembly([&](AssemblyShow& show) { show.seek(duration); });
    const Vec3 size = shown().size();
    CHECK(length(size - Vec3{40, 40, 300}) < 1.0); // as the bar was
    CHECK_FALSE(areBack());
    CHECK(panel->GetTransform(0).moveX == Approx(panel->Scene().models()[0].transform.moveX)); // the scene knows nothing of it
    CHECK(panel->CanUndo());

    panel->ChangeAssembly([&](AssemblyShow& show) { show.seek(0.4 * duration); });
    CHECK(shown().size().z > 300.0); // some of it up there, the rest still lying

    panel->EndAssembly();
    CHECK(panel->GetAssembly() == nullptr);
    CHECK_FALSE(areBack()); // on their way
    while (panel->AdvanceAnimations(0.5))
        continue;
    CHECK(areBack());
}

TEST_CASE_METHOD(AssemblyFixture, "Assembly animation: plays by itself, forwards only when it is not held", "[integration][ui][occt][animation]")
{
    split();
    REQUIRE(panel->PlayAssembly(history));
    REQUIRE(panel->GetAssembly()->isPlaying());
    const auto ring = [this] {
        tests::support::pumpTimers();
        return panel->GetAssembly()->time() > 0.1;
    };
    CHECK(pumpUntil(ring, std::chrono::seconds(10)));

    panel->ChangeAssembly([](AssemblyShow& show) { show.pause(); });
    const double held = panel->GetAssembly()->time();
    panel->AdvanceAnimations(1.0);
    CHECK(panel->GetAssembly()->time() == held);
    panel->ChangeAssembly([](AssemblyShow& show) {
        show.setSpeed(2.0);
        show.play();
    });
    CHECK(panel->AdvanceAnimations(1.0));
    CHECK(panel->GetAssembly()->time() >= held + 2.0);
    CHECK_FALSE((panel->AdvanceAnimations(1000.0) && panel->AdvanceAnimations(0.1)));
    CHECK(panel->GetAssembly()->isOver()); // it stays there
}

TEST_CASE_METHOD(AssemblyFixture, "Assembly animation: any edit ends it, with the parts where they are", "[integration][ui][occt][animation]")
{
    play();
    const auto half = [](AssemblyShow& show) { show.seek(0.5 * show.duration()); };
    panel->ChangeAssembly(half);
    CHECK_FALSE(areBack());
    CHECK(panel->PickModelAt({panel->GetClientSize().x / 2, panel->GetClientSize().y / 2}) == -1);

    auto moved = panel->GetTransform(0);
    moved.moveX += 5.0;
    panel->setTransform(0, moved);
    CHECK(panel->GetAssembly() == nullptr);
    CHECK_FALSE(bar->IsShown());
    CHECK(panel->GetShownBounds(0)->center().x == Approx(places[0].center().x + 5.0).margin(0.01));
    CHECK(panel->Undo());
    CHECK(areBack());

    REQUIRE(panel->PlayAssembly(history));
    panel->ChangeAssembly(half);
    CHECK(panel->Undo()); // the split itself
    CHECK(panel->GetAssembly() == nullptr);
    CHECK(panel->GetModelIds().size() == 1);
    CHECK_FALSE(panel->PlayAssembly(history)); // nothing is split any more
    REQUIRE(panel->Redo());
    CHECK(panel->PlayAssembly(history));
}

TEST_CASE_METHOD(AssemblyFixture, "Assembly animation: dowels leave their model one by one", "[integration][ui][occt][animation]")
{
    options.joint = "dowels";
    play();
    REQUIRE_FALSE(report->dowels.empty());
    const auto& loose = panel->GetAssembly()->motions().front().assembly().loose;
    REQUIRE_FALSE(loose.empty());
    // Each has its own place at the start, and its hole at the end.
    for (std::size_t i = 0; i < loose.size(); ++i)
        CHECK(panel->GetAssembly()->motions().front().looseAt(i, 0.0).has_value());
    panel->ChangeAssembly([](AssemblyShow& show) { show.seek(show.duration()); });
    Box3 whole;
    for (std::size_t i = 0; i < report->models.size(); ++i)
        whole.add(*panel->GetShownBounds(static_cast<int>(i)));
    CHECK(length(whole.size() - Vec3{40, 40, 300}) < 1.0);
    panel->EndAssembly();
    while (panel->AdvanceAnimations(0.5))
        continue;
    CHECK(areBack());
}

TEST_CASE_METHOD(AssemblyFixture, "Assembly animation: parts that were scaled no longer count", "[integration][ui][occt][animation]")
{
    play();
    panel->EndAssembly();
    for (std::size_t i = 0; i < report->models.size(); ++i)
    {
        panel->ScaleModels(static_cast<int>(i), {2.0, 2.0, 2.0});
        REQUIRE(pumpUntil([this] { return panel->tasks().idle(); }, std::chrono::seconds(30)));
    }
    CHECK_FALSE(panel->PlayAssembly(history));
}

TEST_CASE_METHOD(AssemblyFixture, "Assembly animation: the workshop suits the model and its parts, all along", "[integration][ui][occt][animation][workshop]")
{
    platform::settings::SettingsRegistry::getInstance().set("viewer.workshop", "1");
    play();
    const auto settled = [this] {
        panel->Refresh();
        panel->Update();
        return panel->GetWorkshop() != nullptr && panel->GetWorkshop()->isSettled();
    };
    REQUIRE(pumpUntil(settled, std::chrono::seconds(60)));
    const auto  seat = panel->GetWorkshop()->seat();
    const auto* room = panel->GetWorkshop()->workshop();
    for (const double share : {0.2, 0.5, 0.8, 1.0})
    {
        panel->ChangeAssembly([&](AssemblyShow& show) { show.seek(share * show.duration()); });
        REQUIRE(pumpUntil(settled, std::chrono::seconds(60)));
        CHECK(panel->GetWorkshop()->workshop() == room);
        CHECK(length(panel->GetWorkshop()->seat() - seat) < 1e-9);
    }
    CHECK(shown().min.z == Approx(seat.z).margin(0.05)); // it stands there
    panel->EndAssembly();
    while (panel->AdvanceAnimations(0.5))
        continue;
    CHECK(pumpUntil(settled, std::chrono::seconds(60)));
}

TEST_CASE_METHOD(AssemblyFixture, "Assembly animation: with few animations, it goes from step to step", "[integration][ui][occt][animation]")
{
    platform::settings::SettingsRegistry::getInstance().set("viewer.animations", "0");
    split();
    for (std::size_t i = 0; i < report->models.size(); ++i)
        places.push_back(*panel->GetShownBounds(static_cast<int>(i)));
    REQUIRE(panel->PlayAssembly(history));
    CHECK_FALSE(panel->GetAssembly()->isPlaying()); // it waits
    CHECK(areBack());

    const double first = panel->GetAssembly()->steps().front().over;
    panel->ChangeAssembly([](AssemblyShow& show) { show.play(); });
    panel->AdvanceAnimations(0.5 * first);
    CHECK(panel->GetAssembly()->time() > 0.0);
    CHECK(areBack()); // nothing moved on the way
    panel->AdvanceAnimations(0.6 * first);
    CHECK_FALSE(areBack());

    panel->EndAssembly();
    CHECK(areBack()); // at once
    CHECK_FALSE(panel->AdvanceAnimations(0.1));
}

TEST_CASE_METHOD(AssemblyFixture, "Assembled view: the whole model, with its forces and the strain of its joints", "[integration][ui][occt][loads][joint_strain]")
{
    using application::service::ForceDirection;
    using application::service::LoadTool;
    split();
    for (std::size_t i = 0; i < report->models.size(); ++i)
        places.push_back(*panel->GetShownBounds(static_cast<int>(i)));
    std::vector<application::tasks::StrainReport> strains;
    const auto                                    worked = [&](std::size_t count) {
        return pumpUntil([&, count] {
            tests::support::pumpTimers();
            return strains.size() >= count && panel->tasks().idle();
        },
                         std::chrono::seconds(60));
    };

    CHECK_FALSE(panel->IsAssembledShown());
    REQUIRE(panel->ShowAssembled(history));
    CHECK(panel->IsAssembledShown());
    CHECK(panel->GetAssembly() == nullptr); // there is nothing to play
    CHECK_FALSE(bar->IsShown());
    const Box3 whole = shown();
    CHECK(length(whole.size() - Vec3{40, 40, 300}) < 1.0);

    // A click puts a force where it is seen, and it goes down as the model stands.
    REQUIRE(pumpUntil([this] { return panel->PickDataReady() && panel->DisplayReady(); }));
    const Vec3 middle = whole.center();
    panel->SetLoadTool(LoadTool::Force, ForceDirection::Right, 20.0);
    panel->SimulateClick(panel->ProjectToCanvas(gp_Pnt(middle.x, middle.y, whole.max.z)), false);
    panel->SetLoadTool(LoadTool::None, ForceDirection::Right, 20.0);
    REQUIRE(panel->GetLoads().size() == 1);
    CHECK(panel->GetLoads()[0].direction.x == Approx(1.0));
    CHECK(panel->IsAssembledShown());

    panel->ShowStrain(false, [&](const application::tasks::StrainReport& result) { strains.push_back(result); });
    REQUIRE(worked(1));
    for (std::size_t i = 0; i < report->models.size(); ++i)
        CHECK(panel->IsStrainDrawn(static_cast<int>(i))); // all of them bear it, not only the one it is on
    CHECK(panel->ShownJoints() == 1);
    REQUIRE(strains[0].worstJoint() != nullptr);
    CHECK(strains[0].joints.size() == report->joints);

    panel->SetLoadNewtons(panel->GetLoads()[0], 40.0);
    REQUIRE(worked(2));
    CHECK(strains[1].worst == Approx(2.0 * strains[0].worst).epsilon(1e-3));
    CHECK(strains[1].worstJoint()->joint.strain == Approx(2.0 * strains[0].worstJoint()->joint.strain).epsilon(1e-3));

    // Back on the plates, parts keep their colours; joints are only drawn in the whole.
    panel->EndAssembly();
    CHECK_FALSE(panel->IsAssembledShown());
    CHECK(areBack());
    CHECK(panel->ShownJoints() == 0);
    CHECK(panel->IsStrainDrawn(0));
    REQUIRE(panel->ShowAssembled(history));
    CHECK(panel->ShownJoints() == 1);
    panel->HideStrain();
    CHECK(panel->ShownJoints() == 0);
    auto moved = panel->GetTransform(0);
    moved.moveX += 5.0;
    panel->setTransform(0, moved); // as any edit
    CHECK_FALSE(panel->IsAssembledShown());
}

TEST_CASE_METHOD(AssemblyFixture, "Assembled view: a part that is cut again keeps its forces, and bears them with all the others", "[integration][ui][occt][loads][joint_strain]")
{
    split();
    const auto count = report->models.size();
    REQUIRE(panel->ShowAssembled(history));
    REQUIRE(pumpUntil([this] { return panel->PickDataReady() && panel->DisplayReady(); }));
    const Box3 whole  = shown();
    const Vec3 middle = whole.center();
    panel->SetLoadTool(application::service::LoadTool::Force, application::service::ForceDirection::Right, 20.0);
    panel->SimulateClick(panel->ProjectToCanvas(gp_Pnt(middle.x, middle.y, whole.max.z)), false);
    panel->SetLoadTool(application::service::LoadTool::None, application::service::ForceDirection::Right, 20.0);
    REQUIRE(panel->GetLoads().size() == 1);
    const auto                                      ids = panel->GetModelIds();
    const auto                                      top = panel->GetLoads()[0].model;
    std::optional<application::tasks::StrainReport> strain;
    const auto                                      worked = [&] {
        return pumpUntil([&] {
            tests::support::pumpTimers();
            return strain.has_value() && panel->tasks().idle();
        },
                         std::chrono::seconds(60));
    };
    panel->ShowStrain(false, [&](const application::tasks::StrainReport& result) { strain = result; });
    REQUIRE(worked());
    const double before = strain->worst;
    strain.reset();
    report.reset();

    options.volume  = {.width = 60.0, .depth = 60.0, .height = 60.0};
    const int index = static_cast<int>(std::ranges::find(ids, top) - ids.begin());
    REQUIRE(panel->SplitModels({index}, options, [this](const std::optional<SectionReport>& result) { report = result; }) == 1);
    REQUIRE(pumpUntil([this] { return report.has_value(); }, std::chrono::seconds(30)));
    REQUIRE(report->models.size() > 1);
    history.add(*report);
    CHECK(panel->GetLoads().size() == 1);
    REQUIRE(worked());
    CHECK(strain->parts.size() == count - 1 + report->models.size());
    CHECK(strain->worst == Approx(before).epsilon(1e-3)); // the same model, under the same force
    REQUIRE(panel->ShowAssembled(history));
    CHECK(length(shown().size() - Vec3{40, 40, 300}) < 1.0);
    CHECK(panel->ShownJoints() == 1);
    REQUIRE(panel->Undo());
    CHECK(panel->GetLoads().size() == 1);
}

TEST_CASE_METHOD(AssemblyFixture, "AssemblyBar: says where it is at, and takes it elsewhere", "[integration][ui][occt][animation]")
{
    CHECK_FALSE(bar->IsShown());
    play();
    REQUIRE(bar->IsShown());
    const auto* const show     = panel->GetAssembly();
    auto* const       timeline = findDescendant<Timeline>(bar);
    auto* const       text     = findDescendants<wxStaticText>(bar).at(0);
    const auto        count    = show->steps().size();
    REQUIRE(count >= 2);
    CHECK(text->GetLabelText().Contains(wxString::Format("Step 1 of %zu", count)));

    click(button(2)); // next
    CHECK(show->time() == Approx(show->steps()[0].over));
    CHECK(timeline->GetTime() == Approx(show->time()));
    click(button(2));
    click(button(0)); // previous
    CHECK(show->time() == Approx(show->steps()[0].over));
    click(button(0));
    CHECK(show->time() == 0.0);

    click(button(1)); // play
    CHECK(show->isPlaying());
    click(button(1)); // and hold
    CHECK_FALSE(show->isPlaying());

    auto* const speed = findDescendant<wxChoice>(bar);
    CHECK(speed->GetStringSelection().StartsWith("1"));
    speed->SetSelection(static_cast<int>(speed->GetCount()) - 1);
    wxCommandEvent picked(wxEVT_CHOICE, speed->GetId());
    picked.SetInt(speed->GetSelection());
    speed->ProcessWindowEvent(picked);
    CHECK(show->speed() > 1.0);

    auto* const    loop = findDescendant<wxToggleButton>(bar);
    wxCommandEvent looped(wxEVT_TOGGLEBUTTON, loop->GetId());
    looped.SetInt(1);
    loop->ProcessWindowEvent(looped);
    CHECK(show->isLooping());

    panel->ChangeAssembly([](AssemblyShow& playing) { playing.seek(playing.duration()); });
    CHECK(text->GetLabelText().Contains("bar"));
    click(button(3)); // close
    CHECK(panel->GetAssembly() == nullptr);
    CHECK_FALSE(bar->IsShown());
}

TEST_CASE("Timeline: the mouse and the keyboard move it", "[integration][ui][widgets]")
{
    tests::support::ScopedFrame frame(nullptr, wxID_ANY, "timeline");
    std::vector<double>         told;
    std::vector<bool>           steps;
    int                         stops = 0;
    auto*                       line  = new Timeline(frame.get(), {.seek = [&](double time) { told.push_back(time); }, .step = [&](bool forward) { steps.push_back(forward); }, .playStop = [&] { ++stops; }});
    line->SetSize(frame->FromDIP(wxSize(300, 22)));
    frame.showAndWait(); // GTK only lets a window that is on screen capture the mouse
    REQUIRE(tests::support::pumpUntilLaidOut(line));
    line->SetSpan(20.0, {5.0, 10.0});
    line->SetTime(8.0);
    CHECK(told.empty()); // it was told, it does not tell

    const auto press = [&](int key) {
        wxKeyEvent event(wxEVT_KEY_DOWN);
        event.m_keyCode = key;
        line->ProcessWindowEvent(event);
    };
    press(WXK_RIGHT);
    press(WXK_LEFT);
    press(WXK_END);
    press(WXK_RIGHT); // no further
    press(WXK_HOME);
    CHECK(told == std::vector{9.0, 8.0, 20.0, 20.0, 0.0});
    press(WXK_PAGEDOWN);
    press(WXK_PAGEUP);
    CHECK(steps == std::vector{true, false});
    press(WXK_SPACE);
    CHECK(stops == 1);

    const auto mouse = [&](wxEventType type, int x) {
        wxMouseEvent event(type);
        event.SetPosition({x, line->GetClientSize().y / 2});
        line->ProcessWindowEvent(event);
    };
    mouse(wxEVT_LEFT_DOWN, line->GetClientSize().x / 2);
    CHECK(line->GetTime() == Approx(10.0).margin(0.2));
    mouse(wxEVT_MOTION, line->GetClientSize().x + 50);
    CHECK(line->GetTime() == 20.0);
    mouse(wxEVT_LEFT_UP, 0);
    mouse(wxEVT_MOTION, 0);
    CHECK(line->GetTime() == 20.0); // it was let go
}
