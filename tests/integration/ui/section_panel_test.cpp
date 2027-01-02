#include "application/service/printer_catalog.hpp"
#include "platform/settings/settings_registry.hpp"
#include "support/wx_helpers.hpp"
#include "ui/panels/section_panel/force_dialog.hpp"
#include "ui/panels/section_panel/section_panel.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>
#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/listbox.h>
#include <wx/sizer.h>
#include <wx/spinctrl.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>
#include <wx/tglbtn.h>

using application::service::BedShape;
using application::service::Box3;
using application::service::BuildVolume;
using application::service::ChosenPrinter;
using application::service::CutPlacement;
using application::service::ForceDirection;
using application::service::LoadTool;
using application::service::PrinterCatalog;
using application::tasks::SectionLayout;
using application::tasks::SectionOptions;
using application::tasks::SectionReport;
using Catch::Approx;
using platform::settings::SettingsRegistry;
using tests::support::pumpEvents;
using tests::support::ScopedFrame;
using ui::panels::SectionPanel;

namespace
{
    constexpr const char* kCatalog = R"({"format": 1, "printers": [
        {"id": "acme-cube", "manufacturer": "Acme", "name": "Cube", "technology": "fdm", "bed": "rectangular", "width": 180, "depth": 170, "height": 160.5, "source": "https://example.com"},
        {"id": "acme-delta", "manufacturer": "Acme", "name": "Delta", "technology": "fdm", "bed": "round", "width": 300, "depth": 300, "height": 400, "source": "https://example.com"},
        {"id": "zed-resin", "manufacturer": "Zed", "name": "Resin", "technology": "resin", "bed": "rectangular", "width": 120, "depth": 68, "height": 150, "source": "https://example.com"}]})";

    // What a split gave, but for the numbers.
    SectionReport reportOf(std::string name, std::vector<application::service::ModelId> models)
    {
        SectionReport report;
        report.name   = std::move(name);
        report.models = std::move(models);
        return report;
    }

    struct SectionPanelFixture
    {
        ScopedFrame<>               frame{nullptr, wxID_ANY, "SectionPanel test", wxDefaultPosition, wxSize(400, 700)};
        SectionPanel*               panel = nullptr;
        std::vector<SectionOptions> splits;
        std::size_t                 started = 1;
        int                         exports = 0;
        std::vector<std::size_t>    guides; // how many models each was for
        int                         played      = 0;
        bool                        canBePlayed = true;
        std::vector<bool>           views; // assembled or not

        std::tuple<LoadTool, ForceDirection, double> placed{};
        std::vector<SectionPanel::LoadRow>           rows;
        std::vector<std::optional<std::size_t>>      moves; // which row is to be put elsewhere, or that none is any more
        std::vector<std::pair<bool, bool>>           strain;
        std::vector<SectionOptions>                  cuts;
        std::optional<Box3>                          bounds; // around the models
        std::optional<CutPlacement>                  plane;  // drawn

        SectionPanelFixture()
        {
            forget();
            build();
        }

        ~SectionPanelFixture()
        {
            forget();
        }

        static void forget()
        {
            using namespace ui::panels;
            for (const char* key : {kSectionJointSetting,
                                    kSectionClearanceSetting, kSectionOrientSetting, kSectionAssembledSetting, kSectionDirectionSetting,
                                    kSectionNewtonsSetting, kSectionWeightSetting})
                SettingsRegistry::getInstance().set(key, "");
        }

        // One of kCatalog.
        static ChosenPrinter printer(std::string_view id)
        {
            const auto  catalog = PrinterCatalog::parse(kCatalog);
            const auto* found   = catalog.find(id);
            REQUIRE(found != nullptr);
            return {found->volume, *found};
        }

        void build(const ChosenPrinter& printer = {})
        {
            if (panel != nullptr)
                panel->Destroy();
            panel       = new SectionPanel(frame.get(), printer,
                                           {.split         = [this](const SectionOptions& options) { splits.push_back(options); return started; },
                                            .exportParts   = [this] { ++exports; },
                                            .saveGuide     = [this](const SectionPanel::AssemblyPlans& plans) { guides.push_back(plans.size()); },
                                            .playAssembly  = [this](const application::tasks::SplitHistory& history) { played += history.plans({4, 5}).empty() ? 0 : 1; return canBePlayed; },
                                            .viewAssembled = [this](bool shown, const application::tasks::SplitHistory&) { views.push_back(shown); return canBePlayed; },
                                            .cut           = [this](const SectionOptions& options) { cuts.push_back(options); return started; },
                                            .targetBounds  = [this] { return bounds; },
                                            .showPlane     = [this](const CutPlacement* placement, const Box3&) { plane = placement != nullptr ? std::optional(*placement) : std::nullopt; },
                                            .placeLoads    = [this](LoadTool tool, ForceDirection direction, double newtons) { placed = {tool, direction, newtons}; },
                                            .loads         = [this] { return rows; },
                                            .setNewtons    = [this](const SectionPanel::LoadRow& row, double newtons) { rows.at(row.index).newtons = newtons; panel->RefreshLoads(); },
                                            .removeLoad    = [this](const SectionPanel::LoadRow& row) { std::erase(rows, row); panel->RefreshLoads(); },
                                            .editLoad      = [this](const SectionPanel::LoadRow& row, std::optional<ForceDirection> way, double newtons) {
                                                rows.at(row.index).way     = way;
                                                rows.at(row.index).newtons = newtons;
                                                panel->RefreshLoads(); },
                                            .moveLoad      = [this](const SectionPanel::LoadRow* row) { moves.push_back(row != nullptr ? std::optional(row->index) : std::nullopt); },
                                            .showStrain    = [this](bool shown, bool weight) { strain.emplace_back(shown, weight); }});
            auto* sizer = new wxBoxSizer(wxHORIZONTAL);
            sizer->Add(panel, 1, wxEXPAND);
            frame->SetSizer(sizer);
            frame->Show();
            pumpEvents();
        }

        // The nth control of that type, in the order they were made.
        template <typename T>
        T* control(std::size_t nth) const
        {
            for (wxWindow* child : tests::support::descendants(panel))
                if (auto* found = dynamic_cast<T*>(child); found != nullptr && nth-- == 0)
                    return found;
            FAIL("no such control");
            return nullptr;
        }

        template <typename Event>
        void send(wxWindow* target, wxEventTypeTag<Event> type)
        {
            Event event(type, target->GetId());
            event.SetEventObject(target);
            target->ProcessWindowEvent(event);
        }

        void choose(std::size_t choice, int row)
        {
            control<wxChoice>(choice)->SetSelection(row);
            send(control<wxChoice>(choice), wxEVT_CHOICE);
        }

        void tick(std::size_t box, bool on)
        {
            control<wxCheckBox>(box)->SetValue(on);
            send(control<wxCheckBox>(box), wxEVT_CHECKBOX);
        }

        void type(std::size_t field, double value)
        {
            control<wxSpinCtrlDouble>(field)->SetValue(value);
            send(control<wxSpinCtrlDouble>(field), wxEVT_SPINCTRLDOUBLE);
        }

        // What the page says below its buttons, on one line.
        wxString said() const
        {
            std::vector<wxStaticText*> texts;
            for (wxWindow* child : tests::support::descendants(panel))
                if (auto* found = dynamic_cast<wxStaticText*>(child))
                    texts.push_back(found);
            wxString text = texts.back()->GetLabelText();
            if (const auto* doing = texts[texts.size() - 2]; doing->IsShown()) // while something is split
                text = doing->GetLabelText() + " " + text;
            text.Replace("\n", " ");
            return text;
        }
    };
} // namespace

TEST_CASE_METHOD(SectionPanelFixture, "SectionPanel: starts with pegs and plates, for the printer there is", "[integration][ui][section_panel]")
{
    for (const std::size_t button : {0U, 1U, 2U, 3U, 4U, 5U}) // remove, cut, split, export, guide and assembly
        CHECK_FALSE(control<wxButton>(button)->IsEnabled());
    const auto options = panel->GetOptions();
    CHECK(options.volume == BuildVolume{});
    CHECK(options.joint == "pegs");
    CHECK(options.clearance == Approx(0.2));
    CHECK(options.orient);
    CHECK(options.layout == SectionLayout::Plates);
    CHECK(control<wxStaticText>(2)->GetLabelText().Contains("250 mm")); // how high it prints
}

TEST_CASE_METHOD(SectionPanelFixture, "SectionPanel: another printer sets the size and the clearance", "[integration][ui][section_panel]")
{
    panel->UsePrinter(printer("zed-resin"));
    CHECK(panel->GetOptions().volume.depth == 68.0);
    CHECK(panel->GetOptions().clearance == Approx(0.1));
    wxString said = control<wxStaticText>(2)->GetLabelText();
    said.Replace("\n", " ");
    CHECK(said.Contains("Zed Resin"));

    panel->UsePrinter(printer("acme-delta"));
    CHECK(panel->GetOptions().volume.shape == BedShape::Round);
    CHECK(panel->GetOptions().clearance == Approx(0.2));

    // One the catalog does not know: nothing says what suits it.
    type(0, 0.35);
    panel->UsePrinter({BuildVolume{.width = 123.0, .depth = 100.0, .height = 90.0}, std::nullopt});
    CHECK(panel->GetOptions().volume.width == 123.0);
    CHECK(panel->GetOptions().clearance == Approx(0.35));
}

TEST_CASE_METHOD(SectionPanelFixture, "SectionPanel: remembers what it was set to", "[integration][ui][section_panel][settings]")
{
    panel->UsePrinter(printer("zed-resin"));
    choose(0, static_cast<int>(application::tasks::jointTypeIds().size())); // no joints: the last choice
    type(0, 0.35);
    tick(0, false);
    tick(1, true);

    build(printer("zed-resin"));
    auto options = panel->GetOptions();
    CHECK(options.volume.width == 120.0);
    CHECK(options.joint.empty());
    CHECK(options.clearance == Approx(0.35)); // not the printer's usual one
    CHECK_FALSE(options.orient);
    CHECK(options.layout == SectionLayout::Assembled);

    SettingsRegistry::getInstance().set(ui::panels::kSectionJointSetting, "nails"); // makes no sense
    build();
    CHECK(panel->GetOptions().joint == "pegs");
}

TEST_CASE_METHOD(SectionPanelFixture, "SectionPanel: splits, then tells what it gave", "[integration][ui][section_panel]")
{
    auto* splitButton  = control<wxButton>(2);
    auto* exportButton = control<wxButton>(3);
    CHECK_FALSE(splitButton->IsEnabled()); // no model
    CHECK_FALSE(exportButton->IsEnabled());
    panel->SetTargetCount(2);
    CHECK(splitButton->IsEnabled());

    send(exportButton, wxEVT_BUTTON);
    CHECK(exports == 1);

    panel->UsePrinter(printer("acme-cube"));
    started = 3;
    send(splitButton, wxEVT_BUTTON);
    REQUIRE(splits.size() == 1);
    CHECK(splits[0].volume.width == 180.0);
    CHECK(said().Contains("Splitting"));

    SectionReport report;
    report.name          = "R&D.stl"; // not a keyboard shortcut
    report.models        = {4, 5, 6};
    report.cuts          = 2;
    report.joints        = 7;
    report.plates        = 1;
    report.supportVolume = 12345.0;
    report.warnings      = {"Mind the gap."};
    panel->ShowModels({4, 5, 6, 9});
    panel->ShowResult(report);
    CHECK(said().Contains("R&D.stl: 3 parts, 7 joints, 1 plate(s), about 12.3"));
    CHECK(said().Contains("Mind the gap."));
    CHECK(said().Contains("Splitting"));

    panel->ShowResult(std::nullopt);
    CHECK(said().Contains("A model was not split"));
    panel->ShowResult(reportOf("small", {9}));
    CHECK(said().Contains("small already fits the printer"));
    CHECK_FALSE(said().Contains("Splitting"));

    started = 0; // nothing to split after all
    send(splitButton, wxEVT_BUTTON);
    CHECK(said().empty());
}

TEST_CASE_METHOD(SectionPanelFixture, "SectionPanel: a guide of what was split", "[integration][ui][section_panel]")
{
    auto* splitButton = control<wxButton>(2);
    auto* guideButton = control<wxButton>(4);
    panel->SetTargetCount(2);
    panel->ShowModels({1, 2});
    CHECK_FALSE(guideButton->IsEnabled()); // nothing was split

    SectionReport cut;
    cut.name     = "beam";
    cut.models   = {4, 5};
    cut.cuts     = 1;
    cut.pieces   = {"8 magnets of 6 x 2 mm, to buy."};
    cut.assembly = std::make_shared<application::service::AssemblyPlan>();
    SectionReport whole; // it fitted
    whole.name   = "cube";
    whole.models = {2};

    started = 2;
    send(splitButton, wxEVT_BUTTON);
    panel->ShowModels({2, 4, 5}); // the parts are in the scene before the page is told
    panel->ShowResult(cut);
    CHECK_FALSE(guideButton->IsEnabled()); // another one is being split
    CHECK(said().Contains("8 magnets of 6 x 2 mm, to buy."));
    panel->ShowResult(whole);
    CHECK(guideButton->IsEnabled());
    send(guideButton, wxEVT_BUTTON);
    CHECK(guides == std::vector<std::size_t>{1});

    // It waits for the next split, and stands whatever is selected.
    started = 1;
    send(splitButton, wxEVT_BUTTON);
    CHECK_FALSE(guideButton->IsEnabled());
    panel->ShowResult(cut);
    CHECK(guideButton->IsEnabled());
    panel->SetTargetCount(0);
    CHECK(guideButton->IsEnabled());
}

TEST_CASE_METHOD(SectionPanelFixture, "SectionPanel: what was split is shown going back together", "[integration][ui][section_panel]")
{
    auto* playButton = control<wxButton>(5);
    panel->SetTargetCount(1);
    panel->ShowModels({1});
    SectionReport cut;
    cut.name     = "beam";
    cut.models   = {4, 5};
    cut.cuts     = 1;
    cut.assembly = std::make_shared<application::service::AssemblyPlan>();
    send(control<wxButton>(2), wxEVT_BUTTON);
    panel->ShowModels({4, 5});
    CHECK_FALSE(playButton->IsEnabled());
    panel->ShowResult(cut);
    REQUIRE(playButton->IsEnabled());
    const wxString before = said();
    send(playButton, wxEVT_BUTTON);
    CHECK(played == 1);
    CHECK(said() == before);

    auto*      whole = control<wxToggleButton>(2);
    const auto press = [&](bool on) {
        whole->SetValue(on);
        wxCommandEvent event(wxEVT_TOGGLEBUTTON, whole->GetId());
        event.SetInt(on ? 1 : 0);
        whole->ProcessWindowEvent(event);
    };
    REQUIRE(whole->IsEnabled());
    press(true);
    press(false);
    CHECK(views == std::vector{true, false});
    panel->ShowAssembled(true);
    CHECK(whole->GetValue());
    panel->ShowAssembled(false); // something else ended it
    CHECK_FALSE(whole->GetValue());

    canBePlayed = false; // they were scaled, say
    press(true);
    CHECK_FALSE(whole->GetValue());
    send(playButton, wxEVT_BUTTON);
    CHECK(said().Contains("no longer fit"));
    panel->ShowModels({1}); // undone
    CHECK_FALSE(playButton->IsEnabled());
}

TEST_CASE_METHOD(SectionPanelFixture, "SectionPanel: what a split gave goes when it is undone", "[integration][ui][section_panel]")
{
    auto* splitButton = control<wxButton>(2);
    auto* guideButton = control<wxButton>(4);
    panel->SetTargetCount(1);
    panel->ShowModels({1});
    SectionReport cut;
    cut.name     = "beam";
    cut.models   = {4, 5};
    cut.cuts     = 1;
    cut.assembly = std::make_shared<application::service::AssemblyPlan>();
    send(splitButton, wxEVT_BUTTON);
    panel->ShowModels({4, 5});
    panel->ShowResult(cut);
    REQUIRE(guideButton->IsEnabled());
    REQUIRE(said().Contains("beam: 2 parts"));

    panel->ShowModels({1}); // undone
    CHECK_FALSE(guideButton->IsEnabled());
    CHECK(said().empty());
    panel->ShowModels({4, 5}); // and done again
    CHECK(guideButton->IsEnabled());
    CHECK(said().Contains("beam: 2 parts"));

    panel->ShowModels({5}); // some parts are enough: the others can be put back
    CHECK(guideButton->IsEnabled());
    panel->ShowModels({});
    CHECK_FALSE(guideButton->IsEnabled());
}

TEST_CASE_METHOD(SectionPanelFixture, "SectionPanel: the guide of a model whose parts were cut again is about all of it", "[integration][ui][section_panel]")
{
    auto*      guideButton = control<wxButton>(4);
    const auto cut         = [&](application::service::ModelId source, std::vector<application::service::ModelId> parts, const std::vector<application::service::ModelId>& scene) {
        send(control<wxButton>(2), wxEVT_BUTTON);
        panel->ShowModels(scene);
        SectionReport report = reportOf("beam", std::move(parts));
        report.source        = source;
        report.cuts          = 1;
        report.assembly      = std::make_shared<application::service::AssemblyPlan>();
        panel->ShowResult(report);
        send(guideButton, wxEVT_BUTTON);
    };
    panel->ShowModels({1});
    panel->SetTargetCount(1);
    cut(1, {2, 3}, {2, 3});
    cut(2, {4, 5}, {3, 4, 5});
    cut(3, {6, 7}, {4, 5, 6, 7}); // none of the first parts is left whole
    CHECK(guides == std::vector<std::size_t>{1, 2, 3});
    panel->ShowModels({2, 3}); // undone twice
    send(guideButton, wxEVT_BUTTON);
    CHECK(guides.back() == 1);
}

TEST_CASE_METHOD(SectionPanelFixture, "SectionPanel: places a cutting plane, and cuts along it", "[integration][ui][section_panel][cut]")
{
    auto* across   = control<wxChoice>(2);
    auto* position = control<wxSpinCtrlDouble>(2);
    auto* cut      = control<wxButton>(1);
    auto* show     = control<wxCheckBox>(4);
    REQUIRE(show->GetLabel() == "Show the cutting plane");
    REQUIRE(cut->GetLabel() == "Cut");
    const auto texts = [&] {
        wxString all;
        for (wxWindow* child : tests::support::descendants(panel))
            if (auto* found = dynamic_cast<wxStaticText*>(child))
                all += found->GetLabelText() + "\n";
        all.Replace("\n", " ");
        return all;
    };
    CHECK_FALSE(show->IsEnabled()); // no model

    bounds = Box3{{0, 0, 0}, {20, 30, 100}};
    panel->SetTargetCount(1);
    CHECK(show->IsEnabled());
    CHECK_FALSE(cut->IsEnabled());
    CHECK_FALSE(position->IsEnabled());
    CHECK_FALSE(plane);

    // Across the longest side, in its middle.
    tick(4, true);
    REQUIRE(plane);
    CHECK(*plane == CutPlacement{2, 50.0, {}});
    CHECK(across->GetStringSelection() == "Z (bottom to top)");
    CHECK(position->GetValue() == 50.0);
    CHECK(cut->IsEnabled());
    CHECK(texts().Contains(wxString::FromUTF8("Tilt around X (\u00b0)")));

    type(2, 30.0);
    type(4, 12.5);
    CHECK(*plane == CutPlacement{2, 30.0, {0.0, 12.5}});
    choose(2, 0); // straight again
    CHECK(*plane == CutPlacement{0, 10.0, {}});
    CHECK(control<wxSpinCtrlDouble>(4)->GetValue() == 0.0);
    CHECK_FALSE(texts().Contains(wxString::FromUTF8("Tilt around X (\u00b0)")));

    // Dragged in the 3D view, as far as the models go.
    panel->MovePlane({14.5, 0, 0});
    CHECK(plane->position == Approx(14.5));
    CHECK(position->GetValue() == Approx(14.5));
    panel->MovePlane({999, 0, 0});
    CHECK(plane->position == Approx(20.0));
    type(2, 999.0); // typed too
    CHECK(plane->position == Approx(20.0));
    CHECK(position->GetValue() == Approx(20.0));
    panel->MovePlane({15, 0, 0});

    // It follows the models: kept if it still goes through them.
    bounds = Box3{{10, 0, 0}, {40, 30, 100}};
    panel->SetTargetCount(1);
    CHECK(plane->position == Approx(15.0));
    bounds = Box3{{100, 0, 0}, {140, 30, 100}};
    panel->SetTargetCount(1);
    CHECK(plane->position == Approx(120.0));
    bounds.reset();
    panel->SetTargetCount(0);
    CHECK_FALSE(plane);
    CHECK_FALSE(cut->IsEnabled());
    bounds = Box3{{100, 0, 0}, {140, 30, 100}};
    panel->SetTargetCount(1);
    CHECK(plane);

    // Out of sight with the page.
    panel->Hide();
    CHECK_FALSE(plane);
    panel->SetTargetCount(1);
    CHECK_FALSE(plane);
    panel->Show();
    CHECK(plane);

    started = 0;
    choose(0, 2);
    send(cut, wxEVT_BUTTON);
    CHECK(texts().Contains("The plane goes through none of the models."));
    CHECK(plane);

    started = 1;
    send(cut, wxEVT_BUTTON);
    REQUIRE(cuts.size() == 2);
    REQUIRE(cuts[1].plane);
    CHECK(cuts[1].plane->normal == application::service::Vec3{1, 0, 0});
    CHECK(cuts[1].plane->offset == Approx(120.0));
    CHECK(cuts[1].joint == application::tasks::jointTypeIds()[2]);
    CHECK(cuts[1].layout == SectionLayout::Assembled);
    CHECK(splits.empty());
    CHECK_FALSE(plane); // it would hide the cut
    CHECK_FALSE(show->GetValue());
    CHECK_FALSE(texts().Contains("none of the models"));
    CHECK(said().StartsWith("Splitting"));

    panel->ShowModels({4, 5});
    SectionReport byHand = reportOf("arm.stl", {4, 5});
    byHand.source        = 1;
    byHand.byHand        = true;
    byHand.cuts          = 1;
    byHand.joints        = 3;
    panel->ShowResult(byHand);
    CHECK(said() == "arm.stl: cut into 2 parts, held together by 3 joints.");
}

TEST_CASE_METHOD(SectionPanelFixture, "SectionPanel: places forces, lists them and changes them", "[integration][ui][section_panel][loads]")
{
    auto*      force  = control<wxToggleButton>(0);
    auto*      hold   = control<wxToggleButton>(1);
    auto*      list   = control<wxListBox>(0);
    auto*      remove = control<wxButton>(0);
    const auto toggle = [&](wxToggleButton* button, bool on) {
        button->SetValue(on);
        wxCommandEvent event(wxEVT_TOGGLEBUTTON, button->GetId());
        event.SetEventObject(button);
        event.SetInt(on ? 1 : 0);
        button->ProcessWindowEvent(event);
    };
    choose(1, 2); // push in
    type(1, 30.0);
    toggle(force, true);
    CHECK(placed == std::tuple{LoadTool::Force, ForceDirection::Into, 30.0});
    toggle(hold, true);
    CHECK_FALSE(force->GetValue()); // one at a time
    CHECK(std::get<0>(placed) == LoadTool::Hold);
    toggle(hold, false);
    CHECK(std::get<0>(placed) == LoadTool::None);

    rows = {{7, "arm.stl", true, 0, 30.0, {0, 0, -1}}, {7, "arm.stl", true, 1, 12.5, {1, 0, 0}}, {7, "arm.stl", false, 0, 0.0, {}}};
    panel->RefreshLoads();
    REQUIRE(list->GetCount() == 3);
    CHECK(list->GetString(0) == wxString::FromUTF8("\u2193 30.0 N"));
    CHECK(list->GetString(1) == wxString::FromUTF8("\u2192 12.5 N"));
    CHECK(list->GetString(2) == "Held here");
    CHECK_FALSE(remove->IsEnabled());

    // The strength is that of the one picked, and changes it.
    toggle(force, true);
    list->SetSelection(1);
    send(list, wxEVT_LISTBOX);
    CHECK_FALSE(force->GetValue());
    CHECK(control<wxSpinCtrlDouble>(1)->GetValue() == Approx(12.5));
    type(1, 80.0);
    CHECK(rows[1].newtons == Approx(80.0));
    CHECK(rows[0].newtons == Approx(30.0));
    CHECK(list->GetSelection() == 1);
    REQUIRE(remove->IsEnabled());
    send(remove, wxEVT_BUTTON);
    CHECK(list->GetCount() == 2);

    rows.push_back({8, "leg.stl", true, 0, 5.0, {0, -1, 0}});
    panel->RefreshLoads();
    CHECK(list->GetString(0).Contains("(arm.stl)")); // now that there are several
    CHECK(list->GetString(2).Contains("(leg.stl)"));

    // Out of sight, clicks select models again.
    toggle(force, true);
    panel->Hide();
    CHECK(std::get<0>(placed) == LoadTool::None);
}

TEST_CASE_METHOD(SectionPanelFixture, "SectionPanel: a double click on a force edits it", "[integration][ui][section_panel][loads]")
{
    auto*      list        = control<wxListBox>(0);
    const auto doubleClick = [&](int row) { // as the system does: it is picked first
        list->SetSelection(row);
        send(list, wxEVT_LISTBOX);
        send(list, wxEVT_LISTBOX_DCLICK);
    };
    const auto hint = [&] {
        for (auto* text : tests::support::findDescendants<wxStaticText>(panel))
            if (text->IsShown() && text->GetLabelText().StartsWith("Click where it should go"))
                return text->GetLabelText();
        return wxString();
    };
    rows = {{7, "arm.stl", true, 0, 30.0, {0, 0, -1}, ForceDirection::Into}, {7, "arm.stl", true, 1, 12.5, {1, 0, 0}, ForceDirection::Right}, {7, "arm.stl", false, 0, 0.0, {}}};
    panel->RefreshLoads();

    std::vector<SectionPanel::LoadRow>   asked;
    std::optional<ui::panels::ForceEdit> answer;
    panel->SetAskForce([&](const SectionPanel::LoadRow& row) { asked.push_back(row); return answer; });
    doubleClick(1); // cancelled
    REQUIRE(asked.size() == 1);
    CHECK(asked[0] == rows[1]);
    CHECK(rows[1].newtons == Approx(12.5));

    answer = ui::panels::ForceEdit{.way = ForceDirection::OutOf, .newtons = 180.0};
    doubleClick(1);
    CHECK(rows[1].way == ForceDirection::OutOf);
    CHECK(list->GetString(1).Contains("180.0 N"));
    CHECK(list->GetSelection() == 1);                                 // still the one picked,
    CHECK(control<wxSpinCtrlDouble>(1)->GetValue() == Approx(180.0)); // whose strength the page shows
    CHECK(rows[0].newtons == Approx(30.0));
    CHECK(moves.empty());
    CHECK(hint().empty());

    // To be put elsewhere as well: until it is, or something else is done.
    answer->isMoved = true;
    doubleClick(0);
    CHECK(moves == std::vector<std::optional<std::size_t>>{0});
    CHECK(hint().Contains("arm.stl"));
    panel->RefreshLoads(); // it was: what the list shows is the same
    CHECK(moves.size() == 2);
    CHECK_FALSE(moves.back());
    CHECK(hint().empty());
    CHECK_FALSE(panel->EndMove());

    asked.clear();
    doubleClick(2); // a hold: where it is, is all there is to change
    CHECK(asked.empty());
    CHECK(moves.back() == 0U);
    CHECK_FALSE(hint().empty());
    CHECK(panel->EndMove());
    CHECK_FALSE(moves.back());
    doubleClick(2);
    list->SetSelection(0);
    send(list, wxEVT_LISTBOX);
    CHECK_FALSE(moves.back());
    doubleClick(2);
    panel->Hide();
    CHECK_FALSE(moves.back());
    CHECK(moves.size() == 8);
}

TEST_CASE_METHOD(SectionPanelFixture, "ForceDialog: shows a force as it is, and tells what it should become", "[integration][ui][section_panel][loads]")
{
    using ui::panels::ForceDialog;
    const SectionPanel::LoadRow force{7, "arm.stl", true, 1, 12.5, {1, 0, 0}, ForceDirection::Right};
    const auto                  click = [](wxButton* button) {
        wxCommandEvent event(wxEVT_BUTTON, button->GetId());
        event.SetEventObject(button);
        button->ProcessWindowEvent(event);
    };
    {
        ForceDialog dialog(frame.get(), force);
        auto*       way     = tests::support::findDescendant<wxChoice>(&dialog);
        auto*       newtons = tests::support::findDescendant<wxSpinCtrlDouble>(&dialog);
        CHECK(way->GetCount() == 8);
        CHECK(way->GetStringSelection() == "Right");
        CHECK(newtons->GetValue() == Approx(12.5));
        CHECK(dialog.GetEdit().way == ForceDirection::Right);
        way->SetStringSelection("Pull out");
        // Typed, and the field not left.
        auto* typed = tests::support::findDescendant<wxTextCtrl>(newtons);
        if (typed != nullptr)
            typed->SetValue("180");
        else
            newtons->SetValue(180.0);
        CHECK(dialog.GetEdit().way == ForceDirection::OutOf);
        CHECK(dialog.GetEdit().newtons == Approx(180.0));
        CHECK_FALSE(dialog.GetEdit().isMoved);
        if (typed != nullptr)
        {
            typed->SetValue("9999999");
            CHECK(dialog.GetEdit().newtons == Approx(ui::panels::kStrongestForce));
        }
    }

    // One that goes none of these ways, as its model was turned, keeps its own unless another is picked.
    auto turned = force;
    turned.way  = std::nullopt;
    ForceDialog dialog(frame.get(), turned);
    auto*       way = tests::support::findDescendant<wxChoice>(&dialog);
    CHECK(way->GetCount() == 9);
    CHECK(way->GetStringSelection() == "As it is now");
    CHECK_FALSE(dialog.GetEdit().way);

    // Asked for real: Move closes it, and says so.
    dialog.CallAfter([&] { click(tests::support::findDescendant<wxButton>(&dialog)); });
    CHECK(dialog.ShowModal() == wxID_OK);
    CHECK(dialog.GetEdit().isMoved);
    CHECK_FALSE(dialog.GetEdit().way);
}

TEST_CASE_METHOD(SectionPanelFixture, "SectionPanel: tells how strained models are", "[integration][ui][section_panel][loads]")
{
    const auto text = [&] {
        wxString all;
        for (wxWindow* child : tests::support::descendants(panel))
            if (auto* found = dynamic_cast<wxStaticText*>(child))
                all += found->GetLabelText() + " ";
        all.Replace("\n", " ");
        return all;
    };
    CHECK_FALSE(panel->GetOptions().loads.weight);
    tick(2, true);
    CHECK(panel->GetOptions().loads.weight);
    CHECK(strain.empty());
    tick(3, true);
    CHECK(strain == std::vector{std::pair{true, true}});
    CHECK(text().Contains("Red: the most strained."));

    panel->ShowStrain({.model = 7, .name = "arm.stl", .worst = 0.123});
    panel->ShowStrain({.model = 8, .name = "leg.stl", .worst = 1.6, .isLoose = true});
    CHECK(text().Contains("arm.stl: red is 12 % of what is safe."));
    CHECK(text().Contains("leg.stl: not safe where it is red, 160 % of what is at worst."));
    CHECK(text().Contains("Some of the model is not attached"));
    CHECK_FALSE(text().Contains("don't rely on these numbers"));
    panel->ShowStrain({.model = 8, .name = "leg.stl", .worst = 0.7, .isSure = false});
    CHECK(text().Contains("too thin, or held by too little"));
    CHECK(text().Contains("don't rely on these numbers"));
    panel->ShowStrain({.model = 7, .name = "arm.stl", .worst = 0.02});
    CHECK(text().Contains("arm.stl: red is 2.0 % of what is safe."));
    panel->ShowModels({7});
    CHECK_FALSE(text().Contains("leg.stl"));

    // Split with forces: which joints, and how safe.
    SectionReport report;
    report.name       = "arm.stl";
    report.models     = {9, 10};
    report.cuts       = 1;
    report.joints     = 4;
    report.jointTypes = {"Tenons: 3", "Loose dowels: 1"};
    report.safety     = 3.46;
    report.strain     = 0.3;
    report.shades     = {nullptr, nullptr};
    panel->ShowModels({9, 10});
    panel->ShowResult(report);
    CHECK(said().Contains("Joints used: Tenons: 3, Loose dowels: 1."));
    CHECK(said().Contains("the weakest joint holds 3.5 times the load"));
    CHECK(text().Contains("arm.stl: red is 30 % of what is safe."));

    // And its joints, which count as much as its plastic.
    application::tasks::StrainReport joined{.model = 9, .name = "arm.stl", .worst = 0.3};
    joined.joints = {{{.at = {}, .radius = 2.0, .strain = 0.2}, "1", "2"}, {{.at = {}, .radius = 2.0, .strain = 1.25}, "2", "3"}};
    panel->ShowStrain(joined);
    CHECK(text().Contains("not safe between 2 and 3, 125 %"));
    joined.joints.pop_back();
    joined.isBare = true;
    panel->ShowStrain(joined);
    CHECK(text().Contains("between 1 and 2, bears 20 % of what is safe"));
    CHECK(text().Contains("glue them"));

    tick(3, false);
    CHECK(strain.back() == std::pair{false, true});
    CHECK_FALSE(text().Contains("red is"));

    build(); // the weight is kept, forces are the scene's
    CHECK(control<wxCheckBox>(2)->GetValue());
    CHECK_FALSE(control<wxCheckBox>(3)->GetValue());
}
