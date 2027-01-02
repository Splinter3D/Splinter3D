#include "main_window.hpp"

#include "application/service/printer_catalog.hpp"
#include "application/tasks/section_tasks.hpp"
#include "platform/locale/locale_manager.hpp"
#include "platform/utils/version.hpp"
#include "ui/framework/wx/assets/assets.hpp"
#include "ui/framework/wx/events/shortcut_events/shortcut_events.hpp"
#include "ui/framework/wx/ids/ids.hpp"
#include "ui/framework/wx/locale/locale.hpp"
#include "ui/framework/wx/theme/theme_manager.hpp"
#include "ui/icons/Icons.hpp"
#include "ui/layouts/layout_registry.hpp"
#include "ui/menus/menu_model/menu_model.hpp"
#include "ui/menus/menu_registry.hpp"
#include "ui/panels/assembly_bar/assembly_bar.hpp"
#include "ui/panels/edit_panel/edit_panel.hpp"
#include "ui/panels/layer_bar/layer_bar.hpp"
#include "ui/panels/models_panel/models_panel.hpp"
#include "ui/panels/panel_registry.hpp"
#include "ui/panels/print_panel/print_panel.hpp"
#include "ui/panels/section_panel/section_panel.hpp"
#include "ui/panels/settings_panel/settings_panel.hpp"
#include "ui/panels/side_dock/side_dock.hpp"
#include "ui/panels/tasks_panel/tasks_panel.hpp"
#include "ui/toolbars/toolbar_registry.hpp"

#include <algorithm>
#include <array>
#include <filesystem>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <wx/app.h>
#include <wx/iconbndl.h>
#include <wx/image.h>
#include <wx/msgdlg.h>
#include <wx/numdlg.h>
#include <wx/tglbtn.h>
#include <wx/weakref.h>

using ui::framework::wx::locale::tr;
using ui::framework::wx::theme::ThemeManager;

namespace ui::windows
{
    namespace
    {
        // Window managers pick the closest size for the title bar, taskbar and
        // alt-tab, so provide the usual ones instead of a single huge bitmap.
        wxIconBundle makeIconBundle(const wxImage& source)
        {
            wxIconBundle bundle;
            for (const int size : {16, 24, 32, 48, 64, 128, 256})
            {
                wxIcon icon;
                icon.CopyFromBitmap(wxBitmap(source.Scale(size, size, wxIMAGE_QUALITY_HIGH)));
                bundle.AddIcon(icon);
            }
            return bundle;
        }
    } // namespace

    MainWindow::MainWindow()
        : BaseWindow(nullptr, wxID_ANY, "Splinter3D",
                     wxDefaultPosition, wxSize(1270, 720))
    {
        if (const wxImage logo = ui::framework::wx::assets::picture("icons/logo_borderless.png"); logo.IsOk())
            SetIcons(makeIconBundle(logo));
        InitializeAll();
        ThemeManager::get().apply(this);
    }

    void MainWindow::InitMenuBarEntry(wxMenuBar* menuBar, const int menuId, const wxString& title)
    {
        using ui::menus::MenuRegistry;

        auto* menu = MenuRegistry::getInstance().Create(menuId);
        if (menu != nullptr)
        {
            menuBar->Append(menu, title);
        }
    }

    void MainWindow::InitMenuBar()
    {
        using ui::menus::MenuRegistry;

        auto* menuBar = new wxMenuBar();

        InitMenuBarEntry(menuBar, ui::framework::wx::ids::menus::kFile, tr("menu.file.title"));
        InitMenuBarEntry(menuBar, ui::framework::wx::ids::menus::kEdit, tr("menu.edit.title"));

        SetMenuBar(menuBar);
    }

    namespace
    {
        // The most copies one duplication makes (each is a model to draw).
        constexpr int kMaxCopies = 100;

        wxString Version()
        {
            wxString version = wxString::FromUTF8(std::string(platform::utils::kVersion));
            if constexpr (!platform::utils::kReleaseBuild)
                version += " " + tr("window.status.dev_build");
            return version;
        }
    } // namespace

    void MainWindow::InitStatusBar()
    {
        CreateStatusBar();
        ShowReady();
    }

    void MainWindow::InitLayout()
    {
        // Must run before InitToolBars()/InitPanels() so layout_ already
        // exists when those hooks want to place something into it.
        layout_ = std::unique_ptr<ui::layouts::BaseLayout>(
            ui::layouts::LayoutRegistry::getInstance()
                .Create(ui::framework::wx::ids::layouts::kMain, this));
    }

    void MainWindow::InitToolBars()
    {
        using ui::toolbars::ToolBarRegistry;

        auto* toolbar = ToolBarRegistry::getInstance().Create(
            ui::framework::wx::ids::toolbars::kTransform, this);

        if (toolbar != nullptr && layout_ != nullptr)
        {
            layout_->AddTop(toolbar);
            transform_toolbar_ = dynamic_cast<ui::toolbars::TransformToolbar*>(toolbar);
        }
    }

    void MainWindow::InitPanels()
    {
        using ui::panels::PanelRegistry;

        auto* modelViewer = PanelRegistry::getInstance().Create(
            ui::framework::wx::ids::panels::kModelViewer, this);

        if (modelViewer != nullptr && layout_ != nullptr)
        {
            layout_->AddCenter(modelViewer);
            model_viewer_ = dynamic_cast<ui::framework::occt::ModelViewerPanel*>(modelViewer);
        }

        // Right of the viewer: a strip of buttons opening side pages.
        side_dock_ = dynamic_cast<ui::panels::SideDock*>(
            PanelRegistry::getInstance().Create(ui::framework::wx::ids::panels::kSideDock, this));
        if (side_dock_ != nullptr && layout_ != nullptr)
            layout_->AddRight(side_dock_);

        // Opens by itself while tasks run (unless turned off in the settings),
        // unless already opened by hand.
        platform::settings::SettingsRegistry::getInstance().add(
            {kTasksAutoOpenSetting, "settings.section.general", "settings.tasks.auto_open", "", platform::settings::Kind::Toggle, "1", {}});
        platform::settings::SettingsRegistry::getInstance().add(
            {kConfirmDeleteSetting, "settings.section.general", "settings.models.confirm_delete", "", platform::settings::Kind::Toggle, "1", {}});
        if (side_dock_ != nullptr && model_viewer_ != nullptr)
        {
            InitModelsPage();
            InitEditPage();
            InitSectionPage();
            InitPrintPage();
            InitTasksPage();
            InitAssemblyBar();
            InitLayerBar();
        }
        if (side_dock_ != nullptr)
            InitSettingsPage();

        Layout();
    }

    void MainWindow::InitModelsPage()
    {
        ui::panels::ModelsPanel::Actions actions;
        actions.names         = [this] { return model_viewer_->GetModelNames(); };
        actions.visibility    = [this] { return model_viewer_->GetModelVisibility(); };
        actions.selected      = [this] { return model_viewer_->GetSelectedIndices(); };
        actions.setVisibility = [this](int index, bool visible) {
            model_viewer_->SetModelVisibility(index, visible);
            SyncSectionTargets();
        };
        actions.remove         = [this](int index) { DeleteModels({index}); };
        actions.focus          = [this](int index) { model_viewer_->FocusModel(index); };
        actions.select         = [this](const std::vector<int>& indices) { model_viewer_->Select(indices); };
        actions.toggleSelected = [this](int index) { model_viewer_->ToggleSelected(index); };
        actions.hide           = [this](const std::vector<int>& indices) { HideModels(indices); };
        actions.removeMany     = [this](std::vector<int> indices) { DeleteModels(std::move(indices)); };
        actions.showOnly       = [this](const std::vector<int>& indices) { ShowOnlyModels(indices); };
        actions.duplicate      = [this](const std::vector<int>& indices) { DuplicateModels(indices); };
        actions.unite          = [this](const std::vector<int>& indices) { UniteModels(indices); };
        actions.showAll        = [this] { ShowAllModels(); };
        models_panel_          = new ui::panels::ModelsPanel(side_dock_, std::move(actions));
        side_dock_->AddPage(models_panel_, ui::icons::MakeIcon(ui::icons::modelsSvg), tr("models.title"));
    }

    void MainWindow::InitEditPage()
    {
        using application::service::ModelId;
        using application::service::SceneService;
        using ui::framework::occt::ModelViewerPanel;

        ui::panels::EditPanel::Actions actions;
        actions.selected = [this] {
            std::vector<ui::panels::EditPanel::Part> parts;
            const auto                               ids   = model_viewer_->GetModelIds();
            const auto                               names = model_viewer_->GetModelNames();
            std::ranges::transform(model_viewer_->GetSelectedIndices(), std::back_inserter(parts), [&](int index) {
                const auto at = static_cast<std::size_t>(index);
                return ui::panels::EditPanel::Part{ids.at(at), names.at(at)};
            });
            return parts;
        };
        actions.bounds = [this](const std::vector<ModelId>& models) {
            const auto       all = model_viewer_->GetModelIds();
            std::vector<int> indices;
            for (std::size_t i = 0; i < all.size(); ++i)
                if (models.empty() || std::ranges::find(models, all[i]) != models.end())
                    indices.push_back(static_cast<int>(i));
            return model_viewer_->GetBounds(indices);
        };
        actions.edit   = [this](const ModelViewerPanel::MakeTask& make) { model_viewer_->Edit(make); };
        actions.mirror = [this](std::size_t axis) { model_viewer_->MirrorModels(ModelViewerPanel::kSelectionTarget, axis); };
        actions.select = [this](const std::vector<ModelId>& models) {
            model_viewer_->ClearSelection();
            SelectAlso(models);
        };
        actions.pick       = [this](ModelViewerPanel::PickCallback picked) { model_viewer_->SetPickTool(std::move(picked)); };
        actions.showPoints = [this](const std::vector<application::service::Vec3>& points) { model_viewer_->ShowPoints(points); };
        actions.setAside   = [this](std::optional<ModelId> model) { model_viewer_->SetAside(model); };
        edit_panel_        = new ui::panels::EditPanel(side_dock_, std::move(actions));
        side_dock_->AddPage(edit_panel_, ui::icons::MakeIcon(ui::icons::editSvg), tr("edit.title"));
    }

    namespace
    {
        // What the page does with what was split.
        void addAssemblyActions(ui::panels::SectionPanel::Actions& actions, ui::framework::occt::ModelViewerPanel* viewer)
        {
            actions.playAssembly  = [viewer](const application::tasks::SplitHistory& history) { return viewer->PlayAssembly(history); };
            actions.viewAssembled = [viewer](bool shown, const application::tasks::SplitHistory& history) {
                if (shown)
                    return viewer->ShowAssembled(history);
                viewer->EndAssembly();
                return true;
            };
            actions.saveGuide = [viewer](const ui::panels::SectionPanel::AssemblyPlans& plans) { viewer->saveGuide(plans); };
        }
    } // namespace

    void MainWindow::InitSectionPage()
    {
        using application::tasks::SectionOptions;
        using application::tasks::SectionReport;

        ui::panels::SectionPanel::Actions actions;
        const auto                        split = [this](const std::vector<int>& indices, const SectionOptions& options) {
            // Weak: tasks cancelled while the window goes are told too.
            return model_viewer_->SplitModels(indices, options,
                                              [this, page = wxWeakRef<ui::panels::SectionPanel>(section_panel_)](const std::optional<SectionReport>& report) {
                                                  if (page)
                                                      page->ShowResult(report);
                                                  if (report)
                                                      SelectAlso(report->all()); // ready to be moved, or exported
                                              });
        };
        actions.split        = [this, split](const SectionOptions& options) { return split(SectionTargets(), options); };
        actions.cut          = [this, split](const SectionOptions& options) { return split(model_viewer_->ModelsAcross(*options.plane, SectionTargets()), options); };
        actions.splitStatus  = [this] { return model_viewer_->GetSplitStatus(); };
        actions.targetBounds = [this] { return model_viewer_->GetBounds(SectionTargets()); };
        actions.showPlane    = [this](const application::service::CutPlacement* placement, const application::service::Box3& box) {
            if (placement != nullptr)
                model_viewer_->ShowCutPlane(*placement, box);
            else
                model_viewer_->HideCutPlane();
        };
        actions.knownModels = [this] { return model_viewer_->GetKnownModelIds(); };
        actions.exportParts = [this] { model_viewer_->saveParts(SectionTargets()); };
        addAssemblyActions(actions, model_viewer_);
        actions.placeLoads = [this](application::service::LoadTool tool, application::service::ForceDirection direction, double newtons) {
            model_viewer_->SetLoadTool(tool, direction, newtons);
        };
        actions.loads      = [this] { return model_viewer_->GetLoads(); };
        actions.setNewtons = [this](const ui::panels::SectionPanel::LoadRow& row, double newtons) { model_viewer_->SetLoadNewtons(row, newtons); };
        actions.removeLoad = [this](const ui::panels::SectionPanel::LoadRow& row) { model_viewer_->RemoveLoad(row); };
        actions.editLoad   = [this](const ui::panels::SectionPanel::LoadRow& row, std::optional<application::service::ForceDirection> way, double newtons) {
            model_viewer_->EditLoad(row, way, newtons);
        };
        actions.moveLoad = [this](const ui::panels::SectionPanel::LoadRow* row) {
            if (row != nullptr)
                model_viewer_->MoveLoad(*row);
            else
                model_viewer_->SetPickTool({});
        };
        actions.showStrain = [this](bool shown, bool weight) {
            if (!shown)
                model_viewer_->HideStrain();
            else
                model_viewer_->ShowStrain(weight, [page = wxWeakRef<ui::panels::SectionPanel>(section_panel_)](const application::tasks::StrainReport& report) {
                    if (page)
                        page->ShowStrain(report);
                });
        };
        section_panel_ = new ui::panels::SectionPanel(side_dock_, Printer(), std::move(actions));
        FollowViewer();
        model_viewer_->UsePrinter(Printer().volume);
        side_dock_->AddPage(section_panel_, ui::icons::MakeIcon(ui::icons::sectionSvg), tr("section.title"));
    }

    void MainWindow::FollowViewer()
    {
        model_viewer_->SetOnCutPlaneDragged([page = &section_panel_](const application::service::Vec3& through) {
            if (*page != nullptr)
                (*page)->MovePlane(through);
        });
        model_viewer_->SetOnLoadsChanged([page = &section_panel_] {
            if (*page != nullptr)
                (*page)->RefreshLoads();
        });
    }

    void MainWindow::InitAssemblyBar()
    {
        if (layout_ == nullptr)
            return;
        assembly_bar_ = new ui::panels::AssemblyBar(this, {.show   = [this] { return model_viewer_->GetAssembly(); },
                                                           .change = [this](const std::function<void(application::service::AssemblyShow&)>& change) { model_viewer_->ChangeAssembly(change); },
                                                           .close  = [this] { model_viewer_->EndAssembly(); }});
        layout_->AddBottom(assembly_bar_);
        model_viewer_->SetOnAssemblyChanged([this] {
            assembly_bar_->Follow();
            if (section_panel_ != nullptr)
                section_panel_->ShowAssembled(model_viewer_->IsAssembledShown());
        });
    }

    void MainWindow::InitLayerBar()
    {
        using ui::panels::LayerBar;
        if (layout_ == nullptr)
            return;
        LayerBar::Actions actions;
        actions.shown = [this] { return model_viewer_->GetLayers(); };
        actions.show  = [this](std::size_t plate, std::size_t layer) { model_viewer_->ShowLayer(plate, layer); };
        actions.only  = [this](const application::service::ChosenModels& models) { model_viewer_->ShowLayersOf(models); };
        actions.popUp = [this](wxMenu& menu) {
            if (pop_up_)
                pop_up_(menu);
            return pop_up_ != nullptr;
        };
        actions.save  = [this] { SaveLayers(); };
        actions.close = [this] { model_viewer_->EndLayers(); };
        layer_bar_    = new LayerBar(this, std::move(actions));
        layout_->AddBottom(layer_bar_);
        model_viewer_->SetOnLayersChanged([this] {
            layer_bar_->Follow();
            if (print_panel_ != nullptr && !model_viewer_->GetLayers())
                print_panel_->ForgetSliced();
        });
    }

    void MainWindow::SaveLayers()
    {
        model_viewer_->saveLayers([page = wxWeakRef<ui::panels::PrintPanel>(print_panel_)](const application::tasks::PrintReport& report) {
            if (page)
                page->ShowResult(report);
        });
    }

    application::service::ChosenPrinter MainWindow::Printer() const
    {
        return transform_toolbar_ != nullptr ? transform_toolbar_->GetPrinterPicker()->GetChosen() : application::service::ChosenPrinter{};
    }

    void MainWindow::FollowPrinter()
    {
        transform_toolbar_->GetPrinterPicker()->SetOnChanged([this](const application::service::ChosenPrinter& printer) {
            model_viewer_->UsePrinter(printer.volume);
            if (section_panel_ != nullptr)
                section_panel_->UsePrinter(printer);
            if (print_panel_ != nullptr)
                print_panel_->UsePrinter(printer); // which forgets what was sliced
        });
    }

    void MainWindow::InitPrintPage()
    {
        using application::service::PrintSettings;
        ui::panels::PrintPanel::Actions actions;
        actions.save = [this](const PrintSettings& settings) {
            if (model_viewer_->GetLayers()) // it is what would be sliced again
            {
                SaveLayers();
                return;
            }
            model_viewer_->savePrint(SectionTargets(), settings, [page = wxWeakRef<ui::panels::PrintPanel>(print_panel_)](const application::tasks::PrintReport& report) {
                if (page)
                    page->ShowResult(report);
            });
        };
        actions.preview = [this](const PrintSettings& settings) {
            if (transform_toolbar_ != nullptr)
                transform_toolbar_->CloseActiveTool(); // there is nothing to move meanwhile
            model_viewer_->PreviewLayers(SectionTargets(), settings, [page = wxWeakRef<ui::panels::PrintPanel>(print_panel_)](const std::shared_ptr<const application::service::SlicedPrint>& print, const std::string& why) {
                if (page)
                    page->ShowSliced(print.get(), why);
            });
        };
        actions.changed = [this] {
            model_viewer_->EndLayers();
            model_viewer_->RefreshStrain();
        };
        print_panel_ = new ui::panels::PrintPanel(side_dock_, Printer(), std::move(actions));
        side_dock_->AddPage(print_panel_, ui::icons::MakeIcon(ui::icons::printSvg), tr("print.title"));
        model_viewer_->SetPrintSettings([page = wxWeakRef<ui::panels::PrintPanel>(print_panel_)] { return page ? page->GetSettings() : application::service::PrintSettings{}; });
    }

    void MainWindow::InitTasksPage()
    {
        auto* tasksPanel = ui::panels::PanelRegistry::getInstance().Create(ui::framework::wx::ids::panels::kTasks, side_dock_);
        tasks_panel_     = dynamic_cast<ui::panels::TasksPanel*>(tasksPanel);
        if (tasks_panel_ == nullptr)
            return;
        side_dock_->AddPage(tasks_panel_, ui::icons::MakeIcon(ui::icons::tasksSvg), tr("tasks.title"));
        tasks_panel_->SetOnBusyChanged([this](bool busy) {
            if (busy && platform::settings::SettingsRegistry::getInstance().isOn(kTasksAutoOpenSetting))
                side_dock_->RequestOpen(tasks_panel_);
            else
                side_dock_->ReleaseOpen(tasks_panel_);
        });
        tasks_panel_->attach(model_viewer_->tasks());
    }

    void MainWindow::InitSettingsPage()
    {
        settings_panel_ = dynamic_cast<ui::panels::SettingsPanel*>(
            ui::panels::PanelRegistry::getInstance().Create(ui::framework::wx::ids::panels::kSettings, side_dock_));
        if (settings_panel_ != nullptr)
            side_dock_->AddPage(settings_panel_, ui::icons::MakeIcon(ui::icons::settingsSvg), tr("settings.title"));
    }

    void MainWindow::BindEvents()
    {
        if (model_viewer_ != nullptr && transform_toolbar_ != nullptr)
            BindViewerToToolbar();

        ui::framework::wx::events::EventManager::Callbacks callbacks;
        AddFileCallbacks(callbacks);
        AddEditCallbacks(callbacks);
        callbacks.onModelsPanel      = [this] { ToggleDockPage(models_panel_); };
        callbacks.onSectionPanel     = [this] { ToggleDockPage(section_panel_); };
        callbacks.onPrintPanel       = [this] { ToggleDockPage(print_panel_); };
        callbacks.onEditPanel        = [this] { ToggleDockPage(edit_panel_); };
        callbacks.onTasksPanel       = [this] { ToggleDockPage(tasks_panel_); };
        callbacks.onSettingsPanel    = [this] { ToggleDockPage(settings_panel_); };
        callbacks.onTransformChanged = [this] { ApplyTransform(); };
        if (transform_toolbar_ != nullptr)
        {
            callbacks.transformControls = {
                transform_toolbar_->GetMoveX(),
                transform_toolbar_->GetMoveY(),
                transform_toolbar_->GetMoveZ(),
                transform_toolbar_->GetRotateX(),
                transform_toolbar_->GetRotateY(),
                transform_toolbar_->GetRotateZ()};
        }

        event_manager_ = std::make_unique<ui::framework::wx::events::EventManager>(
            this,
            std::move(callbacks));
        event_manager_->bindAll();

        Bind(wxEVT_CLOSE_WINDOW, &MainWindow::OnClose, this);

        language_subscription_ = platform::settings::SettingsRegistry::getInstance().subscribe(
            platform::locale::kLanguageSetting, [this](const std::string& /*language*/) { CallAfter([this] { OfferReload(); }); });
        theme_subscription_ = platform::settings::SettingsRegistry::getInstance().subscribe(
            ui::framework::wx::theme::kThemeSetting, [this](const std::string& /*theme*/) { CallAfter([this] { OnThemeChosen(); }); });
    }

    void MainWindow::BindViewerToToolbar()
    {
        FollowPrinter();
        // The Workshop button is the setting of the same name.
        auto&       settings = platform::settings::SettingsRegistry::getInstance();
        auto* const button   = transform_toolbar_->GetSceneButton();
        button->SetValue(settings.isOn(ui::framework::occt::kWorkshopSetting));
        button->Bind(wxEVT_TOGGLEBUTTON, [button](wxCommandEvent&) {
            platform::settings::SettingsRegistry::getInstance().set(ui::framework::occt::kWorkshopSetting, button->GetValue() ? "1" : "0");
        });
        workshop_subscription_ = settings.subscribe(ui::framework::occt::kWorkshopSetting, [button](const std::string& value) { button->SetValue(value == "1"); });

        model_viewer_->SetOnModelStateChanged([this](bool hasModel) { OnModelsChanged(hasModel); });

        // The dropdown and the viewport selection are one and the same.
        transform_toolbar_->SetOnTargetChanged([this](int index) {
            if (index >= 0)
            {
                model_viewer_->SelectOnly(index);
                SyncTargetToSelection();
            }
            else if (index == application::service::SceneService::kAllModels)
                model_viewer_->ClearSelection();
            SyncTransformFields();
            UpdateGizmoState();
        });
        model_viewer_->SetOnSelectionChanged([this] {
            if (models_panel_ != nullptr)
                models_panel_->ShowSelection();
            SyncSectionTargets();
            SyncTargetToSelection();
            SyncTransformFields();
            UpdateGizmoState();
        });
        model_viewer_->SetOnBackgroundClicked([this] { transform_toolbar_->CloseActiveTool(); });
        // Once the click is over: a menu waits for a choice.
        model_viewer_->SetOnModelClicked([this](application::service::ModelId id) { CallAfter([this, id] { OfferActions(id); }); });

        transform_toolbar_->SetOnActiveToolChanged(
            [this](ui::toolbars::TransformToolbar::ActiveTool tool) {
                if (tool != ui::toolbars::TransformToolbar::ActiveTool::None)
                    model_viewer_->EndLayers(); // it is for the models
                SyncSize();
                SyncPaintTool();
                UpdateGizmoState();
            });
        transform_toolbar_->GetPaint()->SetOnChanged([this] { SyncPaintTool(); });
        transform_toolbar_->GetPaint()->SetOnCleared([this] { model_viewer_->ClearPaint(transform_toolbar_->GetTargetIndex()); });
        transform_toolbar_->GetScale()->SetOnScaled([this](const std::array<double, 3>& factors) {
            model_viewer_->ScaleModels(transform_toolbar_->GetTargetIndex(), factors);
        });

        model_viewer_->SetOnGizmoChanged([this] {
            SyncTransformFields();
            SyncSectionTargets();
        });
    }

    void MainWindow::OnModelsChanged(bool hasModel)
    {
        wxArrayString names;
        for (const auto& name : model_viewer_->GetModelNames())
            names.Add(name);
        transform_toolbar_->SetTargets(names);
        SyncTargetToSelection();
        transform_toolbar_->SetEnabled(hasModel);
        if (hasModel && reopen_tool_ != ui::toolbars::TransformToolbar::ActiveTool::None)
            transform_toolbar_->OpenTool(std::exchange(reopen_tool_, ui::toolbars::TransformToolbar::ActiveTool::None));
        SyncTransformFields();
        UpdateGizmoState();
        if (models_panel_ != nullptr)
            models_panel_->RefreshModelRows();
        if (section_panel_ != nullptr)
        {
            section_panel_->RefreshLoads();
            section_panel_->ShowModels(model_viewer_->GetModelIds());
        }
        SyncSectionTargets();
        if (const auto ids = model_viewer_->GetModelIds(); united_ && std::ranges::find(ids, *united_) == ids.end())
            ShowReady(); // undone, or gone
    }

    void MainWindow::AddFileCallbacks(ui::framework::wx::events::EventManager::Callbacks& callbacks)
    {
        callbacks.onNew = [this] {
            if (model_viewer_ != nullptr)
                model_viewer_->newFile();
        };
        callbacks.onOpen = [this] {
            if (model_viewer_ != nullptr)
                model_viewer_->openFile();
        };
        callbacks.onSave = [this] {
            if (model_viewer_ != nullptr)
                model_viewer_->saveFile();
        };
        callbacks.onExit = [this] { Close(); };
    }

    void MainWindow::AddEditCallbacks(ui::framework::wx::events::EventManager::Callbacks& callbacks)
    {
        callbacks.onUndo = [this] {
            if (model_viewer_ != nullptr)
                model_viewer_->Undo();
        };
        callbacks.onRedo = [this] {
            if (model_viewer_ != nullptr)
                model_viewer_->Redo();
        };
        callbacks.canUndo              = [this] { return model_viewer_ != nullptr && model_viewer_->CanUndo(); };
        callbacks.canRedo              = [this] { return model_viewer_ != nullptr && model_viewer_->CanRedo(); };
        callbacks.onDeleteSelection    = [this] { return OnSelection([this](std::vector<int> indices) { DeleteModels(std::move(indices)); }); };
        callbacks.onHideSelection      = [this] { return OnSelection([this](const std::vector<int>& indices) { HideModels(indices); }); };
        callbacks.onDuplicateSelection = [this] { return OnSelection([this](const std::vector<int>& indices) { DuplicateModels(indices); }); };
        callbacks.onUniteSelection     = [this] {
            bool united = false;
            OnSelection([&](const std::vector<int>& indices) { united = UniteModels(indices); });
            return united;
        };
        callbacks.onSelectAll = [this] { return SelectAllShown(); };
        callbacks.onDeselect  = [this] { return Deselect(); };
    }

    bool MainWindow::OnSelection(const std::function<void(std::vector<int>)>& action)
    {
        if (model_viewer_ == nullptr || model_viewer_->GetSelectedIndices().empty())
            return false;
        action(model_viewer_->GetSelectedIndices());
        return true;
    }

    std::vector<int> MainWindow::SectionTargets() const
    {
        std::vector<int> targets = model_viewer_->GetSelectedIndices();
        if (!targets.empty())
            return targets;
        const auto visibility = model_viewer_->GetModelVisibility();
        for (std::size_t index = 0; index < visibility.size(); ++index)
            if (visibility[index])
                targets.push_back(static_cast<int>(index));
        return targets;
    }

    void MainWindow::SyncSectionTargets()
    {
        model_viewer_->KeepLayersOf(SectionTargets());
        if (section_panel_ != nullptr)
            section_panel_->SetTargetCount(SectionTargets().size());
        if (print_panel_ != nullptr)
            print_panel_->SetTargetCount(SectionTargets().size());
        if (edit_panel_ != nullptr)
            edit_panel_->RefreshSelection();
    }

    void MainWindow::SelectAlso(const std::vector<application::service::ModelId>& ids)
    {
        std::vector<int> selected = model_viewer_->GetSelectedIndices();
        const auto       all      = model_viewer_->GetModelIds();
        for (const auto id : ids)
            if (const auto found = std::ranges::find(all, id); found != all.end())
                selected.push_back(static_cast<int>(found - all.begin()));
        model_viewer_->Select(selected);
    }

    bool MainWindow::SelectAllShown()
    {
        // In a text field, it selects the text (a read-only combo box has none).
        if (ui::framework::wx::events::isTypingField(wxWindow::FindFocus()) || model_viewer_ == nullptr)
            return false;
        // Hidden models too only when the models page's "include hidden" is on.
        const bool       includeHidden = platform::settings::SettingsRegistry::getInstance().isOn(ui::panels::kIncludeHiddenSetting);
        const auto       visibility    = model_viewer_->GetModelVisibility();
        std::vector<int> all;
        for (std::size_t index = 0; index < visibility.size(); ++index)
            if (includeHidden || visibility[index])
                all.push_back(static_cast<int>(index));
        if (all.empty())
            return false;
        model_viewer_->Select(all);
        return true;
    }

    bool MainWindow::Deselect()
    {
        const bool toolOpen = transform_toolbar_ != nullptr &&
                              transform_toolbar_->GetActiveTool() != ui::toolbars::TransformToolbar::ActiveTool::None;
        const bool selected = model_viewer_ != nullptr && !model_viewer_->GetSelectedIndices().empty();
        if (edit_panel_ != nullptr && edit_panel_->EndTool())
            return true; // what is selected stays: joints are placed on it
        if (section_panel_ != nullptr && section_panel_->EndMove())
            return true;
        if (toolOpen)
            transform_toolbar_->CloseActiveTool();
        if (selected)
            model_viewer_->ClearSelection();
        return toolOpen || selected;
    }

    void MainWindow::OfferReload()
    {
        using platform::locale::LocaleManager;
        const std::string language =
            LocaleManager::resolve(platform::settings::SettingsRegistry::getInstance().get(platform::locale::kLanguageSetting));
        if (language == LocaleManager::get().getLanguage())
            return;

        const std::size_t pending = model_viewer_ != nullptr ? model_viewer_->tasks().pending() : 0;
        if (confirm_reload_)
        {
            if (confirm_reload_(pending) && pending == 0)
                Reload();
            return;
        }
        if (pending > 0)
        {
            wxMessageDialog dialog(this, tr("window.language.busy", {{"count", wxString::Format("%zu", pending)}}),
                                   tr("window.language.title"), wxOK | wxICON_INFORMATION);
            dialog.ShowModal();
            return;
        }
        wxMessageDialog dialog(this, tr("window.language.message"), tr("window.language.title"),
                               wxYES_NO | wxYES_DEFAULT | wxICON_QUESTION);
        dialog.SetYesNoLabels(tr("window.language.reload"), tr("window.language.later"));
        if (dialog.ShowModal() == wxID_YES)
            Reload();
    }

    void MainWindow::OnThemeChosen()
    {
        auto& theme = ThemeManager::get();
        if (theme.isAsSet())
            return;
        const std::size_t pending = model_viewer_ != nullptr ? model_viewer_->tasks().pending() : 0;
        if (pending == 0 && theme.restart())
            Reload();
        else if (confirm_reload_)
            (void) confirm_reload_(pending);
        else
            wxMessageBox(tr("window.theme.next_start"), tr("window.theme.title"), wxOK | wxICON_INFORMATION, this);
    }

    void MainWindow::Reload()
    {
        using platform::locale::LocaleManager;
        LocaleManager::get().setLanguage(
            LocaleManager::resolve(platform::settings::SettingsRegistry::getInstance().get(platform::locale::kLanguageSetting)));

        auto* reloaded = new MainWindow();
        reloaded->SetSize(GetRect());
        if (IsMaximized())
            reloaded->Maximize();
        if (transform_toolbar_ != nullptr)
            reloaded->reopen_tool_ = transform_toolbar_->GetActiveTool();
        if (model_viewer_ != nullptr && reloaded->model_viewer_ != nullptr)
            reloaded->model_viewer_->AdoptModels(model_viewer_->SnapshotModels());
        reloaded->Show();
        if (IsFullScreen())
            reloaded->ShowFullScreen(true);

        if (side_dock_ != nullptr && reloaded->side_dock_ != nullptr)
        {
            if (side_dock_->IsClosedByHand())
                reloaded->side_dock_->Close();
            const wxWindow* const page = side_dock_->CurrentPage();
            if (page != nullptr && page == settings_panel_ && reloaded->settings_panel_ != nullptr)
            {
                reloaded->side_dock_->Open(reloaded->settings_panel_);
                reloaded->CallAfter([reloaded, start = settings_panel_->GetViewStart()] {
                    reloaded->settings_panel_->Scroll(start);
                });
            }
            else if (page != nullptr && page == tasks_panel_ && side_dock_->IsOpenedManually() && reloaded->tasks_panel_ != nullptr)
                reloaded->side_dock_->Open(reloaded->tasks_panel_);
            else if (page != nullptr && page == models_panel_ && reloaded->models_panel_ != nullptr)
                reloaded->side_dock_->Open(reloaded->models_panel_);
            else if (page != nullptr && page == section_panel_ && reloaded->section_panel_ != nullptr)
                reloaded->side_dock_->Open(reloaded->section_panel_);
            else if (page != nullptr && page == edit_panel_ && reloaded->edit_panel_ != nullptr)
                reloaded->side_dock_->Open(reloaded->edit_panel_);
            else if (page != nullptr && page == print_panel_ && reloaded->print_panel_ != nullptr)
                reloaded->side_dock_->Open(reloaded->print_panel_);
        }
        wxTheApp->SetTopWindow(reloaded);
        Destroy();
    }

    void MainWindow::OnClose(wxCloseEvent& event)
    {
        if (model_viewer_ != nullptr)
        {
            auto&             tasks   = model_viewer_->tasks();
            const std::size_t pending = tasks.pending();
            // A forced close (e.g. a signal) can't be refused: cancel without asking.
            if (pending > 0 && event.CanVeto())
            {
                bool quit = false;
                if (confirm_quit_)
                    quit = confirm_quit_(pending);
                else
                {
                    wxMessageDialog dialog(
                        this, tr("window.quit.message", {{"count", wxString::Format("%zu", pending)}}),
                        tr("window.quit.title"), wxYES_NO | wxNO_DEFAULT | wxICON_QUESTION);
                    dialog.SetYesNoLabels(tr("window.quit.confirm"), tr("window.quit.keep"));
                    quit = dialog.ShowModal() == wxID_YES;
                }
                if (!quit)
                {
                    event.Veto();
                    return;
                }
            }
            tasks.cancelAllAndWait();
        }
        event.Skip();
    }

#if defined(SPLINTER3D_TESTING)
    void MainWindow::SetConfirmQuit(std::function<bool(std::size_t pending)> confirm)
    {
        confirm_quit_ = std::move(confirm);
    }

    void MainWindow::SetConfirmDelete(std::function<bool(const wxString& title, const wxString& message)> confirm)
    {
        confirm_delete_ = std::move(confirm);
    }

    void MainWindow::SetConfirmReload(std::function<bool(std::size_t pending)> confirm)
    {
        confirm_reload_ = std::move(confirm);
    }

    void MainWindow::SetPopUp(std::function<void(wxMenu& menu)> popUp)
    {
        pop_up_ = std::move(popUp);
    }

    void MainWindow::SetAskCopies(std::function<std::optional<int>(std::size_t models)> ask)
    {
        ask_copies_ = std::move(ask);
    }
#endif

    void MainWindow::DeleteModels(std::vector<int> indices)
    {
        if (model_viewer_ == nullptr)
            return;
        const auto names = model_viewer_->GetModelNames();
        std::erase_if(indices, [&](int index) { return index < 0 || static_cast<std::size_t>(index) >= names.size(); });
        std::ranges::sort(indices);
        const auto duplicates = std::ranges::unique(indices);
        indices.erase(duplicates.begin(), duplicates.end());
        if (indices.empty())
            return;

        // By id: the dialog runs events, and a removal landing meanwhile
        // shifts the indices.
        const auto                                 allIds = model_viewer_->GetModelIds();
        std::vector<application::service::ModelId> ids(indices.size());
        std::ranges::transform(indices, ids.begin(), [&](int index) { return allIds[static_cast<std::size_t>(index)]; });

        if (platform::settings::SettingsRegistry::getInstance().isOn(kConfirmDeleteSetting))
        {
            const wxString message =
                indices.size() == 1
                    ? tr("dialogs.delete_model.one", {{"name", names[static_cast<std::size_t>(indices.front())]}})
                    : tr("dialogs.delete_model.many", {{"count", wxString::Format("%zu", indices.size())}});
            const wxString title     = tr(indices.size() == 1 ? "dialogs.delete_model.title_one" : "dialogs.delete_model.title_many");
            bool           confirmed = false;
            if (confirm_delete_)
                confirmed = confirm_delete_(title, message);
            else
            {
                wxMessageDialog dialog(this, message, title, wxYES_NO | wxNO_DEFAULT | wxICON_WARNING);
                dialog.SetYesNoLabels(tr("dialogs.delete_model.confirm"), tr("dialogs.delete_model.cancel"));
                confirmed = dialog.ShowModal() == wxID_YES;
            }
            if (!confirmed)
                return;
        }

        // Last first: a removal can apply at once and shift the models after it.
        std::vector<int> current;
        const auto       nowIds = model_viewer_->GetModelIds();
        for (const auto id : ids)
            if (const auto found = std::ranges::find(nowIds, id); found != nowIds.end())
                current.push_back(static_cast<int>(found - nowIds.begin()));
        std::ranges::sort(current);
        model_viewer_->RemoveModels(current);
        model_viewer_->ClearSelection();
    }

    void MainWindow::HideModels(const std::vector<int>& indices)
    {
        if (model_viewer_ == nullptr)
            return;
        for (const int index : indices)
            model_viewer_->SetModelVisibility(index, false);
        if (models_panel_ != nullptr)
            models_panel_->RefreshModelRows();
        SyncSectionTargets();
    }

    void MainWindow::DuplicateModels(const std::vector<int>& indices)
    {
        if (model_viewer_ == nullptr || indices.empty())
            return;
        std::optional<int> copies;
        if (ask_copies_)
            copies = ask_copies_(indices.size());
        else
        {
            wxNumberEntryDialog dialog(this, tr("dialogs.duplicate.message"), tr("dialogs.duplicate.prompt"),
                                       tr(indices.size() == 1 ? "dialogs.duplicate.title_one" : "dialogs.duplicate.title_many"),
                                       1, 1, kMaxCopies);
            if (dialog.ShowModal() == wxID_OK)
                copies = static_cast<int>(dialog.GetValue());
        }
        if (!copies || *copies < 1)
            return;
        model_viewer_->Select(model_viewer_->DuplicateModels(indices, std::min(*copies, kMaxCopies)));
    }

    bool MainWindow::UniteModels(const std::vector<int>& indices)
    {
        using application::tasks::UnionReport;
        if (model_viewer_ == nullptr || indices.size() < 2)
            return false;
        const auto count  = wxString::Format("%zu", indices.size());
        const auto before = GetStatusBar()->GetStatusText();
        SetStatusText(tr("union.running", {{"count", count}}));
        // Weak: a task cancelled while the window goes is told too.
        const bool started = model_viewer_->UniteModels(indices, [this, count = count, window = wxWeakRef<MainWindow>(this)](const std::optional<UnionReport>& report) {
            if (!window)
                return;
            if (!report)
            {
                united_.reset();
                SetStatusText(tr("union.failed"));
                return;
            }
            united_ = report->model;
            SetStatusText(tr(report->solids > 1 ? "union.result_apart" : "union.result",
                             {{"name", wxString::FromUTF8(report->name)}, {"count", count}, {"solids", wxString::Format("%zu", report->solids)}}));
            SelectAlso({report->model});
        });
        if (!started)
            SetStatusText(before);
        return started;
    }

    void MainWindow::ShowReady()
    {
        united_.reset();
        SetStatusText(tr("window.status.ready", {{"version", Version()}}));
    }

    void MainWindow::ShowAllModels()
    {
        if (model_viewer_ == nullptr)
            return;
        const auto visibility = model_viewer_->GetModelVisibility();
        for (std::size_t index = 0; index < visibility.size(); ++index)
            if (!visibility[index])
                model_viewer_->SetModelVisibility(static_cast<int>(index), true);
        if (models_panel_ != nullptr)
            models_panel_->RefreshModelRows();
        SyncSectionTargets();
    }

    void MainWindow::ShowOnlyModels(const std::vector<int>& indices)
    {
        if (model_viewer_ == nullptr)
            return;
        const std::size_t count = model_viewer_->GetModelNames().size();
        for (std::size_t index = 0; index < count; ++index)
        {
            const int i = static_cast<int>(index);
            model_viewer_->SetModelVisibility(i, std::ranges::find(indices, i) != indices.end());
        }
        if (models_panel_ != nullptr)
            models_panel_->RefreshModelRows();
        SyncSectionTargets();
    }

    void MainWindow::OfferActions(application::service::ModelId id)
    {
        using application::service::ModelId;
        using Tool = ui::toolbars::TransformToolbar::ActiveTool;

        const auto ids    = model_viewer_->GetModelIds();
        const auto names  = model_viewer_->GetModelNames();
        const auto shown  = model_viewer_->GetModelVisibility();
        const auto wanted = platform::settings::SettingsRegistry::getInstance().isOn(ui::framework::occt::kClickMenuSetting);
        const auto here   = std::ranges::find(ids, id);
        if (!wanted || here == ids.end() || model_viewer_->GetAssembly() != nullptr || model_viewer_->IsAssembledShown() || transform_toolbar_->GetActiveTool() != Tool::None)
            return;
        std::vector<ui::menus::MenuModel::Hidden> hidden;
        for (std::size_t i = 0; i < ids.size(); ++i)
            if (!shown.at(i))
                hidden.push_back({ids.at(i), names.at(i)});

        // Once the menu is gone, on the model as it is then: tasks may add and remove others meanwhile.
        const auto onModel = [this](ModelId model, std::function<void(int)> action) {
            CallAfter([this, model, action = std::move(action)] {
                const auto all = model_viewer_->GetModelIds();
                if (const auto found = std::ranges::find(all, model); found != all.end())
                    action(static_cast<int>(found - all.begin()));
            });
        };
        const auto does = [onModel, id](std::function<void(int)> action) { return [onModel, id, action = std::move(action)] { onModel(id, action); }; };
        const auto open = [this, does](Tool tool) { return does([this, tool](int /*index*/) { transform_toolbar_->OpenTool(tool); }); };

        ui::menus::MenuModel menu(names.at(static_cast<std::size_t>(here - ids.begin())), hidden,
                                  {.hide      = does([this](int index) { HideModels({index}); }),
                                   .showOnly  = does([this](int index) { ShowOnlyModels({index}); }),
                                   .show      = [this, onModel](ModelId model) { onModel(model, [this](int index) { ShowModel(index); }); },
                                   .showAll   = does([this](int /*index*/) { ShowAllModels(); }),
                                   .focus     = does([this](int index) { model_viewer_->FocusModel(index); }),
                                   .move      = open(Tool::Move),
                                   .rotate    = open(Tool::Rotate),
                                   .scale     = open(Tool::Scale),
                                   .paint     = open(Tool::Paint),
                                   .shape     = does([this](int /*index*/) { side_dock_->Open(edit_panel_); }),
                                   .split     = does([this](int /*index*/) { side_dock_->Open(section_panel_); }),
                                   .duplicate = does([this](int index) { DuplicateModels({index}); }),
                                   .remove    = does([this](int index) { DeleteModels({index}); })});
        if (pop_up_)
            pop_up_(menu);
        else
            PopupMenu(&menu);
    }

    void MainWindow::ShowModel(int index)
    {
        model_viewer_->SetModelVisibility(index, true);
        if (models_panel_ != nullptr)
            models_panel_->RefreshModelRows();
        SyncSectionTargets();
    }

    void MainWindow::SyncTargetToSelection()
    {
        if (model_viewer_ == nullptr || transform_toolbar_ == nullptr)
            return;
        const auto selected = model_viewer_->GetSelectedIndices();
        transform_toolbar_->SetSelectionCount(selected.size());
        if (selected.empty())
            transform_toolbar_->SetTargetIndex(application::service::SceneService::kAllModels);
        else if (selected.size() == 1)
            transform_toolbar_->SetTargetIndex(selected.front());
        else
            transform_toolbar_->SetTargetIndex(ui::framework::occt::ModelViewerPanel::kSelectionTarget);
    }

    void MainWindow::ToggleDockPage(wxWindow* page)
    {
        if (side_dock_ != nullptr && page != nullptr)
            side_dock_->Toggle(page);
    }

    void MainWindow::ApplyTransform()
    {
        if (model_viewer_ == nullptr || transform_toolbar_ == nullptr)
            return;

        model_viewer_->setTransform(transform_toolbar_->GetTargetIndex(),
                                    {transform_toolbar_->GetMoveX()->GetValue(), transform_toolbar_->GetMoveY()->GetValue(),
                                     transform_toolbar_->GetMoveZ()->GetValue(), transform_toolbar_->GetRotateX()->GetValue(),
                                     transform_toolbar_->GetRotateY()->GetValue(), transform_toolbar_->GetRotateZ()->GetValue()});
        SyncSectionTargets();
    }

    void MainWindow::SyncTransformFields()
    {
        if (model_viewer_ == nullptr || transform_toolbar_ == nullptr)
            return;

        const auto transform = model_viewer_->GetTransform(transform_toolbar_->GetTargetIndex());
        transform_toolbar_->GetMoveX()->SetValue(transform.moveX);
        transform_toolbar_->GetMoveY()->SetValue(transform.moveY);
        transform_toolbar_->GetMoveZ()->SetValue(transform.moveZ);
        transform_toolbar_->GetRotateX()->SetValue(transform.rotateX);
        transform_toolbar_->GetRotateY()->SetValue(transform.rotateY);
        transform_toolbar_->GetRotateZ()->SetValue(transform.rotateZ);
        SyncSize();
    }

    void MainWindow::SyncPaintTool()
    {
        const bool isOpen = transform_toolbar_->GetActiveTool() == ui::toolbars::TransformToolbar::ActiveTool::Paint;
        model_viewer_->SetPaintTool(isOpen ? std::optional(transform_toolbar_->GetPaint()->GetTool()) : std::nullopt);
    }

    void MainWindow::SyncSize()
    {
        // Measured to the last point: only when it shows.
        if (model_viewer_ == nullptr || transform_toolbar_ == nullptr || transform_toolbar_->GetActiveTool() != ui::toolbars::TransformToolbar::ActiveTool::Scale)
            return;
        const auto size = model_viewer_->GetSize(transform_toolbar_->GetTargetIndex());
        transform_toolbar_->GetScale()->Show(size ? std::optional(ui::toolbars::ScalePanel::Size{size->millimeters, size->percent}) : std::nullopt);
    }

    void MainWindow::UpdateGizmoState()
    {
        if (model_viewer_ == nullptr || transform_toolbar_ == nullptr)
            return;

        using ui::framework::occt::ModelViewerPanel;
        using ui::toolbars::TransformToolbar;

        ModelViewerPanel::GizmoTool tool = ModelViewerPanel::GizmoTool::None;
        switch (transform_toolbar_->GetActiveTool())
        {
            case TransformToolbar::ActiveTool::Move:
                tool = ModelViewerPanel::GizmoTool::Move;
                break;
            case TransformToolbar::ActiveTool::Rotate:
                tool = ModelViewerPanel::GizmoTool::Rotate;
                break;
            case TransformToolbar::ActiveTool::None:
            default:
                break;
        }

        model_viewer_->SetGizmoState(transform_toolbar_->GetTargetIndex(), tool);
    }
} // namespace ui::windows
