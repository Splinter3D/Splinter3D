#include "model_viewer_panel.hpp"

#include "application/service/cut_placement.hpp"
#include "application/service/scene_geometry.hpp"
#include "application/tasks/guide_tasks.hpp"
#include "application/tasks/model_tasks.hpp"
#include "application/tasks/paint_tasks.hpp"
#include "application/tasks/scale_tasks.hpp"
#include "application/tasks/union_tasks.hpp"
#include "assembly_player.hpp"
#include "brush_overlay.hpp"
#include "colour.hpp"
#include "drawing_quality.hpp"
#include "layer_view.hpp"
#include "mesh_presentation.hpp"
#include "platform/benchmark/benchmark.hpp"
#include "platform/logger/logger.hpp"
#include "platform/telemetry/sample.hpp"
#include "platform/telemetry/telemetry.hpp"
#include "platform/threading/dispatcher.hpp"
#include "split_overlay.hpp"
#include "ui/dialogs/dialogs.hpp"
#include "ui/framework/wx/locale/locale.hpp"
#include "ui/framework/wx/theme/theme_manager.hpp"
#include "workshop_scene.hpp"

#include <AIS_DisplayMode.hxx>
#include <AIS_InteractiveContext.hxx>
#include <AIS_Manipulator.hxx>
#include <AIS_ManipulatorMode.hxx>
#include <AIS_Shape.hxx>
#include <Aspect_DisplayConnection.hxx>
#include <Aspect_GraphicDeviceDefinitionError.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRep_Builder.hxx>
#include <Bnd_Box.hxx>
#include <Graphic3d_Camera.hxx>
#include <Graphic3d_TypeOfShadingModel.hxx>
#include <Graphic3d_ZLayerId.hxx>
#include <Image_PixMap.hxx>
#include <OpenGl_GraphicDriver.hxx>
#include <Poly_Triangulation.hxx>
#include <Precision.hxx>
#include <Prs3d_PointAspect.hxx>
#include <TopoDS_Shape.hxx>
#include <TopoDS_Vertex.hxx>
#if defined(__APPLE__)
#include <Cocoa_Window.hxx>
#elif defined(_WIN32)
#include <WNT_Window.hxx>
#else
#include <Xw_Window.hxx>
#endif
#include <Quantity_Color.hxx>
#include <TopLoc_Location.hxx>
#include <V3d_AmbientLight.hxx>
#include <V3d_DirectionalLight.hxx>
#include <V3d_View.hxx>
#include <V3d_Viewer.hxx>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <gp.hxx>
#include <gp_Ax1.hxx>
#include <gp_Ax2.hxx>
#include <gp_Dir.hxx>
#include <gp_Lin.hxx>
#include <gp_Pnt.hxx>
#include <gp_Trsf.hxx>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <numbers>
#include <numeric>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <system_error>
#include <utility>
#include <vector>
#include <wx/cursor.h>
#include <wx/dcclient.h>
#include <wx/dirdlg.h>
#include <wx/filename.h>
#include <wx/log.h>
#include <wx/msgdlg.h>
#include <wx/sizer.h>
#include <wx/stdpaths.h>
#if defined(__WXGTK__)
#include <wx/gtk/glcanvas.h>
#endif

using ui::framework::wx::locale::tr;

namespace ui::framework::occt
{
    namespace
    {
        // AIS_InteractiveContext::Display()'s "no selection mode": models are
        // picked by Viewer::pick(), not OCCT's selection.
        constexpr int kNoSelection = -1;

        // A press and release closer than this (pixels, on each axis) is a
        // click; further, the press was an orbit.
        constexpr int kClickSlop = 4;

        // Up to this many triangles, a model's display data is prepared on
        // the UI thread, at once (a few ms); above, on a worker, and the
        // model appears when it is ready (see Viewer::present()).
        constexpr int kBackgroundDisplayTriangles = 262'144; // 2^18

        // How much a selected model glows, in its own colours.
        constexpr double kHighlight = 0.16;
        // How dark a model with more colours than one is when not selected: it
        // cannot glow in each of them.
        constexpr double kUnselectedShade = 0.82;

        // In the workshop: how wide the view opens, from top to bottom (degrees).
        constexpr double kWorkshopAngle = 36.0;

        // wxString -> path without going through the narrow locale encoding
        // (ToStdString()), which loses non-ASCII characters on Windows.
        std::filesystem::path toPath(const wxString& value)
        {
            const std::string utf8 = value.utf8_string();
            return {std::u8string(utf8.begin(), utf8.end())};
        }

        using MeshPrecision = application::service::Shape::Precision;

        MeshPrecision toPrecision(const std::string& value)
        {
            return value == "double" ? MeshPrecision::Double : MeshPrecision::Single;
        }

        void declareSettings()
        {
            using platform::settings::Kind;
            auto& settings = platform::settings::SettingsRegistry::getInstance();
            settings.add({kMeshPrecisionSetting, "settings.section.import", "settings.import.precision", "settings.import.precision_note", Kind::Choice, "single", {{"single", "settings.import.precision_single"}, {"double", "settings.import.precision_double"}}});
            settings.add({kComputeBRepSetting, "settings.section.import", "settings.import.compute_brep", "settings.import.compute_brep_note", Kind::Toggle, "0", {}});
            settings.add({kWorkshopSetting, "settings.section.viewer", "settings.viewer.workshop", "settings.viewer.workshop_note", Kind::Toggle, "1", {}});
            settings.add({kAnimationsSetting, "settings.section.viewer", "settings.viewer.animations", "settings.viewer.animations_note", Kind::Choice, "1", {{"1", "settings.viewer.animations_full"}, {"0", "settings.viewer.animations_low"}}});
            settings.add({kClickMenuSetting, "settings.section.viewer", "settings.viewer.click_menu", "settings.viewer.click_menu_note", Kind::Toggle, "1", {}});
            settings.add({kSmoothShadingSetting, "settings.section.viewer", "settings.viewer.smooth_shading", "", Kind::Toggle, "0", {}});
        }
    } // namespace

    // A model that comes to its place from elsewhere.
    struct ModelViewerPanel::Glider
    {
        application::service::ModelId   model = 0;
        application::service::Placement from;
        application::service::Vec3      detour{}; // how far out of the straight way it goes, halfway
    };

    // The OCCT viewer, and the SceneEditor through which tasks commit their
    // changes: every change goes to the scene and to its presentation together.
    class ModelViewerPanel::Viewer final : public application::tasks::SceneEditor
    {
      public:
        Viewer(wxGLCanvas* canvas, application::service::SceneService& scene, const application::service::ModelLoads& loads)
            : scene_(&scene)
            , loads_(&loads)
        {
            // Handles at once: a raw pointer passed to OCCT becomes a temporary
            // handle, which frees it when that call returns (or throws).
            const occ::handle<Aspect_DisplayConnection> displayConnection = new Aspect_DisplayConnection();
            const occ::handle<OpenGl_GraphicDriver>     graphicDriver     = new OpenGl_GraphicDriver(displayConnection);
            viewer_                                                       = new V3d_Viewer(graphicDriver);

            // Headlights (all of them but in the workshop, see light()) shine from the
            // camera towards whatever it is looking at, so orbiting the
            // camera never turns a face away from the light - the default
            // fixed, world-space light (SetDefaultLights()) left faces
            // dark whenever they turned away from it, which looked like
            // flickering when rotating a shape with only a handful of
            // flat faces (e.g. a cube). The ambient light keeps faces the
            // headlight doesn't directly face from going fully black.
            viewer_->AddLight(keyLight_);
            viewer_->AddLight(fillLight_);
            viewer_->AddLight(ambientLight_);
            viewer_->SetLightOn();
            light(false);

            view_ = viewer_->CreateView();
#if defined(__APPLE__)
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): the native view behind wx's handle type
            const occ::handle<Cocoa_Window> nativeWindow = new Cocoa_Window(reinterpret_cast<NSView*>(canvas->GetHandle()));
#elif defined(_WIN32)
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): the native window behind wx's handle type
            const occ::handle<WNT_Window> nativeWindow = new WNT_Window(reinterpret_cast<Aspect_Handle>(canvas->GetHandle()));
#elif defined(wxUSE_GLCANVAS_EGL) && wxUSE_GLCANVAS_EGL
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): OCCT's opaque config type
            const auto                   config       = reinterpret_cast<Aspect_FBConfig>(canvas->GetEGLConfig());
            const occ::handle<Xw_Window> nativeWindow = new Xw_Window(
                displayConnection,
                static_cast<Aspect_Drawable>(canvas->GetXWindow()),
                config);
#else
            const occ::handle<Xw_Window> nativeWindow = new Xw_Window(
                displayConnection,
                static_cast<Aspect_Drawable>(canvas->GetXWindow()),
                static_cast<wxGLCanvasImpl*>(canvas)->GetGLXFBConfig() != nullptr
                    ? static_cast<wxGLCanvasImpl*>(canvas)->GetGLXFBConfig()[0]
                    : nullptr);
#endif
            try
            {
                view_->SetWindow(nativeWindow);
            }
            catch (const Aspect_GraphicDeviceDefinitionError&)
            {
                graphicDriver->ChangeOptions().contextNoAccel = true;
                view_->SetWindow(nativeWindow);
            }
            const auto& palette = wx::theme::ThemeManager::get().palette();
            view_->SetBgGradientColors(toQuantity(palette.skyTop), toQuantity(palette.skyBottom), Aspect_GradientFillMethod_Vertical, false);

            context_  = new AIS_InteractiveContext(viewer_);
            brush_    = std::make_unique<BrushOverlay>(context_);
            split_    = std::make_unique<SplitOverlay>(context_, cutTint());
            workshop_ = std::make_unique<WorkshopScene>(context_, view_);
            view_->SetImmediateUpdate(false); // draw() sees to it
            view_->SetProj(1.0, -1.0, 1.0);

            // AIS_Manipulator::Attach() requires a non-null attached object
            // internally (see ObjectTransformation()), but this proxy is
            // never displayed or transformed: it only exists to satisfy
            // that requirement. The manipulator itself is used purely as a
            // visual + drag-math helper (ObjectTransformation()) - the
            // resulting delta is applied to the SceneService through
            // setTransform(); the scene stays the single source of truth for
            // every model's transform. setGizmoTarget() attaches
            // a fresh AIS_Manipulator to this same proxy every time the
            // active tool changes; see its comment for why.
            TopoDS_Vertex      dummyVertex;
            const BRep_Builder builder;
            builder.MakeVertex(dummyVertex, gp_Pnt(0, 0, 0), Precision::Confusion());
            manipulatorProxy_ = new AIS_Shape(dummyVertex);
        }

        void setOnModelsChanged(std::function<void()> callback)
        {
            onModelsChanged_ = std::move(callback);
        }

        // Told when a model turns: its weight then pulls it another way.
        void setOnTurned(std::function<void(application::service::ModelId)> callback)
        {
            onTurned_ = std::move(callback);
        }

        // Whether the user is moving the camera or a gizmo right now.
        void setIsInteracting(std::function<bool()> callback)
        {
            isInteracting_ = std::move(callback);
        }

        // What changeTogether() does with the camera once done.
        enum class Camera : std::uint8_t
        {
            Frame, // sees every shown model, unless the user is moving it
            Keep,
        };

        // Makes many changes to the scene as one: drawn, and told to
        // listeners, once at the end. Each on its own redraws the view and
        // rebuilds the lists, which adds up to seconds for hundreds of models.
        void changeTogether(Camera camera, const std::function<void()>& changes)
        {
            const bool fitted = fitOnShow_;
            together_         = true;
            const auto finish = [&] {
                together_ = false;
                if (camera == Camera::Keep)
                    fitOnShow_ = fitted; // new models would otherwise frame the view once prepared
                if (camera == Camera::Frame && (!isInteracting_ || !isInteracting_()))
                    frame();
                else
                    draw();
                if (std::exchange(toldTogether_, false))
                    modelsChanged();
            };
            try
            {
                changes();
            }
            catch (...)
            {
                finish();
                throw;
            }
            finish();
        }

        void addModel(application::service::ModelId id,
                      const std::string&            baseName,
                      application::service::Shape   shape,
                      platform::benchmark::Duration loadDuration) override
        {
            endLayers();
            const std::size_t index = scene_->add(baseName, std::move(shape), id, loadDuration);
            const auto&       model = scene_->models()[index];
            // A handle at once: passing a raw pointer makes a temporary handle that frees it.
            const occ::handle<MeshPresentation> presentation = new MeshPresentation(model.shape.value());
            presentations_.emplace_back(presentation);
            recolour(index);
            fitOnShow_ = true;
            present(model.id, Show::Logged);
            drawLoads(model.id);
            modelsChanged();
        }

        void clear() override
        {
            endLayers();
            if (gizmoTargetIndex_ >= 0)
                setGizmoTarget(-1, ModelViewerPanel::GizmoTool::None);
            context_->RemoveAll(false);
            presentations_.clear();
            scene_->clear();
            pickIndices_.clear();
            measured_.clear();
            draw();
            modelsChanged();
        }

        // Puts a model back exactly as it was (see SceneService::insert())
        // at index, shown or not; the camera stays where it is.
        void insertModel(const application::service::SceneService::Model& model, std::size_t index, bool visible)
        {
            endLayers();
            index                                            = scene_->insert(model, index);
            const occ::handle<MeshPresentation> presentation = new MeshPresentation(scene_->models()[index].shape.value());
            context_->SetLocation(presentation, TopLoc_Location(application::service::toTrsf(model.transform)));
            presentations_.insert(presentations_.begin() + static_cast<std::ptrdiff_t>(index), Presentation(presentation, visible));
            if (std::cmp_greater_equal(gizmoTargetIndex_, index))
                ++gizmoTargetIndex_;
            recolour(index);
            present(model.id, Show::Quietly);
            drawLoads(model.id);
            redraw();
            modelsChanged();
        }

        void removeModel(application::service::ModelId id) override
        {
            if (const auto index = scene_->indexOf(id))
                removeAt(static_cast<int>(*index));
            pickIndices_.erase(id);
            measured_.erase(id);
            modelsChanged();
        }

        void setBRep(application::service::ModelId id, application::service::Shape brep) override
        {
            scene_->setBRep(id, std::move(brep)); // the mesh stays what is shown
        }

        void setShape(application::service::ModelId id, application::service::Shape shape) override
        {
            const auto index = scene_->indexOf(id);
            if (!index || !scene_->setShape(id, std::move(shape)))
                return;
            // Same geometry: the placement (the presentation's location) stays.
            // A large mesh keeps its current look until the new one is ready.
            presentations_[*index].shape->SetShape(scene_->models()[*index].shape.value());
            present(id, Show::Redisplay);
            draw();
        }

        void setForm(application::service::ModelId id, application::service::SceneService::Form form) override
        {
            const auto index = scene_->indexOf(id);
            if (!index)
                return;
            endLayers();
            const auto& model     = scene_->models()[*index];
            auto&       entry     = presentations_[*index];
            const bool  reshaped  = !model.shape.value().IsSame(form.shape.value());
            const bool  repainted = model.paint != form.paint;
            scene_->setForm(id, std::move(form));
            if (reshaped)
            {
                entry.shades = nullptr; // those of its strain as it was
                pickIndices_.erase(id);
                entry.shape->SetShape(model.shape.value());
                recolour(*index);
                present(id, Show::Redisplay); // goes to its new place once it has its new look (see attach())
            }
            else
            {
                locate(entry, TopLoc_Location(application::service::toTrsf(model.transform)));
                if (repainted)
                {
                    recolour(*index);
                    present(id, Show::Recoloured);
                }
            }
            repositionGizmoIfVisible();
            redraw();
        }

        void setSmoothShading(bool enabled)
        {
            if (smoothShading_ == enabled)
                return;
            smoothShading_ = enabled;
            view_->SetShadingModel(enabled ? Graphic3d_TypeOfShadingModel_Phong
                                           : Graphic3d_TypeOfShadingModel_PhongFacet);
            draw();
        }

        [[nodiscard]] bool isSmoothShadingEnabled() const noexcept
        {
            return view_->ShadingModel() == Graphic3d_TypeOfShadingModel_Phong;
        }

        void setTransform(application::service::ModelId id, const application::service::Transform& transform) override
        {
            if (const auto index = scene_->indexOf(id))
                setTransformAt(static_cast<int>(*index), transform);
        }

        void resize()
        {
            fitWindow();
            isResized_ = true;
        }

        // Draws the view again if its window has another size than it was told (see fitWindow()).
        void catchUp()
        {
            if (sizeOfWindow() != fitted_)
                draw();
        }

        // How background work hands its result to the UI thread (see
        // buildPickIndex()); it drops it once the panel is gone.
        void setRunOnUi(std::function<void(std::function<void()>)> runOnUi)
        {
            workshop_->setRunOnUi(runOnUi, [this] { redraw(); });
            runOnUi_ = std::move(runOnUi);
        }

        // A point of a model under the mouse, in the model's own coordinates.
        struct Touch
        {
            application::service::ModelId model = 0;
            application::service::Vec3    at;
            application::service::Vec3    normal;     // out of it there
            application::service::Vec3    towardsEye; // unit vector
            std::uint32_t                 triangle = 0;
        };

        // The nearest model under a canvas point, if its click index is in
        // (built at once for small models: one just changed can be again).
        [[nodiscard]] std::optional<Touch> touch(const wxPoint& point)
        {
            if (player_)
                return std::nullopt; // the brush is for models where they are
            const int picked = pick(point);
            if (picked < 0)
                return std::nullopt;
            const auto& model = scene_->models()[static_cast<std::size_t>(picked)];
            const auto  index = clickIndex(model.id);
            if (!index)
                return std::nullopt;
            const gp_Lin ray = rayAt(point).Transformed(application::service::toTrsf(model.transform).Inverted());
            const auto   hit = index->findHit(ray);
            if (!hit)
                return std::nullopt;
            const gp_XYZ at   = ray.Location().XYZ() + ray.Direction().XYZ() * hit->along;
            const gp_Dir back = ray.Direction().Reversed();
            return Touch{model.id, {at.X(), at.Y(), at.Z()}, {hit->normal[0], hit->normal[1], hit->normal[2]}, {back.X(), back.Y(), back.Z()}, hit->triangle};
        }

        // That of a model's triangles as they are; null while it is built.
        std::shared_ptr<const application::service::MeshPickIndex> clickIndex(application::service::ModelId id)
        {
            const auto* model = scene_->find(id);
            if (model == nullptr)
                return nullptr;
            if (const auto known = pickIndices_.find(id); known != pickIndices_.end())
                return known->second;
            if (model->shape.triangleCount() > kBackgroundDisplayTriangles)
                return nullptr;
            ++pickGenerations_[id]; // the one being built comes too late
            return pickIndices_[id] = application::service::buildPickIndex(model->shape);
        }

        // Shows the brush where the mouse is on a model; takes it away with none.
        void showBrush(const std::optional<Touch>& where, double radius)
        {
            const auto* model = where ? scene_->find(where->model) : nullptr;
            if (!where || model == nullptr)
                brush_->hideRing();
            else
            {
                const auto place = application::service::placementOf(model->transform);
                brush_->showRing(place(where->at), place.rotation * where->normal, radius);
            }
            drawOver();
        }

        // Draws what a stroke covered over the model, until it is drawn with it. On screen with the next showBrush().
        void addPatch(application::service::ModelId id, const std::vector<application::service::Stroke::Corners>& triangles, const std::optional<application::service::Rgb>& colour)
        {
            if (const auto* model = scene_->find(id))
                brush_->addPatch(id, triangles, model->transform, colour.value_or(application::service::kUnpainted));
        }

        void dropPatches(application::service::ModelId id)
        {
            brush_->dropPatches(id);
            redraw();
        }

        // The visible model under a canvas point (the nearest one), or -1.
        // Ignores the gizmo. A model whose pick index is still being built
        // is hit by its bounding box meanwhile.
        [[nodiscard]] int pick(const wxPoint& point) const
        {
            if (layers_ || (player_ && !isWhole_))
                return -1; // nothing is where the scene has it, or it moves
            const gp_Lin ray   = rayAt(point);
            int          found = -1;
            double       best  = std::numeric_limits<double>::infinity();
            for (std::size_t i = 0; i < presentations_.size(); ++i)
            {
                if (!presentations_[i].isShown() || (player_ && player_->replaces(scene_->models()[i].id)))
                    continue;
                const auto&           model = scene_->models()[i];
                std::optional<double> hit;
                if (const auto index = pickIndices_.find(model.id); index != pickIndices_.end() && index->second)
                {
                    // Into the model's own coordinates (a rigid move keeps distances).
                    hit = index->second->intersect(ray.Transformed(application::service::toTrsf(shownAt(model.id).value_or(model.transform)).Inverted()));
                }
                else
                {
                    Bnd_Box box;
                    presentations_[i].shape->BoundingBox(box); // world space
                    if (!box.IsVoid() && !box.IsOut(ray))
                    {
                        const gp_XYZ centre = (box.CornerMin().XYZ() + box.CornerMax().XYZ()) / 2.0;
                        hit                 = (centre - ray.Location().XYZ()).Dot(ray.Direction().XYZ());
                    }
                }
                if (hit && *hit < best)
                {
                    best  = *hit;
                    found = static_cast<int>(i);
                }
            }
            return found;
        }

        // The point of a visible model's surface under a canvas point, in the
        // scene, and the model. Nothing while its pick index is being built.
        [[nodiscard]] std::optional<std::pair<application::service::ModelId, application::service::SurfacePoint>> surfaceAt(const wxPoint& point) const
        {
            const int picked = pick(point);
            if (picked < 0)
                return std::nullopt;
            const auto& model = scene_->models()[static_cast<std::size_t>(picked)];
            const auto  index = pickIndices_.find(model.id);
            if (index == pickIndices_.end() || !index->second)
                return std::nullopt;
            const gp_Lin  ray   = rayAt(point);
            const gp_Trsf place = application::service::toTrsf(shownAt(model.id).value_or(model.transform));
            const auto    hit   = index->second->findHit(ray.Transformed(place.Inverted()));
            if (!hit)
                return std::nullopt;
            const gp_XYZ at     = ray.Location().XYZ() + ray.Direction().XYZ() * hit->along;
            const gp_Vec normal = gp_Vec(hit->normal[0], hit->normal[1], hit->normal[2]).Transformed(place);
            return std::pair{model.id, application::service::SurfacePoint{{at.X(), at.Y(), at.Z()}, {normal.X(), normal.Y(), normal.Z()}}};
        }

        // Whether every model's pick index is built.
        [[nodiscard]] bool pickIndicesReady() const
        {
            return std::all_of(scene_->models().begin(), scene_->models().end(),
                               [this](const auto& model) { return pickIndices_.contains(model.id); });
        }

        // Draws a model in a lighter shade of its own colour, or back in it.
        void setHighlighted(int modelIndex, bool highlighted)
        {
            if (!isValidIndex(modelIndex))
                return;
            auto& entry = presentations_[static_cast<std::size_t>(modelIndex)];
            if (highlighted == entry.highlighted)
                return;
            entry.highlighted = highlighted;
            recolour(static_cast<std::size_t>(modelIndex));
        }

        // Draws the loads of a model, as they are now.
        void drawLoads(application::service::ModelId id)
        {
            const auto index = scene_->indexOf(id);
            if (!index)
                return;
            auto& entry = presentations_[*index];
            for (const auto& mark : entry.marks)
                context_->Remove(mark, false);
            entry.marks.clear();
            if (!loads_->of(id).forces.empty() || !loads_->of(id).held.empty())
            {
                const auto shapes = loads_->marks(id, kMarkSize * sizeOf(*index));
                addMark(entry, shapes.forces, Quantity_Color(0xe5 / 255.0, 0x39 / 255.0, 0x35 / 255.0, Quantity_TOC_sRGB));
                addMark(entry, shapes.holds, Quantity_Color(0x1e / 255.0, 0x88 / 255.0, 0xe5 / 255.0, Quantity_TOC_sRGB));
                locate(entry, TopLoc_Location(application::service::toTrsf(scene_->models()[*index].transform)));
            }
            redraw();
        }

        // Draws the plane a cut would be made along, and an arrow to drag it by, seen through the models.
        void showCutPlane(const application::service::CutPlacement& placement, const application::service::Box3& box)
        {
            constexpr double kSeeThrough = 0.6;
            constexpr double kArrowSize  = 0.12; // of the box, at least
            const auto       tint        = cutTint();
            endLayers();
            removeCutPlane();
            const auto                 corners = placement.outline(box);
            BRepBuilderAPI_MakePolygon sides;
            for (const auto& corner : corners)
                sides.Add(gp_Pnt(corner.x, corner.y, corner.z));
            sides.Close();
            const occ::handle<AIS_Shape> sheet = new AIS_Shape(BRepBuilderAPI_MakeFace(sides.Wire(), true).Shape());
            sheet->SetColor(tint);
            sheet->SetTransparency(kSeeThrough);
            cut_ = CutArrow{placement.center(box), placement.normal(), std::max(kMarkSize * length(corners[2] - corners[0]), kArrowSize * length(box.size()))};
            cutDrawn_.push_back(sheet);
            for (const double way : {1.0, -1.0})
            {
                const auto                   shape = application::service::arrow(cut_->center, cut_->normal * way, cut_->length);
                const occ::handle<AIS_Shape> half  = new AIS_Shape(shape.value());
                half->SetColor(tint);
                half->SetZLayer(Graphic3d_ZLayerId_Topmost);
                cutDrawn_.push_back(half);
            }
            for (const auto& drawn : cutDrawn_)
            {
                context_->Display(drawn, AIS_Shaded, kNoSelection, false);
                drawn->SetInfiniteState(true); // framing the models leaves it out; set before, only its edges would be drawn
            }
            redraw();
        }

        void hideCutPlane()
        {
            if (!cut_)
                return;
            removeCutPlane();
            redraw();
        }

        [[nodiscard]] bool isCutPlaneShown() const noexcept
        {
            return cut_.has_value();
        }

        // Whether a canvas point is on the arrow of the cutting plane.
        [[nodiscard]] bool isOnCutArrow(const wxPoint& point) const
        {
            constexpr double kReach    = 8.0;  // pixels
            constexpr double kShortest = 24.0; // seen from its end, there is nothing to drag it along
            if (!cut_)
                return false;
            const auto    at     = [&](double along) { const auto p = cut_->center + cut_->normal * along; return project(gp_Pnt(p.x, p.y, p.z)); };
            const wxPoint from   = at(-cut_->length);
            const wxPoint way    = at(cut_->length) - from;
            const wxPoint to     = point - from;
            const double  length = std::hypot(way.x, way.y);
            if (length < kShortest)
                return false;
            const double share = std::clamp((static_cast<double>(to.x) * way.x + static_cast<double>(to.y) * way.y) / (length * length), 0.0, 1.0);
            return std::hypot(to.x - share * way.x, to.y - share * way.y) <= kReach;
        }

        // Takes hold of the arrow where it is under that point; false if it is not.
        bool grabCutArrow(const wxPoint& point)
        {
            if (!isOnCutArrow(point))
                return false;
            cutGrab_         = CutGrab{*cut_, 0.0};
            const auto along = alongCutArrow(point);
            if (!along)
                return false;
            cutGrab_->along = *along;
            return true;
        }

        // Where the plane goes when the arrow grabbed is dragged to a canvas point.
        [[nodiscard]] std::optional<application::service::Vec3> dragCutArrow(const wxPoint& point) const
        {
            const auto along = alongCutArrow(point);
            if (!along || !cutGrab_)
                return std::nullopt;
            return cutGrab_->arrow.center + cutGrab_->arrow.normal * (*along - cutGrab_->along);
        }

        // The box around these models, in the scene; nothing if they have none.
        [[nodiscard]] std::optional<application::service::Box3> boundsOf(const std::vector<int>& modelIndices) const
        {
            Bnd_Box all;
            for (const int index : modelIndices)
                if (isValidIndex(index))
                    all.Add(worldBox(static_cast<std::size_t>(index)));
            if (all.IsVoid())
                return std::nullopt;
            return toBox(all);
        }

        // Whether a plane goes through a model, as far as the box around it tells.
        [[nodiscard]] bool isAcross(const application::service::Plane& plane, int modelIndex) const
        {
            if (!isValidIndex(modelIndex))
                return false;
            const auto& model = scene_->models()[static_cast<std::size_t>(modelIndex)];
            Bnd_Box     own; // before it is placed: once turned, the one around it is larger
            if (!model.shape.mesh().IsNull())
                model.shape.mesh()->MinMax(own, gp_Trsf(), true);
            if (!own.IsVoid())
                return application::service::crosses(plane, toBox(own), model.transform);
            const Bnd_Box placed = worldBox(static_cast<std::size_t>(modelIndex));
            return !placed.IsVoid() && application::service::crosses(plane, toBox(placed), {});
        }

        // Draws a model in these colours, or its own again (null).
        void setShades(application::service::ModelId id, const application::tasks::StrainShades& shades)
        {
            const auto index = scene_->indexOf(id);
            if (!index || presentations_[*index].shades == shades)
                return;
            presentations_[*index].shades = shades;
            recolour(*index);
            present(id, Show::Recoloured);
            redraw();
        }

        [[nodiscard]] bool isShaded(int modelIndex) const
        {
            return isValidIndex(modelIndex) && presentations_[static_cast<std::size_t>(modelIndex)].shades != nullptr;
        }

        [[nodiscard]] bool hasDetected() const
        {
            return context_->HasDetected();
        }

        [[nodiscard]] bool isHighlighted(int modelIndex) const
        {
            return isValidIndex(modelIndex) && presentations_[static_cast<std::size_t>(modelIndex)].highlighted;
        }

        [[nodiscard]] wxPoint project(const gp_Pnt& point) const
        {
            int x = 0;
            int y = 0;
            view_->Convert(point.X(), point.Y(), point.Z(), x, y);
            return {x, y};
        }

#if defined(SPLINTER3D_TESTING)
        // Draws the view into an image, whatever is on the screen.
        bool capture(wxImage& image) const
        {
            V3d_ImageDumpOptions options;
            options.Width  = image.GetWidth();
            options.Height = image.GetHeight();
            Image_PixMap pixels;
            if (!view_->ToPixMap(pixels, options))
                return false;
            for (int y = 0; y < image.GetHeight(); ++y)
                for (int x = 0; x < image.GetWidth(); ++x)
                {
                    const Quantity_Color colour = pixels.PixelColor(x, y).GetRGB();
                    const auto           byte   = [](double value) { return static_cast<unsigned char>(std::lround(std::clamp(value, 0.0, 1.0) * 255.0)); };
                    double               red    = 0.0;
                    double               green  = 0.0;
                    double               blue   = 0.0;
                    colour.Values(red, green, blue, Quantity_TOC_RGB);
                    image.SetRGB(x, y, byte(red), byte(green), byte(blue));
                }
            return true;
        }
#endif

        void fitAll()
        {
            fitOnShow_ = false; // the user (or a restore) placed the camera
            frame();
        }

        void paint()
        {
            draw();
        }

        void rotate(const wxPoint& point)
        {
            fitOnShow_ = false; // the user (or a restore) placed the camera
            if (workshop_->isOn())
                walkAround(point);
            else
                view_->Rotation(point.x, point.y);
        }

        void startRotation(const wxPoint& point)
        {
            fitOnShow_ = false; // the user (or a restore) placed the camera
            view_->StartRotation(point.x, point.y);
            walkedTo_ = point;
        }

        // Moves what is seen by that many pixels, right and down, from where it is now.
        void pan(int dx, int dy)
        {
            fitOnShow_ = false; // the user (or a restore) placed the camera
            view_->Pan(dx, -dy, 1.0, true);
        }

        void zoom(double notches)
        {
            fitOnShow_ = false; // the user (or a restore) placed the camera
            // From what is seen now, in mm across: no closer than a detail of
            // the models, no farther than where they are a dot, or the whole room.
            const auto&  camera = view_->Camera();
            const double now    = camera->Scale();
            const auto   box    = shownBox();
            const double size   = box.IsVoid() ? 200.0 : std::max(box.CornerMin().Distance(box.CornerMax()), 1e-3);
            double       most   = size * 40.0;
            if (const auto* room = workshop_->workshop())
                most = std::max(size * 4.0, 1.6 * length(room->room.size()));
            camera->SetScale(std::clamp(now * std::pow(1.15, -notches), std::min(now, size * 1e-3), std::max(now, most)));
        }

        // Shows the models in the workshop, or on their own.
        void setWorkshop(bool on)
        {
            if (on == workshop_->isOn())
                return;
            workshop_->turn(on);
            const auto&  camera = view_->Camera();
            const double scale  = camera->Scale();
            camera->SetProjectionType(on ? Graphic3d_Camera::Projection_Perspective : Graphic3d_Camera::Projection_Orthographic);
            if (on)
            {
                camera->SetFOVy(kWorkshopAngle);
                stand();
            }
            camera->SetScale(scale);
            light(on);
            quality_.reset();
            applyQuality();
            if (on && presentations_.empty())
                lookAround();
            redraw();
        }

        void setSurroundings(const application::service::BuildVolume& printer, bool isEvening)
        {
            workshop_->setUp(printer, isEvening);
            redraw();
        }

        [[nodiscard]] const WorkshopScene& workshop() const noexcept
        {
            return *workshop_;
        }

        // Visibility of every model, in load order (scene indices).
        [[nodiscard]] std::vector<bool> modelVisibility() const
        {
            // Appended: vector<bool>::iterator is not an output iterator for
            // std::ranges before libstdc++ 13 (GCC 11 on Ubuntu 22.04).
            std::vector<bool> visibility;
            visibility.reserve(presentations_.size());
            std::ranges::transform(presentations_, std::back_inserter(visibility), [](const auto& entry) { return entry.visible; });
            return visibility;
        }

        // Shows or hides one model in the viewport. Hidden models stay in the
        // scene (and keep their transform); out-of-range indices are ignored.
        void setModelVisibility(int modelIndex, bool visible)
        {
            if (!isValidIndex(modelIndex))
                return;

            endLayers();
            auto& entry   = presentations_[static_cast<std::size_t>(modelIndex)];
            entry.visible = visible;
            setShown(entry, entry.isShown());
            redraw();
        }

        // Leaves a model undrawn though it is visible; nothing: none is.
        void setAside(std::optional<application::service::ModelId> id)
        {
            const auto index = id ? scene_->indexOf(*id) : std::nullopt;
            for (std::size_t i = 0; i < presentations_.size(); ++i)
            {
                auto&      entry = presentations_[i];
                const bool was   = std::exchange(entry.aside, index && *index == i);
                if (was != entry.aside && !layers_ && !player_)
                    setShown(entry, entry.isShown());
            }
            redraw();
        }

        // Draws points of the scene, and a line from each to the next, over the models.
        void showPoints(const std::vector<application::service::Vec3>& points)
        {
            constexpr double kBall  = 5.0; // pixels across, about
            constexpr double kLine  = 2.5;
            const auto       toPnt  = [](const application::service::Vec3& p) { return gp_Pnt(p.x, p.y, p.z); };
            const auto       addOne = [&](const TopoDS_Shape& shape) {
                const occ::handle<AIS_Shape> drawn = new AIS_Shape(shape);
                drawn->Attributes()->SetPointAspect(new Prs3d_PointAspect(Aspect_TOM_BALL, cutTint(), kBall));
                drawn->SetColor(cutTint());
                drawn->SetWidth(kLine);
                drawn->SetZLayer(Graphic3d_ZLayerId_Topmost);
                drawn->SetInfiniteState(true); // framing the models leaves it out
                context_->Display(drawn, AIS_WireFrame, kNoSelection, false);
                points_.push_back(drawn);
            };
            for (const auto& drawn : points_)
                context_->Remove(drawn, false);
            points_.clear();
            for (std::size_t i = 0; i < points.size(); ++i)
            {
                addOne(BRepBuilderAPI_MakeVertex(toPnt(points[i])).Shape());
                if (i > 0 && length(points[i] - points[i - 1]) > gp::Resolution())
                    addOne(BRepBuilderAPI_MakeEdge(toPnt(points[i - 1]), toPnt(points[i])).Shape());
            }
            redraw();
        }

        // Removes one model from the scene and the viewport; the following
        // models shift down by one index. Hides the gizmo if it was on it.
        void removeAt(int modelIndex)
        {
            if (!isValidIndex(modelIndex))
                return;

            endLayers();
            if (gizmoTargetIndex_ == modelIndex)
                setGizmoTarget(-1, ModelViewerPanel::GizmoTool::None);

            const auto index = static_cast<std::size_t>(modelIndex);
            context_->Remove(presentations_[index].shape, false);
            for (const auto& mark : presentations_[index].marks)
                context_->Remove(mark, false);
            presentations_.erase(presentations_.begin() + modelIndex);
            scene_->remove(modelIndex);
            if (gizmoTargetIndex_ > modelIndex)
                --gizmoTargetIndex_;
            redraw();
        }

        // Frames the camera on one model, without changing which models are
        // shown: FitAll() only considers displayed objects, so every other
        // visible model is erased for the fit, then the visibility restored.
        void focusModel(int modelIndex)
        {
            if (!isValidIndex(modelIndex))
                return;

            endLayers();
            fitOnShow_        = false;
            const auto target = static_cast<std::size_t>(modelIndex);
            for (const auto& entry : presentations_)
                if (entry.isShown())
                    setShown(entry, false);

            setShown(presentations_[target], true);
            frame();

            for (const auto& entry : presentations_)
                setShown(entry, entry.isShown());
            draw();
        }

        // Applies an absolute transform to a target in the scene (see
        // SceneService::setTransform()) and mirrors it on the matching
        // presentations.
        void setTransformAt(int targetIndex, const application::service::Transform& transform)
        {
            const bool all   = targetIndex == application::service::SceneService::kAllModels;
            const auto first = static_cast<std::size_t>(all ? 0 : std::max(targetIndex, 0));
            const auto last  = all ? presentations_.size() : std::min(first + 1, presentations_.size());
            const auto turns = [&](std::size_t i) {
                const auto& now = scene_->models()[i].transform;
                return now.rotateX != transform.rotateX || now.rotateY != transform.rotateY || now.rotateZ != transform.rotateZ;
            };
            std::vector<application::service::ModelId> turned;
            for (std::size_t i = first; i < last; ++i)
                if (turns(i))
                    turned.push_back(scene_->models()[i].id);
            if (!scene_->setTransform(targetIndex, transform))
                return;

            endLayers();
            const TopLoc_Location location(application::service::toTrsf(transform));
            for (std::size_t i = first; i < last; ++i)
                locate(presentations_[i], location);
            if (onTurned_)
                std::ranges::for_each(turned, onTurned_);

            repositionGizmoIfVisible();
            redraw();
        }

        // Shows/hides/repositions the gizmo for `targetIndex` and enables
        // only the parts relevant to `tool`. targetIndex < 0 or out of
        // range always hides it (no single meaningful pivot for "all").
        void setGizmoTarget(int targetIndex, ModelViewerPanel::GizmoTool tool)
        {
            gizmoTargetIndex_ = targetIndex;
            gizmoTool_        = tool;

            if (context_->IsDisplayed(manipulator_))
            {
                context_->Deactivate(manipulator_);
                context_->Erase(manipulator_, false);
            }

            const bool show = tool != ModelViewerPanel::GizmoTool::None && !player_ && !layers_ &&
                              (isValidIndex(targetIndex) || targetIndex == ModelViewerPanel::kSelectionTarget);

            if (!show)
            {
                draw();
                return;
            }

            // Rebuilt from scratch every time, rather than SetPart()'d in
            // place on the existing instance: AIS_Manipulator only ever
            // computes a part's selection data (e.g. the rotation rings)
            // when that part is enabled on a *freshly attached* manipulator
            // before its first Display(). Toggling SetPart() on one that
            // was already displayed with a different set of parts left its
            // cached selection data stale - activating a mode whose
            // geometry was never actually (re)computed segfaulted inside
            // AIS_Manipulator::ComputeSelection.
            manipulator_ = new AIS_Manipulator();
            manipulator_->Attach(manipulatorProxy_,
                                 AIS_Manipulator::OptionsForAttach()
                                     .SetAdjustPosition(false)
                                     .SetAdjustSize(false)
                                     .SetEnableModes(false));
            manipulator_->SetModeActivationOnDetection(true);
            manipulator_->SetZoomPersistence(true);
            manipulator_->SetSize(80.f);

            const bool moveActive = tool == ModelViewerPanel::GizmoTool::Move;
            manipulator_->SetPart(AIS_MM_Scaling, false);
            manipulator_->SetPart(AIS_MM_Translation, moveActive);
            manipulator_->SetPart(AIS_MM_TranslationPlane, moveActive);
            manipulator_->SetPart(AIS_MM_Rotation, !moveActive);

            repositionGizmoIfVisible();

            context_->Display(manipulator_, false);
            if (moveActive)
            {
                context_->Activate(manipulator_, AIS_MM_Translation);
                context_->Activate(manipulator_, AIS_MM_TranslationPlane);
            }
            else
            {
                context_->Activate(manipulator_, AIS_MM_Rotation);
            }

            draw();
        }

        // Starts a gizmo drag if (x, y) currently hovers an active handle.
        // Returns false (and does nothing) otherwise, so the caller can
        // fall back to camera rotation / model picking.
        bool startGizmoDragIfHit(const wxPoint& point)
        {
            if (!hasGizmoTarget())
                return false;

            context_->MoveTo(point.x, point.y, view_, false);
            if (!manipulator_->HasActiveMode())
            {
                // A model under the press would stay hover-highlighted (cyan).
                context_->ClearDetected(false);
                return false;
            }

            // A group's drag changes its offset; a model's, its placement.
            dragStart_ = gizmoTargetIndex_ == ModelViewerPanel::kSelectionTarget ? groupOffset_
                                                                                 : scene_->transform(gizmoTargetIndex_);

            manipulator_->StartTransform(point.x, point.y, view_);
            gizmoDragging_ = true;
            return true;
        }

        // The target's transform at drag start plus the drag delta
        // accumulated since StartTransform(); empty if no drag is in progress
        // or the manipulator has no delta. Changes nothing: the caller commits
        // it (as a move task) or previews it.
        [[nodiscard]] std::optional<application::service::Transform> gizmoDragTransform(const wxPoint& point)
        {
            if (!gizmoDragging_)
                return std::nullopt;

            gp_Trsf delta;
            if (!manipulator_->ObjectTransformation(point.x, point.y, view_, delta))
                return std::nullopt;

            application::service::Transform transform = dragStart_;

            const AIS_ManipulatorMode mode = manipulator_->ActiveMode();
            if (mode == AIS_MM_Translation || mode == AIS_MM_TranslationPlane)
                transform = application::service::withTranslationDelta(dragStart_, delta.TranslationPart());
            else if (mode == AIS_MM_Rotation)
                transform = application::service::withRotationDelta(dragStart_, manipulator_->ActiveAxisIndex(), delta);
            return transform;
        }

        [[nodiscard]] ModelViewerPanel::CameraState cameraState() const
        {
            const auto&  camera = view_->Camera();
            const gp_Pnt eye    = camera->Eye();
            const gp_Pnt center = camera->Center();
            const gp_Dir up     = camera->Up();
            return {{eye.X(), eye.Y(), eye.Z()},
                    {center.X(), center.Y(), center.Z()},
                    {up.X(), up.Y(), up.Z()},
                    camera->Scale()};
        }

        void setCamera(const ModelViewerPanel::CameraState& state)
        {
            fitOnShow_             = false; // the user (or a restore) placed the camera
            const auto& viewCamera = view_->Camera();
            viewCamera->SetEyeAndCenter(gp_Pnt(state.eye[0], state.eye[1], state.eye[2]),
                                        gp_Pnt(state.center[0], state.center[1], state.center[2]));
            viewCamera->SetUp(gp_Dir(state.up[0], state.up[1], state.up[2]));
            viewCamera->SetScale(state.scale);
            draw();
        }

        [[nodiscard]] std::array<double, 3> cameraEye() const
        {
            double x = 0.0;
            double y = 0.0;
            double z = 0.0;
            view_->Eye(x, y, z);
            return {x, y, z};
        }

        [[nodiscard]] int gizmoTargetIndex() const noexcept
        {
            return gizmoTargetIndex_;
        }

        // Shows a model (and the gizmo) at `transform` without changing the
        // scene: a drag on a model a task is still changing.
        void previewTransform(int modelIndex, const application::service::Transform& transform)
        {
            if (!isValidIndex(modelIndex))
                return;
            locate(presentations_[static_cast<std::size_t>(modelIndex)], TopLoc_Location(application::service::toTrsf(transform)));
            if (gizmoTargetIndex_ == modelIndex)
                positionGizmoAt(transform);
            draw();
        }

        // Puts a previewed model back where the scene has it.
        void restoreLocation(int modelIndex)
        {
            if (!isValidIndex(modelIndex))
                return;
            locate(presentations_[static_cast<std::size_t>(modelIndex)], TopLoc_Location(application::service::toTrsf(scene_->transform(modelIndex))));
            repositionGizmoIfVisible();
            draw();
        }

        // Where the gizmo goes when its target is the selection group: its
        // centre when the selection changed, moved by the group's offset.
        void setGroupGizmo(const gp_Pnt& pivot, const application::service::Transform& offset)
        {
            groupPivot_  = pivot;
            groupOffset_ = offset;
            repositionGizmoIfVisible();
            draw();
        }

        // Centre of the models' combined bounding box in world space, each
        // placed at the given transform rather than where it is shown now.
        [[nodiscard]] gp_Pnt boundsCentre(const std::vector<std::pair<int, application::service::Transform>>& placements) const
        {
            Bnd_Box all;
            for (const auto& [index, transform] : placements)
            {
                if (!isValidIndex(index))
                    continue;
                Bnd_Box box;
                presentations_[static_cast<std::size_t>(index)].shape->BoundingBox(box);
                if (box.IsVoid())
                    continue;
                const gp_Trsf shown = application::service::toTrsf(scene_->transform(index));
                all.Add(box.Transformed(application::service::toTrsf(transform) * shown.Inverted()));
            }
            if (all.IsVoid())
                return gp::Origin();
            return {(all.CornerMin().XYZ() + all.CornerMax().XYZ()) / 2.0};
        }

        // Moves models together along X, past the others shown, if they
        // stand on one of them (seen from above). The plates of a split
        // model are laid where it was: other models may be there.
        void placeBeside(const std::vector<application::service::ModelId>& ids)
        {
            constexpr double kApart = 20.0; // mm
            Bnd_Box          placed;
            for (const auto id : ids)
                if (const auto index = scene_->indexOf(id))
                    placed.Add(worldBox(*index));
            if (placed.IsVoid())
                return;

            const gp_Pnt low      = placed.CornerMin();
            const gp_Pnt high     = placed.CornerMax();
            bool         overlaps = false;
            double       right    = -std::numeric_limits<double>::infinity();
            for (std::size_t i = 0; i < presentations_.size(); ++i)
            {
                if (!presentations_[i].visible || std::ranges::find(ids, scene_->models()[i].id) != ids.end())
                    continue;
                const Bnd_Box box = worldBox(i);
                if (box.IsVoid())
                    continue;
                const gp_Pnt from = box.CornerMin();
                const gp_Pnt to   = box.CornerMax();
                right             = std::max(right, to.X());
                overlaps          = overlaps || (from.X() < high.X() && to.X() > low.X() && from.Y() < high.Y() && to.Y() > low.Y());
            }
            if (!overlaps)
                return;
            for (const auto id : ids)
                if (const auto index = scene_->indexOf(id))
                {
                    auto transform = scene_->transform(static_cast<int>(*index));
                    transform.moveX += right + kApart - low.X();
                    setTransformAt(static_cast<int>(*index), transform);
                }
        }

        // Has models come to where the scene has them, as an animation (see advance()).
        void glide(std::vector<Glider> gliders)
        {
            gliders_  = std::move(gliders);
            glideAge_ = 0.0;
            placeGliders();
        }

        // Has them there now.
        void finishGlide()
        {
            if (gliders_.empty())
                return;
            glideAge_ = std::numeric_limits<double>::infinity();
            placeGliders();
            gliders_.clear();
            redraw();
        }

        // The box around a model where it is drawn.
        [[nodiscard]] std::optional<application::service::Box3> drawnBox(int modelIndex) const
        {
            if (!isValidIndex(modelIndex))
                return std::nullopt;
            Bnd_Box box;
            presentations_[static_cast<std::size_t>(modelIndex)].shape->BoundingBox(box);
            return box.IsVoid() ? std::nullopt : std::optional(toBox(box));
        }

        // Has split models go back together over where their parts lie (see AssemblyPlayer), until endShow().
        // isWhole: only to see them put together, which is then all there is of it.
        void beginShow(application::service::AssemblyShow show, bool isWhole)
        {
            finishGlide();
            endLayers();
            dropShow();
            player_.emplace(context_, std::move(show));
            isWhole_ = isWhole;
            std::vector<AssemblyPlayer::Model> others;
            for (std::size_t i = 0; i < presentations_.size(); ++i)
            {
                const auto& model = scene_->models()[i];
                if (player_->replaces(model.id))
                    setShown(presentations_[i], false);
                else if (player_->colourOf(model.id))
                    recolour(i);
                else if (presentations_[i].visible)
                    others.push_back({model.shape, model.transform});
            }
            player_->learnShadows([this](application::service::ModelId id) { return scene_->find(id)->shape; }, others, runOnUi_, [this] { redraw(); });
            placeShow();
            setGizmoTarget(gizmoTargetIndex_, gizmoTool_); // out of the way
            fitAll();
        }

        // Its parts go back to where the scene has them: at once, or as an animation.
        void endShow(bool glides)
        {
            if (!player_)
                return;
            std::vector<Glider> back;
            if (glides)
                for (const auto& [id, at] : player_->places())
                    back.push_back({id, application::service::placementOf(at), {}});
            dropShow();
            setGizmoTarget(gizmoTargetIndex_, gizmoTool_);
            if (!back.empty())
                glide(std::move(back));
            redraw();
        }

        // Null unless one is on, to be played.
        [[nodiscard]] const application::service::AssemblyShow* assemblyShow() const
        {
            return player_ && !isWhole_ ? &player_->show() : nullptr;
        }

        [[nodiscard]] bool isOnShow() const
        {
            return player_.has_value();
        }

        // Whether split models are shown put together, without a show.
        [[nodiscard]] bool isWholeShown() const
        {
            return player_ && isWhole_;
        }

        // Where a part is drawn while its model is shown put together; nothing for what is where the scene has it.
        [[nodiscard]] std::optional<application::service::Transform> shownAt(application::service::ModelId id) const
        {
            return player_ && isWhole_ ? player_->placeOf(id) : std::nullopt;
        }

        // What to draw over a split model for each of its joints, once it is put together; null for nothing any more.
        void setJoints(const application::service::Assembly& assembly, const application::tasks::StrainShades& balls)
        {
            if (assembly.parts.empty())
                return;
            const auto& part = assembly.parts.front();
            if (const auto known = joints_.find(part.model); known != joints_.end())
            {
                context_->Remove(known->second.drawn, false);
                joints_.erase(known);
            }
            if (balls)
            {
                const occ::handle<MeshPresentation> drawn = new MeshPresentation(balls->shape.value());
                drawn->setPending(1);
                drawn->setPrepared(1, prepareMesh(balls->shape, &balls->shades));
                drawn->SetZLayer(Graphic3d_ZLayerId_Topmost); // seen through the parts
                paintPlastic(*drawn, Quantity_Color(1.0, 1.0, 1.0, Quantity_TOC_RGB));
                joints_[part.model] = {part, drawn};
            }
            placeJoints();
            redraw();
        }

        // How many models have their joints drawn.
        [[nodiscard]] std::size_t jointsShown() const
        {
            return static_cast<std::size_t>(std::ranges::count_if(joints_, [&](const auto& one) { return context_->IsDisplayed(one.second.drawn); }));
        }

        // Goes somewhere else in it, or plays it otherwise.
        void changeShow(const std::function<void(application::service::AssemblyShow&)>& change)
        {
            if (!player_)
                return;
            change(player_->show());
            placeShow();
            redraw();
        }

        // Shows what would be printed in place of the models (see LayerView),
        // until endLayers(), or until anything about them changes.
        void beginLayers(std::shared_ptr<const application::service::SlicedPrint> print)
        {
            finishGlide();
            endShow(false);
            endLayers();
            for (const auto& entry : presentations_)
                setShown(entry, false);
            layers_.emplace(context_, std::move(print));
            setGizmoTarget(gizmoTargetIndex_, gizmoTool_); // out of the way
            fitAll();
        }

        void endLayers()
        {
            if (!layers_)
                return;
            layers_.reset();
            for (const auto& entry : presentations_)
                setShown(entry, entry.isShown());
            setGizmoTarget(gizmoTargetIndex_, gizmoTool_);
            if (onLayersEnded_)
                onLayersEnded_();
        }

        // Nothing unless they are shown.
        [[nodiscard]] std::optional<application::service::ShownLayer> layers() const
        {
            return layers_ ? std::optional(application::service::ShownLayer{layers_->print(), layers_->plate(), layers_->layer(), layers_->models()}) : std::nullopt;
        }

        void showLayer(std::size_t plate, std::size_t layer)
        {
            if (!layers_)
                return;
            layers_->show(plate, layer);
            redraw();
        }

        void showLayersOf(application::service::ChosenModels models)
        {
            if (!layers_)
                return;
            layers_->showOnly(std::move(models));
            redraw();
        }

        void setOnLayersEnded(std::function<void()> callback)
        {
            onLayersEnded_ = std::move(callback);
        }

        // Shows what the split of a model does (see SplitOverlay).
        void beginSplit(application::service::ModelId id)
        {
            const auto index = scene_->indexOf(id);
            if (!index)
                return;
            if (const auto box = worldBox(*index); !box.IsVoid())
                split_->begin(id, toBox(box));
        }

        void addToSplit(application::service::ModelId id, const application::service::SplitProgress::News& news)
        {
            split_->add(id, news);
        }

        void endSplit(application::service::ModelId id, bool fades)
        {
            split_->finish(id, fades);
        }

        // Draws what moves on its own as it is that many seconds after the last time. False once nothing does.
        bool advance(double seconds)
        {
            const bool wasShown = !split_->isEmpty();
            bool       isShown  = split_->advance(seconds);
            if (player_ && player_->show().isPlaying())
            {
                auto&        show   = player_->show();
                const double before = show.shown();
                isShown             = show.advance(seconds) || isShown;
                if (show.shown() != before) // step by step, there is mostly nothing new to draw
                {
                    placeShow();
                    draw();
                }
                return isShown;
            }
            if (!gliders_.empty())
            {
                // Large parts are not there yet: they all leave together.
                if (std::ranges::none_of(gliders_, [&](const Glider& glider) {
                        const auto index = scene_->indexOf(glider.model);
                        return index && presentations_[*index].shape->isPending();
                    }))
                    glideAge_ += seconds;
                placeGliders();
                if (glideAge_ >= glideLength())
                    gliders_.clear();
                draw();
                return true;
            }
            if (wasShown)
                drawOver();
            return isShown;
        }

        // Ends the current gizmo drag, if any.
        void stopGizmoDrag()
        {
            if (!gizmoDragging_)
                return;
            manipulator_->StopTransform(true);
            gizmoDragging_ = false;
            redraw(); // the room goes where it suits the model now
        }

        [[nodiscard]] bool isGizmoDragging() const noexcept
        {
            return gizmoDragging_;
        }

        // Whether every model's display data is in (see present()).
        [[nodiscard]] bool displaysReady() const
        {
            return std::ranges::none_of(presentations_, [](const Presentation& entry) { return entry.shape->isPending(); });
        }

        // Owns the OCCT viewer of one canvas: neither copied nor moved.
        Viewer(const Viewer&)            = delete;
        Viewer& operator=(const Viewer&) = delete;
        Viewer(Viewer&&)                 = delete;
        Viewer& operator=(Viewer&&)      = delete;
        ~Viewer() override               = default;

      private:
        // What the viewport shows for one scene model.
        struct Presentation
        {
            explicit Presentation(occ::handle<MeshPresentation> drawn, bool isVisible = true)
                : shape(std::move(drawn))
                , visible(isVisible)
            { }

            occ::handle<MeshPresentation>              shape;
            bool                                       visible;
            bool                                       aside       = false; // visible, but not drawn now (see SetAside())
            bool                                       highlighted = false;
            application::tasks::StrainShades           shades; // the colours it is drawn in; null: its own
            std::vector<occ::handle<MeshPresentation>> marks;  // its loads, which go where it goes

            [[nodiscard]] bool isShown() const noexcept
            {
                return visible && !aside;
            }
        };

        // How long the arrow of a force is, to the size of its model.
        static constexpr double kMarkSize = 0.2;

        // What shows where a model is cut: unlike models, forces and holds.
        [[nodiscard]] static Quantity_Color cutTint()
        {
            return {0x26 / 255.0, 0xc6 / 255.0, 0xda / 255.0, Quantity_TOC_sRGB};
        }

        // The arrow through the middle of the cutting plane, both ways.
        struct CutArrow
        {
            application::service::Vec3 center;
            application::service::Vec3 normal;
            double                     length = 0.0; // to each side
        };

        struct CutGrab
        {
            CutArrow arrow; // as it was then
            double   along = 0.0;
        };

        [[nodiscard]] static application::service::Box3 toBox(const Bnd_Box& box)
        {
            const gp_Pnt low  = box.CornerMin();
            const gp_Pnt high = box.CornerMax();
            return {{low.X(), low.Y(), low.Z()}, {high.X(), high.Y(), high.Z()}};
        }

        void removeCutPlane()
        {
            for (const auto& drawn : cutDrawn_)
                context_->Remove(drawn, false);
            cutDrawn_.clear();
            cut_.reset();
        }

        // How far along the arrow grabbed the line of sight through a canvas
        // point passes nearest to it; nothing if it goes the same way.
        [[nodiscard]] std::optional<double> alongCutArrow(const wxPoint& point) const
        {
            constexpr double kSameWay = 1e-4;
            if (!cutGrab_)
                return std::nullopt;
            const gp_Lin                     ray = rayAt(point);
            const application::service::Vec3 sight{ray.Direction().X(), ray.Direction().Y(), ray.Direction().Z()};
            const application::service::Vec3 from   = application::service::Vec3{ray.Location().X(), ray.Location().Y(), ray.Location().Z()} - cutGrab_->arrow.center;
            const double                     cosine = dot(sight, cutGrab_->arrow.normal);
            const double                     across = 1.0 - cosine * cosine;
            if (across < kSameWay)
                return std::nullopt;
            return (dot(from, cutGrab_->arrow.normal) - dot(from, sight) * cosine) / across;
        }

        // A model and its loads.
        void setShown(const Presentation& entry, bool visible)
        {
            const auto one = [&](const occ::handle<MeshPresentation>& drawn) {
                if (visible)
                    context_->Display(drawn, AIS_Shaded, kNoSelection, false);
                else
                    context_->Erase(drawn, false);
            };
            one(entry.shape);
            std::ranges::for_each(entry.marks, one);
        }

        void locate(const Presentation& entry, const TopLoc_Location& location)
        {
            context_->SetLocation(entry.shape, location);
            for (const auto& mark : entry.marks)
                context_->SetLocation(mark, location);
        }

        void addMark(Presentation& entry, const application::service::Shape& shape, const Quantity_Color& tint)
        {
            if (shape.isNull())
                return;
            const occ::handle<MeshPresentation> mark       = new MeshPresentation(shape.value());
            const auto                          generation = ++displayGeneration_;
            mark->setPending(generation);
            mark->setPrepared(generation, prepareMesh(shape));
            paintPlastic(*mark, tint);
            if (entry.isShown())
                context_->Display(mark, AIS_Shaded, kNoSelection, false);
            entry.marks.push_back(mark);
        }

        // Gives a model the colour that says whether it is selected.
        void recolour(std::size_t index)
        {
            // Vertices with colours of their own multiply this one.
            const auto& entry     = presentations_[index];
            const bool  isPainted = entry.shades || scene_->models()[index].paint;
            if (const auto own = player_ ? player_->colourOf(scene_->models()[index].id) : std::nullopt; own && !isPainted)
                paintPlastic(*entry.shape, toQuantity(*own));
            else if (const double level = entry.highlighted ? 1.0 : kUnselectedShade; isPainted)
                paintPlastic(*entry.shape, Quantity_Color(level, level, level, Quantity_TOC_RGB));
            else
                paintPlastic(*entry.shape, toQuantity(application::service::kUnpainted), entry.highlighted ? kHighlight : 0.0);
        }

        // From corner to corner of a model's box, in its own axes.
        [[nodiscard]] double sizeOf(std::size_t index) const
        {
            const auto& model = scene_->models()[index];
            if (const auto known = pickIndices_.find(model.id); known != pickIndices_.end() && known->second)
            {
                const auto box = known->second->bounds();
                return std::hypot(box[3] - box[0], box[4] - box[1], box[5] - box[2]);
            }
            Bnd_Box box;
            if (const auto mesh = model.shape.mesh(); !mesh.IsNull())
                mesh->MinMax(box, gp_Trsf(), true);
            return box.IsVoid() ? 0.0 : box.CornerMin().Distance(box.CornerMax());
        }

        // The line of sight through a canvas point, away from the eye: the
        // smallest parameter along it is the nearest hit.
        [[nodiscard]] gp_Lin rayAt(const wxPoint& point) const
        {
            double x  = 0.0;
            double y  = 0.0;
            double z  = 0.0;
            double dx = 0.0;
            double dy = 0.0;
            double dz = 0.0;
            view_->ConvertWithProj(point.x, point.y, x, y, z, dx, dy, dz);
            return {gp_Pnt(x, y, z), gp_Dir(dx, dy, dz)};
        }

        // How present() shows a model: a new one (logs its display time and
        // frames the view, unless the camera was placed since), one put back
        // (undo), a new shape for one already shown, or the same in other
        // colours.
        enum class Show : std::uint8_t
        {
            Logged,
            Quietly,
            Redisplay,
            Recoloured,
        };

        // Gives a model's presentation its display data, then shows it (if
        // visible). Small meshes, and B-Reps (drawn by AIS_Shape), at once.
        // Large meshes are prepared on a worker (normals and GPU buffers:
        // what froze the UI for half a second on Lucy) and only handed to
        // the viewer, here on the UI thread, once ready; a new model shows
        // nothing until then, a changed one keeps its previous look.
        // The click index is built next (see buildPickIndex()), once the
        // display work is done: started alongside it, it was left one worker.
        void present(application::service::ModelId id, Show show)
        {
            const auto index = scene_->indexOf(id);
            if (!index)
                return;
            const auto& model      = scene_->models()[*index];
            const auto& entry      = presentations_[*index];
            const auto& drawn      = entry.shades ? entry.shades->shape : model.shape;
            const auto  generation = ++displayGeneration_;
            entry.shape->setPending(generation);

            const bool isMesh = !drawn.mesh().IsNull();
            if (!runOnUi_ || !isMesh || drawn.triangleCount() <= kBackgroundDisplayTriangles)
            {
                std::optional<platform::benchmark::Report> report;
                platform::benchmark::measure(&report, platform::benchmark::Metrics::ALL, [&] {
                    entry.shape->setPrepared(generation, isMesh ? prepareMesh(drawn, entry.shades ? &entry.shades->shades : nullptr, model.paint.get()) : nullptr);
                    attach(*index, show);
                });
                reportDisplayed(show, model, report, std::nullopt);
                if (show != Show::Recoloured)
                    buildPickIndex(id);
                return;
            }

            if (show != Show::Redisplay && show != Show::Recoloured && entry.isShown() && !layers_)
                context_->Display(entry.shape, AIS_Shaded, kNoSelection, false); // draws nothing yet
            const auto started = std::chrono::steady_clock::now();
            platform::threading::Dispatcher::getInstance().submit(
                application::service::kDisplayPrepareOperation, [this, id, generation, show, started, shape = drawn, shades = entry.shades, paint = model.paint, runOnUi = runOnUi_] {
                    // The input size telemetry compares costs by (in this run's sample, if the user opted in).
                    platform::telemetry::annotate("triangles", static_cast<double>(shape.triangleCount()));
                    auto                                prepared   = preparedOrNone(shape, shades, paint.get());
                    const platform::benchmark::Duration background = std::chrono::steady_clock::now() - started;
                    runOnUi([this, id, generation, show, background, prepared = std::move(prepared)] {
                        const auto now = scene_->indexOf(id); // it may have moved meanwhile
                        if (!now || !presentations_[*now].shape->setPrepared(generation, prepared))
                            return; // removed, or a newer shape is being prepared
                        std::optional<platform::benchmark::Report> report;
                        platform::benchmark::measure(&report, platform::benchmark::Metrics::ALL, [&] { attach(*now, show); });
                        reportDisplayed(show, scene_->models()[*now], report, background);
                        if (show != Show::Recoloured)
                            buildPickIndex(id);
                    });
                });
        }

        // For a worker: nothing if there is no room for it, AIS_Shape then draws the model.
        static std::shared_ptr<const PreparedMesh> preparedOrNone(const geometry::occt::Shape& shape, const application::tasks::StrainShades& shades,
                                                                  const application::service::Paint* paint)
        {
            try
            {
                return prepareMesh(shape, shades ? &shades->shades : nullptr, paint);
            }
            catch (const std::bad_alloc&)
            {
                return nullptr;
            }
        }

        // Hands a presentation whose data is in to the viewer.
        void attach(std::size_t index, Show show)
        {
            const auto& entry = presentations_[index];
            brush_->dropPatches(scene_->models()[index].id);
            locate(entry, TopLoc_Location(application::service::toTrsf(scene_->models()[index].transform)));
            placeGliders();
            placeShow();
            // Shown (or hidden) before: recompute it now, or when shown again.
            if (context_->DisplayStatus(entry.shape) != PrsMgr_DisplayStatus_None)
                context_->Redisplay(entry.shape, false);
            else if (entry.isShown() && !layers_)
                // Straight to shaded, with no selection mode: displaying in the
                // default (wireframe) mode first builds a hidden presentation of
                // every edge, and OCCT's picking structures for a large mesh take
                // seconds and gigabytes on this thread. Clicks use a
                // MeshPickIndex built in the background instead (see pick()).
                context_->Display(entry.shape, AIS_Shaded, kNoSelection, false);
            if (together_)
                return; // drawn and framed with the others
            draw();
            // A background import can land mid-orbit or mid-drag: don't
            // yank the camera away from the user then.
            if (show == Show::Logged && fitOnShow_ && (!isInteracting_ || !isInteracting_()))
                frame();
        }

        // Records a display in telemetry (a no-op unless the user opted in):
        // its UI-thread step, whose longest frame is how long the UI froze,
        // and for a new model the time until it showed (import, background
        // preparation, UI step). A new model's display is also logged, after
        // the import task's own line.
        static void reportDisplayed(Show                                              show,
                                    const application::service::SceneService::Model&  model,
                                    const std::optional<platform::benchmark::Report>& report,
                                    std::optional<platform::benchmark::Duration>      background)
        {
            const auto                            measured  = report.value_or(platform::benchmark::Report{});
            const auto                            display   = measured.time.value_or(platform::benchmark::Duration::zero()) +
                                                              background.value_or(platform::benchmark::Duration::zero());
            const platform::telemetry::Attributes size      = {{"triangles", static_cast<double>(model.shape.triangleCount())}};
            auto&                                 telemetry = platform::telemetry::Telemetry::getInstance();
            telemetry.record(application::service::kDisplayOperation, measured, size);
            if (show != Show::Logged)
                return;
            platform::benchmark::Report shown;
            shown.time = model.loadDuration + display;
            telemetry.record(application::service::kModelShownOperation, shown, size);
            platform::logger::clog("[viewer] displayed '", model.name, "' (", measured,
                                   background ? "; prepared in background " + platform::benchmark::formatMilliseconds(*background) : std::string(),
                                   "; import ", platform::benchmark::formatMilliseconds(model.loadDuration), ", total ",
                                   platform::benchmark::formatMilliseconds(*shown.time), ")");
        }

        // Builds the model's MeshPickIndex on a worker thread; until it is
        // in, pick() uses its bounding box. A newer build for the same model
        // (a new mesh) wins over an older one still running.
        void buildPickIndex(application::service::ModelId id)
        {
            const auto* model = scene_->find(id);
            if (model == nullptr || !runOnUi_)
                return;
            pickIndices_.erase(id);
            const auto generation = ++pickGenerations_[id];
            platform::threading::Dispatcher::getInstance().submit(
                application::service::kPickIndexOperation, [this, id, generation, shape = model->shape, runOnUi = runOnUi_] {
                    auto index = application::service::buildPickIndex(shape);
                    runOnUi([this, id, generation, index = std::move(index)] {
                        if (pickGenerations_[id] == generation && scene_->find(id) != nullptr)
                            pickIndices_[id] = index;
                    });
                });
        }

        // A model's bounding box as placed, even while its display data is
        // being prepared (what shows it then has none).
        [[nodiscard]] Bnd_Box worldBox(std::size_t index) const
        {
            const auto& model = scene_->models()[index];
            Bnd_Box     box;
            const bool  isOnItsWay = std::ranges::any_of(gliders_, [&](const Glider& glider) { return glider.model == model.id; });
            if (!presentations_[index].shape->isPending() && !isOnItsWay)
                presentations_[index].shape->BoundingBox(box);
            if (box.IsVoid() && !model.shape.mesh().IsNull())
                return measuredBox(model);
            return box;
        }

        // The same from the model's own points: kept, as reading millions of them takes long.
        [[nodiscard]] Bnd_Box measuredBox(const application::service::SceneService::Model& model) const
        {
            constexpr int kLarge = 500'000; // triangles: worth several threads
            const auto    mesh   = model.shape.mesh();
            auto&         known  = measured_[model.id];
            if (known.mesh == mesh && known.transform == model.transform)
                return known.box;
            known = {mesh, model.transform, {}};
            if (model.shape.triangleCount() < kLarge)
            {
                mesh->MinMax(known.box, application::service::toTrsf(model.transform), true);
                return known.box;
            }
            auto&      dispatcher = platform::threading::Dispatcher::getInstance();
            const auto box        = dispatcher.run(application::service::kBoundsOperation, [&] {
                return application::service::boxAround(model.shape, application::service::placementOf(model.transform), [&](std::size_t first, std::size_t last, const std::function<void(std::size_t)>& body) { dispatcher.parallelFor(first, last, body); });
            });
            known.box.Update(box.min.x, box.min.y, box.min.z, box.max.x, box.max.y, box.max.z);
            return known.box;
        }

        [[nodiscard]] bool isValidIndex(int modelIndex) const noexcept
        {
            return modelIndex >= 0 && static_cast<std::size_t>(modelIndex) < presentations_.size();
        }

        // Moves the gizmo to the current target's pivot - which is always
        // exactly (moveX, moveY, moveZ), since a Transform rotates each
        // model around its own local origin before translating it there.
        // World-aligned axes only for now (gp::DZ()/gp::DX()); a future
        // "local" orientation mode would build this gp_Ax2 from the
        // target's own rotation instead.
        void repositionGizmoIfVisible()
        {
            if (gizmoTool_ == ModelViewerPanel::GizmoTool::None)
                return;
            if (gizmoTargetIndex_ == ModelViewerPanel::kSelectionTarget)
                positionGizmoAt({groupPivot_.X() + groupOffset_.moveX, groupPivot_.Y() + groupOffset_.moveY,
                                 groupPivot_.Z() + groupOffset_.moveZ});
            else if (isValidIndex(gizmoTargetIndex_))
                positionGizmoAt(scene_->transform(gizmoTargetIndex_));
        }

        [[nodiscard]] bool hasGizmoTarget() const noexcept
        {
            return gizmoTool_ != ModelViewerPanel::GizmoTool::None &&
                   (gizmoTargetIndex_ >= 0 || gizmoTargetIndex_ == ModelViewerPanel::kSelectionTarget);
        }

        void positionGizmoAt(const application::service::Transform& transform)
        {
            if (!hasGizmoTarget())
                return;
            manipulator_->SetPosition(
                gp_Ax2(gp_Pnt(transform.moveX, transform.moveY, transform.moveZ), gp::DZ(), gp::DX()));
        }

        // Told and drawn at the end of changeTogether() when it runs.
        void modelsChanged()
        {
            if (together_)
                toldTogether_ = true;
            else if (onModelsChanged_)
                onModelsChanged_();
        }

        // The box around the models shown, and around all they go through if they are on a show.
        [[nodiscard]] Bnd_Box shownBox() const
        {
            Bnd_Box all;
            if (layers_)
            {
                if (const auto box = layers_->bounds(); !box.empty())
                    all.Update(box.min.x, box.min.y, box.min.z, box.max.x, box.max.y, box.max.z);
                return all;
            }
            if (player_ && isWhole_)
            {
                // Around the models as they are, not all the way the parts came.
                for (std::size_t i = 0; i < presentations_.size(); ++i)
                    if (presentations_[i].visible && !player_->replaces(scene_->models()[i].id))
                    {
                        Bnd_Box box;
                        presentations_[i].shape->BoundingBox(box);
                        all.Add(box);
                    }
                return all;
            }
            if (player_)
                if (const auto box = player_->bounds(); !box.empty())
                    all.Update(box.min.x, box.min.y, box.min.z, box.max.x, box.max.y, box.max.z);
            for (std::size_t i = 0; i < presentations_.size(); ++i)
                if (presentations_[i].visible)
                    all.Add(worldBox(i));
            return all;
        }

        [[nodiscard]] wxSize sizeOfWindow() const
        {
            int width  = 0;
            int height = 0;
            view_->Window()->Size(width, height);
            return {width, height};
        }

        // Has the view take the size of its window, and its proportions. OCCT
        // asks the X server for it, on a connection of its own: when GTK tells
        // of a new size, the server may not know it yet, and gives the old one.
        void fitWindow()
        {
            fitted_ = sizeOfWindow(); // first: if it changes meanwhile, the next drawing sees it
            view_->MustBeResized();
        }

        // Every drawing of the view goes through here.
        void draw()
        {
            if (sizeOfWindow() != fitted_)
                fitWindow();
            isResized_ = false;
            if (layers_)
                layers_->showBed(!workshop_->isOn());
            if (workshop_ && workshop_->isOn())
            {
                prepareWorkshop();
                const auto start = std::chrono::steady_clock::now();
                view_->Redraw();
                if (quality_.drawn(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count()))
                    applyQuality();
                return;
            }
            view_->Redraw();
        }

        void prepareWorkshop()
        {
            if (player_)
            {
                const auto shown = shownBox();
                auto       rests = player_->restingBounds();
                for (std::size_t i = 0; i < presentations_.size(); ++i)
                    if (const auto id = scene_->models()[i].id; presentations_[i].visible && !player_->colourOf(id) && !player_->replaces(id))
                        rests.add(toBox(worldBox(i)));
                workshop_->prepareStage({.all = toBox(shown), .resting = rests}, player_->standing([&](application::service::ModelId id) {
                    const auto index = scene_->indexOf(id);
                    return index && presentations_[*index].visible;
                }));
                return;
            }
            std::vector<WorkshopScene::Model> shown;
            if (layers_) // the room stays around the models, where they are on the plate
            {
                const auto& print = *layers_->print();
                for (const auto& item : print.plates[layers_->plate()].items)
                {
                    const auto& model = print.models[item.model];
                    auto        place = application::service::placementOf(model.transform);
                    place.move        = place.move + item.move + print.origin;
                    shown.push_back({model.id, model.shape, toTransform(place)});
                }
                workshop_->prepare(shown, false);
                return;
            }
            shown.reserve(presentations_.size());
            for (std::size_t i = 0; i < presentations_.size(); ++i)
                if (const auto& model = scene_->models()[i]; presentations_[i].visible && !presentations_[i].shape->isPending())
                    shown.push_back({model.id, model.shape, model.transform});
            workshop_->prepare(shown, gizmoDragging_);
        }

        // Draws what is over the models again, on the last picture of them: that has to be as large as the view.
        void drawOver()
        {
            if (isResized_)
                draw();
            else
                viewer_->RedrawImmediate();
        }

        // How long the gliders take: they wait for a moment, then leave one after the other.
        static constexpr double kGlideHold = 0.45;
        static constexpr double kGlideWay  = 1.0;
        static constexpr double kGlideGaps = 0.6; // between the first and the last

        [[nodiscard]] double glideLength() const
        {
            return kGlideHold + kGlideWay + (gliders_.size() > 1 ? kGlideGaps : 0.0);
        }

        // Draws what is on the show where it is now.
        void placeShow()
        {
            if (!player_)
                return;
            for (const auto& [id, at] : player_->places())
                if (const auto index = scene_->indexOf(id))
                    locate(presentations_[*index], TopLoc_Location(application::service::toTrsf(at)));
            player_->placeLoose();
            placeJoints();
        }

        // Shows the joints of the models that are shown put together, where they are, and no others.
        void placeJoints()
        {
            for (const auto& [id, joints] : joints_)
            {
                const auto at = shownAt(id);
                if (!at)
                {
                    context_->Erase(joints.drawn, false);
                    continue;
                }
                const auto model = modelPlacement(joints.part, application::service::placementOf(*at));
                context_->SetLocation(joints.drawn, TopLoc_Location(application::service::toTrsf(toTransform(model))));
                context_->Display(joints.drawn, AIS_Shaded, kNoSelection, false);
            }
        }

        // Draws the models as the scene has them again.
        void dropShow()
        {
            if (!player_)
                return;
            const auto               parts = player_->places();
            std::vector<std::size_t> hidden;
            for (std::size_t i = 0; i < presentations_.size(); ++i)
                if (player_->replaces(scene_->models()[i].id))
                    hidden.push_back(i);
            player_.reset();
            placeJoints();
            for (const auto i : hidden)
                setShown(presentations_[i], presentations_[i].isShown());
            for (const auto& [id, at] : parts)
                if (const auto index = scene_->indexOf(id))
                {
                    recolour(*index);
                    restoreLocation(static_cast<int>(*index));
                }
        }

        void placeGliders()
        {
            const double gap = gliders_.size() > 1 ? kGlideGaps / static_cast<double>(gliders_.size() - 1) : 0.0;
            for (std::size_t i = 0; i < gliders_.size(); ++i)
            {
                const auto& glider = gliders_[i];
                const auto  index  = scene_->indexOf(glider.model);
                if (!index)
                    continue;
                const auto&  to  = scene_->transform(static_cast<int>(*index));
                const double way = std::clamp((glideAge_ - kGlideHold - gap * static_cast<double>(i)) / kGlideWay, 0.0, 1.0);
                if (way >= 1.0)
                {
                    locate(presentations_[*index], TopLoc_Location(application::service::toTrsf(to)));
                    continue;
                }
                const double share = way * way * (3.0 - 2.0 * way);
                auto         now   = between(glider.from, application::service::placementOf(to), share);
                now.move           = now.move + glider.detour * std::sin(way * std::numbers::pi);
                locate(presentations_[*index], TopLoc_Location(application::service::toTrsf(toTransform(now))));
            }
        }

        // From the next drawing on.
        void applyQuality()
        {
            const bool inWorkshop           = workshop_->isOn();
            auto&      rendering            = view_->ChangeRenderingParams();
            rendering.NbMsaaSamples         = inWorkshop ? quality_.level().smoothing : 0;
            rendering.RenderResolutionScale = inWorkshop ? quality_.level().resolution : 1.0F;
        }

        // Has the camera see every model shown, and draws them.
        void frame()
        {
            if (sizeOfWindow() != fitted_)
                fitWindow(); // how far the camera goes depends on it
            if (const auto box = shownBox(); workshop_->isOn() && !box.IsVoid())
                lookAt(box, player_ || layers_ ? 0.8 : 0.62);
            else if ((player_ || layers_) && !box.IsVoid()) // not only around what is drawn now
                view_->FitAll(box, 0.1, false);
            else
                view_->FitAll(0.1, false);
            draw();
        }

        // Has a box in the middle of the workshop's view, as large as that share of it: with some of what is around.
        void lookAt(const Bnd_Box& box, double share)
        {
            const auto&  camera = view_->Camera();
            const gp_Pnt middle = box.Center().value_or(gp_Pnt());
            const gp_Vec ahead(camera->Direction());
            const gp_Vec up(camera->OrthogonalizedUp());
            const gp_Vec side = ahead.Crossed(up);
            const double tall = share * std::tan(camera->FOVy() * std::numbers::pi / 360.0);
            const double wide = tall * camera->Aspect();
            const gp_XYZ half = (box.CornerMax().XYZ() - box.CornerMin().XYZ()) / 2.0;
            double       away = 1e-3;
            for (const double x : {-1.0, 1.0})
                for (const double y : {-1.0, 1.0})
                    for (const double z : {-1.0, 1.0})
                    {
                        const gp_Vec corner(half.X() * x, half.Y() * y, half.Z() * z);
                        away = std::max({away, std::abs(corner.Dot(side)) / wide - corner.Dot(ahead), std::abs(corner.Dot(up)) / tall - corner.Dot(ahead)});
                    }
            camera->SetEyeAndCenter(middle.Translated(ahead * -away), middle);
        }

        // Turns the camera around what is shown as someone would: never leaning
        // to a side, and no further than right above or right below.
        void walkAround(const wxPoint& to)
        {
            constexpr double kSteepest = 1.53; // just under 90 degrees
            int              width     = 1;
            int              height    = 1;
            view_->Window()->Size(width, height);
            const double turn = -1.5 * std::numbers::pi * (to.x - walkedTo_.x) / std::max(width, 1);
            const double rise = std::numbers::pi * (to.y - walkedTo_.y) / std::max(height, 1);
            walkedTo_         = to;

            const auto&  camera = view_->Camera();
            const auto   box    = shownBox();
            const gp_Pnt middle = box.Center().value_or(camera->Center());
            const double now    = std::asin(std::clamp(-camera->Direction().Z(), -1.0, 1.0));
            gp_Trsf      lower; // to the right of the camera, a positive turn lowers it
            lower.SetRotation(gp_Ax1(middle, sideOf(*camera)), now - std::clamp(now + rise, -kSteepest, kSteepest));
            gp_Trsf around;
            around.SetRotation(gp_Ax1(middle, gp_Dir(0.0, 0.0, 1.0)), turn);
            camera->Transform(around * lower);
            stand();
            redraw();
        }

        // What is to the right of a camera, level.
        static gp_Dir sideOf(const Graphic3d_Camera& camera)
        {
            const gp_Vec side = gp_Vec(camera.Direction()).Crossed(gp_Vec(0.0, 0.0, 1.0));
            return side.Magnitude() > 1e-6 ? gp_Dir(side) : camera.Up().Crossed(gp_Dir(0.0, 0.0, 1.0));
        }

        // The camera upright, whatever it was before.
        void stand()
        {
            const auto& camera = view_->Camera();
            if (std::abs(camera->Direction().Z()) < 0.9999) // else what is up in the picture is as good as any
                camera->SetUp(gp_Dir(0.0, 0.0, 1.0));
            camera->OrthogonalizeUp();
        }

        // An empty room, as seen by someone who stands in front of the desk.
        void lookAround()
        {
            view_->SetProj(0.42, -1.0, 0.42);
            const auto& camera = view_->Camera();
            camera->SetCenter(gp_Pnt(0.0, 0.0, 60.0));
            camera->SetScale(620.0);
        }

        // What shines on the models: in the workshop, its lamps, which stay
        // where they are; on their own, headlights.
        void light(bool inWorkshop)
        {
            // As a grey: OCCT only goes by the intensity of a light for the ambient one.
            const auto set = [](const occ::handle<V3d_DirectionalLight>& light, const gp_Dir& towards, double strength, bool isHeadlight) {
                light->SetHeadlight(isHeadlight);
                light->SetDirection(towards);
                light->SetColor(Quantity_Color(strength, strength, strength, Quantity_TOC_RGB));
            };
            if (inWorkshop)
                set(keyLight_, gp_Dir(0.45, 0.35, -0.9), 0.62, false);
            else
                set(keyLight_, gp_Dir(0.5, -0.8, -0.8), 0.75, true);
            set(fillLight_, gp_Dir(-0.75, 0.15, -0.6), inWorkshop ? 0.42 : 0.34, true);
            ambientLight_->SetIntensity(inWorkshop ? 0.34F : 0.3F);
            viewer_->UpdateLights();
        }

        void redraw()
        {
            if (!together_)
                draw();
        }

        application::service::SceneService*     scene_;
        const application::service::ModelLoads* loads_;

        occ::handle<V3d_Viewer> viewer_;
        occ::handle<V3d_View>   view_;
        // What shines on the models: see light(). The main light comes from
        // above on the left, over the user's shoulder, and a weaker one from
        // the right: two faces of a box are then never just as bright, which
        // would hide the edge between them.
        occ::handle<V3d_DirectionalLight>   keyLight_     = new V3d_DirectionalLight();
        occ::handle<V3d_DirectionalLight>   fillLight_    = new V3d_DirectionalLight();
        occ::handle<V3d_AmbientLight>       ambientLight_ = new V3d_AmbientLight(Quantity_NOC_WHITE);
        occ::handle<AIS_InteractiveContext> context_;

        // One entry per scene model, at the same index.
        std::vector<Presentation> presentations_;
        bool                      smoothShading_ = true;
        // Tells present()'s background results apart (see MeshPresentation::setPending()).
        std::uint64_t displayGeneration_ = 0;
        // Whether a model shown later frames the view: set by each new
        // model, cleared once the camera is placed (by the user or a restore).
        bool           fitOnShow_ = false;
        DrawingQuality quality_;           // of the workshop
        bool           isResized_ = false; // since the last drawing
        wxSize         fitted_;            // of the window, when the view last took it
        // Where the mouse was when the camera last turned around the models, in the workshop.
        wxPoint walkedTo_;
        // changeTogether() is running, and models came or went since.
        bool together_     = false;
        bool toldTogether_ = false;

        occ::handle<AIS_Manipulator>                       manipulator_;
        occ::handle<AIS_Shape>                             manipulatorProxy_;
        std::optional<CutArrow>                            cut_; // the cutting plane shown, if one is
        std::vector<occ::handle<AIS_Shape>>                cutDrawn_;
        std::vector<occ::handle<AIS_Shape>>                points_; // drawn by showPoints()
        std::optional<CutGrab>                             cutGrab_;
        int                                                gizmoTargetIndex_ = -1;
        ModelViewerPanel::GizmoTool                        gizmoTool_        = ModelViewerPanel::GizmoTool::None;
        bool                                               gizmoDragging_    = false;
        application::service::Transform                    dragStart_;
        gp_Pnt                                             groupPivot_;
        application::service::Transform                    groupOffset_;
        std::function<void()>                              onModelsChanged_;
        std::function<bool()>                              isInteracting_;
        std::function<void(application::service::ModelId)> onTurned_;
        std::function<void(std::function<void()>)>         runOnUi_;
        std::unique_ptr<BrushOverlay>                      brush_; // once context_ is there, as the next one
        std::unique_ptr<SplitOverlay>                      split_;

        // Boxes measuredBox() worked out, and what of.
        struct Measured
        {
            occ::handle<Poly_Triangulation> mesh;
            application::service::Transform transform;
            Bnd_Box                         box;
        };

        mutable std::map<application::service::ModelId, Measured> measured_;
        std::vector<Glider>                                       gliders_; // in the order they leave
        double                                                    glideAge_ = 0.0;
        std::optional<AssemblyPlayer>                             player_;          // while split models go back together
        bool                                                      isWhole_ = false; // they only are together: nothing is played

        // A split model's joints, each in the colour of its strain.
        struct Joints
        {
            application::service::Assembly::Part part; // one of its own, to know where the model is
            occ::handle<MeshPresentation>        drawn;
        };

        std::map<application::service::ModelId, Joints> joints_; // by that part
        std::optional<LayerView>                        layers_; // while what would be printed is shown
        std::function<void()>                           onLayersEnded_;
        std::unique_ptr<WorkshopScene>                  workshop_; // once view_ is there
        // Built in the background (see buildPickIndex()); null when the
        // model has no triangles; absent while building.
        std::map<application::service::ModelId, std::shared_ptr<const application::service::MeshPickIndex>> pickIndices_;
        std::map<application::service::ModelId, std::uint64_t>                                              pickGenerations_;
    };

    ModelViewerPanel::ModelViewerPanel(wxWindow* parent)
        : wxPanel(parent, wxID_ANY)
        // Results come back on the UI thread; pending ones die with the panel.
        , tasks_([this](const std::function<void()>& callback) { CallAfter(callback); })
    {
        wxGLAttributes attributes;
        attributes.PlatformDefaults().RGBA().DoubleBuffer().Depth(24).Stencil(8).EndList();

        canvas_  = new wxGLCanvas(this, attributes, wxID_ANY, wxDefaultPosition,
                                  wxDefaultSize, wxFULL_REPAINT_ON_RESIZE);
        context_ = std::make_unique<wxGLContext>(canvas_);

        auto* sizer = new wxBoxSizer(wxVERTICAL);
        sizer->Add(canvas_, 1, wxEXPAND);
        SetSizer(sizer);

        canvas_->Bind(wxEVT_PAINT, [this](const wxPaintEvent& /*event*/) { onPaint(); });
        canvas_->Bind(wxEVT_SIZE, &ModelViewerPanel::onSize, this);
        canvas_->Bind(wxEVT_LEFT_DOWN, &ModelViewerPanel::onMouseDown, this);
        canvas_->Bind(wxEVT_LEFT_UP, &ModelViewerPanel::onMouseUp, this);
        canvas_->Bind(wxEVT_MIDDLE_DOWN, &ModelViewerPanel::onMouseDown, this);
        canvas_->Bind(wxEVT_MIDDLE_UP, &ModelViewerPanel::onMouseUp, this);
        canvas_->Bind(wxEVT_MOTION, &ModelViewerPanel::onMouseMove, this);
        canvas_->Bind(wxEVT_MOUSEWHEEL, &ModelViewerPanel::onMouseWheel, this);
        canvas_->Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent& event) {
            if (brush() != nullptr && initialized_ && viewer_ != nullptr)
                viewer_->showBrush(std::nullopt, 0.0);
            event.Skip();
        });
        // The mouse-up never comes when the capture is lost (e.g. a dialog
        // pops up mid-drag): end the drag as if it did.
        canvas_->Bind(wxEVT_MOUSE_CAPTURE_LOST, [this](wxMouseCaptureLostEvent&) {
            releaseGizmo();
            endStroke();
            cut_dragging_  = false;
            rotating_      = false;
            panning_       = false;
            click_pending_ = false;
        });

        // wxBG_STYLE_PAINT must be set on the canvas itself, not just the
        // wrapping panel: it is canvas_ that OpenGL paints into. Without
        // this (and the no-op erase handler below), GTK still erases the
        // canvas to its default background colour between GL frames during
        // rapid interactive repaint (dragging to orbit/pan), which showed
        // up as the view flickering as if its brightness were changing.
        canvas_->SetBackgroundStyle(wxBG_STYLE_PAINT);
        canvas_->Bind(wxEVT_ERASE_BACKGROUND, [](wxEraseEvent&) { });
        SetBackgroundStyle(wxBG_STYLE_PAINT);

        selection_.setOnChanged([this] { onSelectionChanged(); });
        strain_timer_.Bind(wxEVT_TIMER, [this](wxTimerEvent&) { updateStrain(); });
        animation_timer_.Bind(wxEVT_TIMER, [this](wxTimerEvent&) { animate(); });
        Bind(wxEVT_IDLE, &ModelViewerPanel::onIdle, this);

        declareSettings();
        precision_subscription_ = platform::settings::SettingsRegistry::getInstance().subscribe(
            kMeshPrecisionSetting, [this](const std::string& value) { onPrecisionChanged(value); });
        brep_subscription_ = platform::settings::SettingsRegistry::getInstance().subscribe(
            kComputeBRepSetting, [this](const std::string& value) { onComputeBRepChanged(value); });
        smooth_shading_subscription_ = platform::settings::SettingsRegistry::getInstance().subscribe(
            kSmoothShadingSetting, [this](const std::string& value) {
                if (initialized_ && viewer_ != nullptr)
                    viewer_->setSmoothShading(value == "1");
            });
        workshop_subscription_ = platform::settings::SettingsRegistry::getInstance().subscribe(
            kWorkshopSetting, [this](const std::string& value) {
                if (initialized_ && viewer_ != nullptr)
                    viewer_->setWorkshop(value == "1");
            });
    }

    ModelViewerPanel::~ModelViewerPanel()
    {
        {
            // Background work finishing from now on drops its result.
            const std::scoped_lock lock(mailbox_->mutex);
            mailbox_->panel = nullptr;
        }
        // Running work references the scene and the viewer: stop it first.
        tasks_.cancelAllAndWait();
    }

    application::tasks::TaskManager& ModelViewerPanel::tasks() noexcept
    {
        return tasks_;
    }

    void ModelViewerPanel::newFile()
    {
        try
        {
            initializeViewer();
            if (!scene_.empty())
                recordEdit();
            tasks_.submit(application::tasks::clearTask(scene_, *viewer_));
        }
        catch (const std::exception& error)
        {
            wxLogError("%s", tr("viewer.error.create", {{"error", wxString::FromUTF8(error.what())}}));
        }
    }

    void ModelViewerPanel::onPrecisionChanged(const std::string& value)
    {
        const MeshPrecision                        precision = toPrecision(value);
        std::vector<application::service::ModelId> stale;
        for (const auto& model : scene_.models())
            if (const auto current = model.shape.precision(); current && *current != precision)
                stale.push_back(model.id);
        if (stale.empty() || !initialized_)
            return;

        const wxString precisionName =
            tr(precision == MeshPrecision::Double ? "settings.import.precision_double" : "settings.import.precision_single");
        const wxString message = tr("viewer.precision.message",
                                    {{"count", wxString::Format("%zu", stale.size())}, {"precision", precisionName}});
        if (!confirmConvertLoaded(LoadedModelsQuestion::Precision, stale.size(), message))
            return;
        for (const auto id : stale)
            tasks_.submit(application::tasks::precisionTask(scene_, *viewer_, id, precision));
    }

    void ModelViewerPanel::onComputeBRepChanged(const std::string& value)
    {
        if (value != "1" || !initialized_)
            return;
        std::vector<application::service::ModelId> missing;
        for (const auto& model : scene_.models())
            if (application::tasks::needsConversion(tasks_, scene_, model.id))
                missing.push_back(model.id);
        if (missing.empty())
            return;

        const wxString message = tr("viewer.brep.message", {{"count", wxString::Format("%zu", missing.size())}});
        if (!confirmConvertLoaded(LoadedModelsQuestion::BRep, missing.size(), message))
            return;
        for (const auto id : missing)
            application::tasks::submitConversion(tasks_, scene_, *viewer_, id);
    }

    bool ModelViewerPanel::confirmConvertLoaded(LoadedModelsQuestion question, std::size_t models, const wxString& message)
    {
        if (confirm_convert_loaded_)
            return confirm_convert_loaded_(question, models);
        wxMessageDialog dialog(this, message, tr("viewer.convert_loaded.title"), wxYES_NO | wxYES_DEFAULT | wxICON_QUESTION);
        dialog.SetYesNoLabels(tr("viewer.convert_loaded.convert"), tr("viewer.convert_loaded.keep"));
        return dialog.ShowModal() == wxID_YES;
    }

    void ModelViewerPanel::openFile()
    {
        const auto path = ui::dialogs::openFile(
            this, tr("viewer.import.title"), tr("viewer.filter.stl"));
        if (!path)
            return;

        loadFile(toPath(*path));
    }

    void ModelViewerPanel::saveFile()
    {
        wxFileDialog dialog(
            this,
            tr("viewer.export.title"),
            "",
            "model.stl",
            tr("viewer.filter.export"),
            wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
        if (dialog.ShowModal() != wxID_OK)
            return;

        exportFile(toPath(dialog.GetPath()));
    }

    bool ModelViewerPanel::loadFile(const std::filesystem::path& path)
    {
        try
        {
            initializeViewer();
            const auto& settings = platform::settings::SettingsRegistry::getInstance();
            auto        task     = application::tasks::importTask(scene_, *viewer_, path,
                                                                  toPrecision(settings.get(kMeshPrecisionSetting)));
            // The step is the model coming in, when it does.
            task.apply = [this, apply = std::move(task.apply)] {
                recordEdit();
                apply();
            };
            if (settings.isOn(kComputeBRepSetting))
            {
                // Once the model is in (a failed import converts nothing).
                const auto id = task.writes.front();
                task.apply    = [this, id, apply = std::move(task.apply)] {
                    apply();
                    application::tasks::submitConversion(tasks_, scene_, *viewer_, id);
                };
            }
            tasks_.submit(std::move(task));
            return true;
        }
        catch (const std::exception& error)
        {
            wxLogError("%s", tr("viewer.error.import", {{"error", wxString::FromUTF8(error.what())}}));
            return false;
        }
    }

    bool ModelViewerPanel::exportFile(const std::filesystem::path& path)
    {
        // A model still being imported counts: the export queues behind it.
        const auto& reserved      = scene_.reservedIds();
        const bool  importPending = std::ranges::any_of(reserved,
                                                        [this](application::service::ModelId id) { return tasks_.wouldWait(id); });
        if (scene_.empty() && !importPending)
        {
            wxLogError("%s", tr("viewer.error.export_empty"));
            return false;
        }
        if (wxString(path.extension().native()).IsSameAs(".3mf", false))
        {
            const auto numbers  = std::views::iota(0, static_cast<int>(scene_.size()));
            auto       settings = print_settings_ ? print_settings_() : application::service::PrintSettings{};
            if (settings.slicer == application::service::Slicer::Splinter3D) // writes no 3MF file
                settings.slicer = application::service::Slicer::Any;
            return exportPrint({numbers.begin(), numbers.end()}, settings, path);
        }
        tasks_.submit(application::tasks::exportTask(scene_, path));
        return true;
    }

    void ModelViewerPanel::initializeViewer()
    {
        if (initialized_)
            return;

        // The only place that binds wx's own GL context. From here on,
        // OpenGl_GraphicDriver (created inside Viewer) manages and binds
        // its own separate GL context internally on every View::Redraw().
        // Re-binding wx's context before each redraw/swap - as this used
        // to do everywhere below - made rendering alternate between two
        // independently configured contexts (only one of which ever had
        // OCCT's lighting set up), which showed up as the view randomly
        // going dark and flickering during interaction.
        canvas_->SetCurrent(*context_);
        viewer_ = std::make_unique<Viewer>(canvas_, scene_, loads_);
        viewer_->setSmoothShading(platform::settings::SettingsRegistry::getInstance().isOn(kSmoothShadingSetting));
        initialized_ = true;
        viewer_->setOnModelsChanged([this] { notifyModelStateChanged(); });
        viewer_->setOnLayersEnded([this] { tellLayersChanged(); });
        mailbox_->panel = this;
        viewer_->setRunOnUi([mailbox = mailbox_](const std::function<void()>& callback) {
            const std::scoped_lock lock(mailbox->mutex);
            if (mailbox->panel != nullptr)
                mailbox->panel->CallAfter(callback);
        });
        loads_.setShownAt([this](application::service::ModelId id) { return viewer_ != nullptr ? viewer_->shownAt(id) : std::nullopt; });
        viewer_->setOnTurned([this](application::service::ModelId id) { outdateStrain(id); });
        viewer_->setIsInteracting([this] { return rotating_ || panning_ || gizmo_dragging_ || cut_dragging_; });
        viewer_->setSurroundings(printer_, wx::theme::ThemeManager::get().isDark());
        viewer_->setWorkshop(platform::settings::SettingsRegistry::getInstance().isOn(kWorkshopSetting));
        showAdoptedModels();
    }

    ModelViewerPanel::ModelsSnapshot ModelViewerPanel::SnapshotModels() const
    {
        if (adopted_) // not shown yet: still what was adopted
            return *adopted_;
        return {scene_.models(), GetModelVisibility(), selection_.ids(),
                initialized_ ? std::optional(viewer_->cameraState()) : std::nullopt, loads_, splits_};
    }

    void ModelViewerPanel::AdoptModels(ModelsSnapshot snapshot)
    {
        snapshot.visibility.resize(snapshot.models.size(), true);
        if (!adopted_)
            adopted_ = std::move(snapshot);
        else
        {
            auto& adopted = *adopted_;
            adopted.models.insert(adopted.models.end(), std::make_move_iterator(snapshot.models.begin()),
                                  std::make_move_iterator(snapshot.models.end()));
            adopted.visibility.insert(adopted.visibility.end(), snapshot.visibility.begin(), snapshot.visibility.end());
            adopted.selected.insert(adopted.selected.end(), snapshot.selected.begin(), snapshot.selected.end());
            adopted.loads.adopt(snapshot.loads);
            adopted.splits.adopt(snapshot.splits);
            if (snapshot.camera)
                adopted.camera = snapshot.camera;
        }
        if (initialized_)
            showAdoptedModels();
        else // once shown, without waiting for a first paint, which may never come (Windows)
            CallAfter([this] {
#if defined(__WXGTK__)
                if (!canvas_->IsShownOnScreen())
                    return; // there is nothing to draw in yet; the first paint always comes here
#endif
                try
                {
                    initializeViewer();
                }
                catch (const std::exception& error)
                {
                    wxLogError("%s", tr("viewer.error.init", {{"error", wxString::FromUTF8(error.what())}}));
                }
            });
    }

    void ModelViewerPanel::showAdoptedModels()
    {
        if (!adopted_)
            return;
        ModelsSnapshot adopted = std::move(*adopted_);
        adopted_.reset();
        loads_.adopt(adopted.loads);
        splits_.adopt(adopted.splits);
        for (std::size_t i = 0; i < adopted.models.size(); ++i)
        {
            auto& model = adopted.models[i];
            viewer_->addModel(model.id, model.name, std::move(model.shape), model.loadDuration);
            if (model.brep)
                viewer_->setBRep(model.id, std::move(*model.brep));
            viewer_->setTransform(model.id, model.transform);
            if (!adopted.visibility[i])
                if (const auto index = scene_.indexOf(model.id))
                    viewer_->setModelVisibility(static_cast<int>(*index), false);
        }
        if (adopted.camera)
            viewer_->setCamera(*adopted.camera);
        else
            viewer_->fitAll();
        for (const auto id : adopted.selected)
            if (const auto index = scene_.indexOf(id); index && isSelectable(static_cast<int>(*index)) && !selection_.contains(id))
                selection_.toggle(id);
    }

    bool ModelViewerPanel::hasModel() const
    {
        return !scene_.empty();
    }

    std::vector<wxString> ModelViewerPanel::GetModelNames() const
    {
        const std::vector<std::string> utf8 = scene_.names();
        std::vector<wxString>          names(utf8.size());
        std::ranges::transform(utf8, names.begin(), [](const std::string& name) { return wxString::FromUTF8(name); });
        return names;
    }

    std::vector<application::service::ModelId> ModelViewerPanel::GetKnownModelIds() const
    {
        auto ids = history_.models();
        std::ranges::copy_if(GetModelIds(), std::back_inserter(ids), [&](application::service::ModelId id) { return std::ranges::find(ids, id) == ids.end(); });
        return ids;
    }

    std::vector<application::service::ModelId> ModelViewerPanel::GetModelIds() const
    {
        return scene_.ids();
    }

    std::vector<bool> ModelViewerPanel::GetModelVisibility() const
    {
        if (!initialized_ || viewer_ == nullptr)
            return {};
        return viewer_->modelVisibility();
    }

    void ModelViewerPanel::SetModelVisibility(int modelIndex, bool visible)
    {
        if (!initialized_ || viewer_ == nullptr)
            return;
        viewer_->setModelVisibility(modelIndex, visible);
        if (!visible && modelIndex >= 0 && static_cast<std::size_t>(modelIndex) < scene_.size())
            selection_.remove(scene_.models()[static_cast<std::size_t>(modelIndex)].id);
    }

    std::vector<int> ModelViewerPanel::GetSelectedIndices() const
    {
        std::vector<int> indices;
        for (const auto id : selection_.ids())
            if (const auto index = scene_.indexOf(id))
                indices.push_back(static_cast<int>(*index));
        return indices;
    }

    void ModelViewerPanel::SelectOnly(int modelIndex)
    {
        if (isSelectable(modelIndex))
            selection_.selectOnly(scene_.models()[static_cast<std::size_t>(modelIndex)].id);
    }

    void ModelViewerPanel::Select(const std::vector<int>& modelIndices)
    {
        std::vector<application::service::ModelId> ids;
        for (const int index : modelIndices)
            if (isSelectable(index))
                ids.push_back(scene_.models()[static_cast<std::size_t>(index)].id);
        selection_.set(ids);
    }

    void ModelViewerPanel::ToggleSelected(int modelIndex)
    {
        if (isSelectable(modelIndex))
            selection_.toggle(scene_.models()[static_cast<std::size_t>(modelIndex)].id);
    }

    void ModelViewerPanel::ClearSelection()
    {
        selection_.clear();
    }

    void ModelViewerPanel::SetOnSelectionChanged(std::function<void()> callback)
    {
        on_selection_changed_ = std::move(callback);
    }

    void ModelViewerPanel::SetOnModelClicked(std::function<void(application::service::ModelId)> callback)
    {
        on_model_clicked_ = std::move(callback);
    }

    void ModelViewerPanel::SetOnBackgroundClicked(std::function<void()> callback)
    {
        on_background_clicked_ = std::move(callback);
    }

    int ModelViewerPanel::PickModelAt(const wxPoint& point) const
    {
        if (!initialized_ || viewer_ == nullptr)
            return -1;
        return viewer_->pick(point);
    }

    bool ModelViewerPanel::isSelectable(int modelIndex) const
    {
        return initialized_ && viewer_ != nullptr && modelIndex >= 0 && static_cast<std::size_t>(modelIndex) < scene_.size();
    }

    void ModelViewerPanel::handleClick(const wxPoint& point, bool toggle)
    {
        if (GetLayers())
            return; // there are no models to click on, and those selected are what is shown
        if (painting_.tool)
        {
            if (brush() == nullptr)
                fillAt(point);
            return; // beside a model, it is a stroke that missed
        }
        if (picked_)
        {
            const auto told = picked_; // it may call SetPickTool()
            if (const auto found = viewer_ != nullptr ? viewer_->surfaceAt(point) : std::nullopt)
                told(found->first, found->second);
            return;
        }
        if (load_tool_.tool != application::service::LoadTool::None)
        {
            placeLoad(point);
            return;
        }
        const int picked = PickModelAt(point);
        if (picked >= 0)
        {
            if (toggle)
                ToggleSelected(picked);
            else
                SelectOnly(picked);
            if (!toggle && on_model_clicked_)
                on_model_clicked_(scene_.models()[static_cast<std::size_t>(picked)].id);
        }
        else if (!toggle)
        {
            ClearSelection();
            if (on_background_clicked_)
                on_background_clicked_();
        }
        if (initialized_)
            viewer_->paint();
    }

    void ModelViewerPanel::onSelectionChanged()
    {
        resetGroup();
        if (initialized_ && viewer_ != nullptr)
        {
            for (std::size_t i = 0; i < scene_.size(); ++i)
                viewer_->setHighlighted(static_cast<int>(i), selection_.contains(scene_.models()[i].id));
            viewer_->paint();
        }
        if (on_selection_changed_)
            on_selection_changed_();
    }

    std::vector<int> ModelViewerPanel::DuplicateModels(const std::vector<int>& modelIndices, int copies)
    {
        std::vector<int> added;
        if (!initialized_ || viewer_ == nullptr)
            return added;
        // By id: adding a model may move the others in memory.
        const auto sources = idsOf(modelIndices);
        if (!sources.empty() && copies > 0)
            recordEdit();
        for (int copy = 0; copy < copies; ++copy)
            for (const auto id : sources)
            {
                const auto* const source      = scene_.find(id);
                const auto        sourceIndex = scene_.indexOf(id);
                if (source == nullptr || !sourceIndex)
                    continue;
                const bool visible = viewer_->modelVisibility()[*sourceIndex];
                const auto model   = *source; // shapes are shared handles: cheap
                viewer_->addModel(0, application::service::SceneService::baseName(model.name), model.shape, model.loadDuration);
                const auto copyId = scene_.models().back().id;
                if (model.brep)
                    viewer_->setBRep(copyId, *model.brep);
                viewer_->setForm(copyId, {model.shape, model.transform, model.stretch, model.paint});
                loads_.copy(id, copyId);
                viewer_->drawLoads(copyId);
                const int index = static_cast<int>(scene_.size() - 1);
                if (!visible)
                    viewer_->setModelVisibility(index, false);
                added.push_back(index);
            }
        if (on_loads_changed_)
            on_loads_changed_();
        return added;
    }

    void ModelViewerPanel::RemoveModel(int modelIndex)
    {
        RemoveModels({modelIndex});
    }

    void ModelViewerPanel::RemoveModels(const std::vector<int>& modelIndices)
    {
        if (!initialized_ || viewer_ == nullptr)
            return;
        // By id: a removal can apply at once and shift the models after it.
        const auto ids = idsOf(modelIndices);
        if (ids.empty())
        {
            notifyModelStateChanged(); // nothing to remove; listeners still resync
            return;
        }
        recordEdit();
        for (const auto id : ids)
            tasks_.submit(application::tasks::removeTask(scene_, *viewer_, id));
    }

    std::vector<application::service::ModelId> ModelViewerPanel::idsOf(const std::vector<int>& modelIndices) const
    {
        std::vector<application::service::ModelId> ids;
        for (const int index : modelIndices)
            if (index >= 0 && static_cast<std::size_t>(index) < scene_.size())
                ids.push_back(scene_.models()[static_cast<std::size_t>(index)].id);
        return ids;
    }

    std::size_t ModelViewerPanel::SplitModels(const std::vector<int>& modelIndices, const application::tasks::SectionOptions& options,
                                              const SplitCallback& done)
    {
        if (!initialized_ || viewer_ == nullptr)
            return 0;
        std::size_t started = 0;
        for (const auto id : idsOf(modelIndices))
            if (!application::tasks::isBeingReplaced(tasks_, id))
            {
                splitModel(id, options, done);
                ++started;
            }
        return started;
    }

    void ModelViewerPanel::splitModel(application::service::ModelId id, const application::tasks::SectionOptions& options, const SplitCallback& done)
    {
        auto own         = options;
        own.loads        = loads_.of(id);
        own.loads.weight = options.loads.weight;
        own.core         = coreOf();
        // What a part of a split model bears depends on the others: on its own, its forces would say nothing of it.
        own.countsLoads     = std::ranges::none_of(wholeAssemblies(), [id](const auto& whole) { return std::ranges::contains(whole.parts, id, &application::service::Assembly::Part::model); });
        const auto report   = std::make_shared<std::optional<application::tasks::SectionReport>>();
        const auto bears    = std::pair(own.loads.weight, own.core);
        const auto progress = std::make_shared<application::service::SplitProgress>();
        auto       task     = application::tasks::sectionTask(
            scene_, *viewer_, id, own, [report](const application::tasks::SectionReport& result) { *report = result; }, progress);
        task.prepare = [this, id, prepare = std::move(task.prepare)] {
            auto problem = prepare();
            if (!problem && isAnimated())
            {
                viewer_->beginSplit(id);
                startAnimating();
            }
            return problem;
        };
        // The step is the parts coming in, when they do. Assembled, they
        // are where the model was: the camera already sees them.
        const auto camera = options.layout == application::tasks::SectionLayout::Plates ? Viewer::Camera::Frame : Viewer::Camera::Keep;
        task.apply        = [this, id, done, report, camera, bears, apply = std::move(task.apply)] {
            recordEdit();
            endSplitting(id, true);
            viewer_->changeTogether(camera, [&] {
                const auto* model  = scene_.find(id);
                const auto  before = application::service::placementOf(model != nullptr ? model->transform : application::service::Transform{});
                apply();
                if (*report)
                {
                    onParts(**report, before, camera == Viewer::Camera::Frame);
                    rememberStrain(**report, bears.first, bears.second);
                }
            });
            if (done)
                done(*report); // once the lists know the parts
        };
        task.discard = [this, id, done, discard = std::move(task.discard)] {
            endSplitting(id, false);
            if (discard)
                discard();
            if (done)
                done(std::nullopt);
        };
        // Known before: its work can be over when this returns.
        splitting_.push_back({.model = id, .progress = progress});
        const auto submitted = tasks_.submit(std::move(task));
        for (auto& split : splitting_)
            if (split.model == id)
                split.task = submitted;
    }

    void ModelViewerPanel::onParts(const application::tasks::SectionReport& report, const application::service::Placement& before, bool isLaidOut)
    {
        if (isLaidOut)
            viewer_->placeBeside(report.all());
        if (isAnimated())
        {
            viewer_->glide(glidersOf(report, before, isLaidOut));
            startAnimating();
        }
        for (std::size_t i = 0; i < std::min(report.shades.size(), report.models.size()); ++i)
            strain_.ofParts[report.models[i]] = report.shades[i];
        if (!report.assembly)
            return;
        splits_.add(report);
        splits_.prune(GetKnownModelIds());

        // The forces go on with the parts: what was asked of the model is asked of them, once assembled.
        application::service::ModelLoads::Parts parts{.models = report.models, .places = {}, .forces = report.forcesOn, .holds = report.holdsOn};
        for (const auto& part : report.assembly->parts)
            parts.places.push_back(inverse(before).after(part.assembled));
        loads_.share(report.source, parts);
        for (const auto id : report.models)
        {
            viewer_->drawLoads(id);
            outdateStrain(id);
        }
    }

    void ModelViewerPanel::rememberStrain(const application::tasks::SectionReport& report, bool weight, const geometry::section::Core& core)
    {
        for (const auto& whole : wholeAssemblies())
            if (std::ranges::equal(whole.parts, report.models, {}, &application::service::Assembly::Part::model))
                if (auto strain = application::tasks::strainOfSplit(report, whole, core))
                    strain_.wholes[whole.parts.front().model] = {report.models, application::tasks::loadsOn(whole, loads_, weight), core, std::move(*strain)};
    }

    std::vector<application::service::Assembly> ModelViewerPanel::wholeAssemblies() const
    {
        auto all = splits_.assemblies(unscaledModels());
        std::erase_if(all, [](const auto& assembly) { return !assembly.isWhole || assembly.parts.size() < 2 || assembly.whole.isNull(); });
        return all;
    }

    std::vector<application::service::ModelId> ModelViewerPanel::unscaledModels() const
    {
        std::vector<application::service::ModelId> models;
        for (const auto& model : scene_.models())
            if (model.stretch == application::service::Linear{})
                models.push_back(model.id);
        return models;
    }

    std::vector<ModelViewerPanel::Glider> ModelViewerPanel::glidersOf(const application::tasks::SectionReport& report, const application::service::Placement& before, bool isLaidOut) const
    {
        constexpr double           kApart = 0.3; // how far parts that stay where they are move out, to how far they are from the middle
        std::vector<Glider>        gliders;
        application::service::Box3 places;
        const auto                 placeOf = [this](application::service::ModelId id) { return application::service::placementOf(scene_.find(id)->transform); };
        if (!report.assembly) // the model itself, which fits
        {
            if (report.models.size() == 1)
                gliders.push_back({report.models.front(), before, {}});
            return gliders;
        }
        const auto& parts = report.assembly->parts;
        for (const auto& part : parts)
            places.add(part.assembled.move);
        const auto middle = places.center();
        for (std::size_t i = 0; i < std::min(parts.size(), report.models.size()); ++i)
        {
            const auto& from = parts[i].assembled;
            const auto  way  = placeOf(report.models[i]).move - from.move;
            // Over the others, or apart and back.
            const auto detour = isLaidOut ? application::service::Vec3{0.0, 0.0, 0.25 * length(way)} : (from.move - middle) * kApart;
            gliders.push_back({report.models[i], from, detour});
        }
        for (const auto id : report.dowels)
            if (isLaidOut) // out of the model
            {
                auto from = placeOf(id);
                from.move = middle;
                gliders.push_back({id, from, {}});
            }
        return gliders;
    }

    void ModelViewerPanel::endSplitting(application::service::ModelId id, bool isDone)
    {
        const auto found = std::ranges::find(splitting_, id, &Splitting::model);
        if (found == splitting_.end())
            return;
        if (viewer_ != nullptr)
        {
            viewer_->addToSplit(id, found->progress->takeNews());
            viewer_->endSplit(id, isDone);
        }
        splitting_.erase(found);
    }

    std::optional<application::service::SplitStatus> ModelViewerPanel::GetSplitStatus() const
    {
        if (splitting_.empty())
            return std::nullopt;
        application::service::SplitStatus all{.stage = application::service::SplitStage::Finishing};
        for (const auto& split : splitting_)
        {
            const auto one  = split.progress->status();
            const auto task = tasks_.snapshot(split.task);
            all.stage       = std::min(all.stage, one.stage);
            all.cuts += one.cuts;
            all.joints += one.joints;
            all.done += (task ? task->progress.value_or(0.0) : 0.0) / static_cast<double>(splitting_.size());
        }
        return all;
    }

    bool ModelViewerPanel::isAnimated()
    {
        return platform::settings::SettingsRegistry::getInstance().isOn(kAnimationsSetting);
    }

    void ModelViewerPanel::startAnimating()
    {
        constexpr int kFrame = 15; // ms; only while a menu is open, say: otherwise, see onIdle()
        if (animation_timer_.IsRunning())
            return;
        animated_at_ = std::chrono::steady_clock::now();
        pace_        = {};
        animation_timer_.Start(kFrame);
    }

    void ModelViewerPanel::onIdle(wxIdleEvent& event)
    {
        event.Skip();
        if (!animation_timer_.IsRunning() || !isAnimated()) // with few animations, the timer is often enough
            return;
        // Drawing waits for the screen: one picture after the other, as soon as there is nothing else to do, is as many as it can show.
        animate();
        if (animation_timer_.IsRunning())
            event.RequestMore();
    }

    void ModelViewerPanel::animate()
    {
        constexpr double kLongest = 0.1; // seconds: after a pause, go on from where it was
        constexpr double kLeast   = 0.003;
        const auto       now      = std::chrono::steady_clock::now();
        const double     passed   = std::chrono::duration<double>(now - animated_at_).count();
        if (passed < kLeast) // nothing waited for the screen: it is hidden, or told not to
        {
            wxMilliSleep(1);
            return;
        }
        animated_at_ = now;
        if (!AdvanceAnimations(pace_.next(std::min(passed, kLongest))))
            animation_timer_.Stop();
    }

    bool ModelViewerPanel::AdvanceAnimations(double seconds)
    {
        if (!initialized_ || viewer_ == nullptr)
            return false;
        for (const auto& split : splitting_)
            viewer_->addToSplit(split.model, split.progress->takeNews());
        const bool isOnShow = viewer_->assemblyShow() != nullptr;
        const bool moves    = viewer_->advance(seconds);
        if (isOnShow && on_assembly_changed_)
            on_assembly_changed_();
        return moves;
    }

    std::optional<application::service::AssemblyShow> ModelViewerPanel::showOf(const application::tasks::SplitHistory& history) const
    {
        std::vector<application::service::AssemblyMotion> motions;
        for (auto& assembly : history.assemblies(unscaledModels())) // a part that was scaled no longer fits the others
        {
            if (assembly.steps.empty())
                continue;
            const auto                                   placeOf = [this](application::service::ModelId id) { return application::service::placementOf(scene_.find(id)->transform); };
            std::vector<application::service::Placement> from(assembly.parts.size());
            std::ranges::transform(assembly.parts, from.begin(), [&](const auto& part) { return placeOf(part.model); });
            std::vector<application::service::Placement> looseFrom(assembly.loose.size());
            std::ranges::transform(assembly.loose, looseFrom.begin(), [&](const auto& loose) { return loose.isMagnet ? application::service::Placement{} : placeOf(loose.model).after(loose.inModel); });
            motions.emplace_back(std::move(assembly), std::move(from), std::move(looseFrom));
        }
        return motions.empty() ? std::nullopt : std::optional<application::service::AssemblyShow>(std::in_place, std::move(motions));
    }

    bool ModelViewerPanel::PlayAssembly(const application::tasks::SplitHistory& history)
    {
        auto show = initialized_ && viewer_ != nullptr ? showOf(history) : std::nullopt;
        if (!show)
            return false;
        if (isAnimated())
            show->play();
        else
            show->setStepped(true); // it waits for the user to go from step to step
        viewer_->beginShow(std::move(*show), false);
        startAnimating();
        onShowChanged();
        return true;
    }

    bool ModelViewerPanel::ShowAssembled(const application::tasks::SplitHistory& history)
    {
        auto show = initialized_ && viewer_ != nullptr ? showOf(history) : std::nullopt;
        if (!show)
            return false;
        show->seek(show->duration());
        viewer_->beginShow(std::move(*show), true);
        onShowChanged();
        return true;
    }

    bool ModelViewerPanel::IsAssembledShown() const
    {
        return viewer_ != nullptr && viewer_->isWholeShown();
    }

    std::size_t ModelViewerPanel::ShownJoints() const
    {
        return viewer_ != nullptr ? viewer_->jointsShown() : 0;
    }

    void ModelViewerPanel::onShowChanged()
    {
        if (on_assembly_changed_)
            on_assembly_changed_();
        if (on_loads_changed_) // which way they go is told as they are drawn
            on_loads_changed_();
    }

    const application::service::AssemblyShow* ModelViewerPanel::GetAssembly() const
    {
        return viewer_ != nullptr ? viewer_->assemblyShow() : nullptr;
    }

    void ModelViewerPanel::ChangeAssembly(const std::function<void(application::service::AssemblyShow&)>& change)
    {
        if (GetAssembly() == nullptr)
            return;
        viewer_->changeShow(change);
        if (GetAssembly()->isPlaying())
            startAnimating();
        if (on_assembly_changed_)
            on_assembly_changed_();
    }

    void ModelViewerPanel::EndAssembly()
    {
        endAssembly(isAnimated());
        startAnimating();
    }

    void ModelViewerPanel::endAssembly(bool glides)
    {
        if (viewer_ == nullptr || !viewer_->isOnShow())
            return;
        viewer_->endShow(glides);
        onShowChanged();
    }

    void ModelViewerPanel::SetOnAssemblyChanged(std::function<void()> callback)
    {
        on_assembly_changed_ = std::move(callback);
    }

    void ModelViewerPanel::PreviewLayers(const std::vector<int>& modelIndices, const application::service::PrintSettings& settings, application::tasks::SliceCallback done)
    {
        EndLayers();
        const auto ids = idsOf(modelIndices);
        if (!initialized_ || viewer_ == nullptr || ids.empty())
        {
            done(nullptr, {});
            return;
        }
        const auto request = std::make_shared<Slicing>(Slicing{ids, 0});
        slicing_           = request;
        request->task      = tasks_.submit(application::tasks::sliceTask(scene_, ids, settings, [this, request, done = std::move(done)](const std::shared_ptr<const application::service::SlicedPrint>& print, const std::string& why) {
            if (slicing_ != request)
                return; // no longer wanted
            slicing_.reset();
            if (print)
            {
                endAssembly(false);
                viewer_->beginLayers(print);
                tellLayersChanged();
            }
            done(print, why);
        }));
    }

    std::optional<application::service::ShownLayer> ModelViewerPanel::GetLayers() const
    {
        return viewer_ != nullptr ? viewer_->layers() : std::nullopt;
    }

    void ModelViewerPanel::ShowLayer(std::size_t plate, std::size_t layer)
    {
        if (!GetLayers())
            return;
        viewer_->showLayer(plate, layer);
        tellLayersChanged();
    }

    void ModelViewerPanel::ShowLayersOf(application::service::ChosenModels models)
    {
        if (!GetLayers())
            return;
        viewer_->showLayersOf(std::move(models));
        tellLayersChanged();
    }

    void ModelViewerPanel::EndLayers()
    {
        if (const auto request = std::exchange(slicing_, nullptr))
        {
            tasks_.cancel(request->task);
            tellLayersChanged(); // there will be none
        }
        if (viewer_ != nullptr)
            viewer_->endLayers(); // which tells it
    }

    void ModelViewerPanel::KeepLayersOf(const std::vector<int>& modelIndices)
    {
        const auto ids = idsOf(modelIndices);
        if (const auto shown = GetLayers(); (shown && !shown->print->isOf(ids)) || (slicing_ && !std::ranges::is_permutation(slicing_->models, ids)))
            EndLayers();
    }

    void ModelViewerPanel::tellLayersChanged()
    {
        if (on_layers_changed_)
            on_layers_changed_();
    }

    void ModelViewerPanel::SetOnLayersChanged(std::function<void()> callback)
    {
        on_layers_changed_ = std::move(callback);
    }

    bool ModelViewerPanel::UniteModels(const std::vector<int>& modelIndices, const UnionCallback& done)
    {
        const auto ids = idsOf(modelIndices);
        if (!initialized_ || viewer_ == nullptr || ids.size() < 2 ||
            std::ranges::any_of(ids, [this](application::service::ModelId id) { return application::tasks::isBeingReplaced(tasks_, id); }))
            return false;
        const auto report = std::make_shared<std::optional<application::tasks::UnionReport>>();
        auto       task   = application::tasks::unionTask(scene_, *viewer_, ids, [report](const application::tasks::UnionReport& result) { *report = result; });
        task.apply        = [this, ids = ids, done = done, report, apply = std::move(task.apply)] {
            recordEdit();
            std::vector<application::service::SceneService::Model> replaced; // shapes are handles: cheap
            for (const auto id : ids)
                if (const auto* model = scene_.find(id))
                    replaced.push_back(*model);
            viewer_->changeTogether(Viewer::Camera::Keep, [&] {
                apply();
                if (!*report)
                    return;
                const auto id = (*report)->model;
                loads_.merge(replaced, id, scene_.find(id)->transform);
                viewer_->drawLoads(id);
            });
            if (on_loads_changed_)
                on_loads_changed_();
            if (done)
                done(*report); // once the lists know the model
        };
        task.discard = [done, discard = std::move(task.discard)] {
            if (discard)
                discard();
            if (done)
                done(std::nullopt);
        };
        tasks_.submit(std::move(task));
        return true;
    }

    std::optional<application::service::Box3> ModelViewerPanel::GetBounds(const std::vector<int>& modelIndices) const
    {
        return initialized_ && viewer_ != nullptr ? viewer_->boundsOf(modelIndices) : std::nullopt;
    }

    std::vector<int> ModelViewerPanel::ModelsAcross(const application::service::Plane& plane, std::vector<int> modelIndices) const
    {
        if (!initialized_ || viewer_ == nullptr)
            return {};
        std::erase_if(modelIndices, [&](int index) { return !viewer_->isAcross(plane, index); });
        return modelIndices;
    }

    void ModelViewerPanel::ShowCutPlane(const application::service::CutPlacement& placement, const application::service::Box3& box)
    {
        if (initialized_ && viewer_ != nullptr)
            viewer_->showCutPlane(placement, box);
    }

    void ModelViewerPanel::HideCutPlane()
    {
        cut_dragging_ = false;
        if (initialized_ && viewer_ != nullptr)
            viewer_->hideCutPlane();
        showCursor(false);
    }

    void ModelViewerPanel::SetOnCutPlaneDragged(std::function<void(const application::service::Vec3& through)> callback)
    {
        on_cut_plane_dragged_ = std::move(callback);
    }

    void ModelViewerPanel::dragCutPlane(const wxPoint& point)
    {
        if (const auto through = viewer_->dragCutArrow(point); through && on_cut_plane_dragged_)
            on_cut_plane_dragged_(*through);
    }

    void ModelViewerPanel::SetLoadTool(application::service::LoadTool tool, application::service::ForceDirection direction, double newtons)
    {
        load_tool_ = {tool, direction, newtons};
        showCursor(false);
    }

    void ModelViewerPanel::SetPaintTool(const std::optional<application::service::PaintTool>& tool)
    {
        painting_.tool = tool;
        if (!tool && initialized_ && viewer_ != nullptr)
            viewer_->showBrush(std::nullopt, 0.0);
    }

    const application::service::PaintTool* ModelViewerPanel::brush() const noexcept
    {
        return painting_.tool && painting_.tool->reach == application::service::PaintReach::Brush ? &*painting_.tool : nullptr;
    }

    void ModelViewerPanel::hoverBrush(const wxPoint& point)
    {
        if (const auto* tool = brush())
            viewer_->showBrush(viewer_->touch(point), tool->diameter / 2.0);
    }

    bool ModelViewerPanel::beginStroke(const wxPoint& point)
    {
        const auto* tool = brush();
        if (tool == nullptr)
            return false;
        const auto where = viewer_->touch(point);
        if (!where || tasks_.wouldWait(where->model)) // a stroke still being added to it changes its triangles
            return where.has_value();
        painting_.model  = where->model;
        painting_.stroke = std::make_shared<application::service::Stroke>(scene_.find(where->model)->shape, viewer_->clickIndex(where->model), tool->diameter / 2.0);
        painting_.at     = point;
        painting_.on     = where->at;
        continueStroke(point);
        return true;
    }

    void ModelViewerPanel::continueStroke(const wxPoint& point)
    {
        const auto* tool = brush();
        if (tool == nullptr)
            return;
        // The mouse may have gone far since: dabs in between, close enough to leave no gap.
        constexpr double                                   kMostDabs = 64.0;
        const wxPoint                                      from      = painting_.at;
        const auto                                         last      = viewer_->touch(point);
        const double                                       gone      = last && last->model == painting_.model ? length(last->at - painting_.on) : 0.0;
        const int                                          dabs      = static_cast<int>(std::clamp(std::ceil(gone / (tool->diameter / 4.0)), 1.0, kMostDabs));
        std::vector<application::service::Stroke::Corners> covered;
        for (int i = 1; i <= dabs; ++i)
        {
            const auto where = i == dabs ? last : viewer_->touch({from.x + (point.x - from.x) * i / dabs, from.y + (point.y - from.y) * i / dabs});
            if (!where || where->model != painting_.model)
                continue;
            painting_.on     = where->at;
            const auto added = painting_.stroke->dab(where->at, where->towardsEye);
            covered.insert(covered.end(), added.begin(), added.end());
        }
        viewer_->addPatch(painting_.model, covered, tool->colour);
        viewer_->showBrush(last, tool->diameter / 2.0);
        painting_.at = point;
    }

    void ModelViewerPanel::endStroke()
    {
        if (const auto stroke = std::exchange(painting_.stroke, nullptr); stroke && painting_.tool)
            submitPaint(painting_.model, application::tasks::strokeTask(scene_, *viewer_, painting_.model, stroke, painting_.tool->colour));
    }

    void ModelViewerPanel::fillAt(const wxPoint& point)
    {
        const auto& tool  = painting_.tool;
        const auto  where = viewer_->touch(point);
        if (!tool || !where || tasks_.wouldWait(where->model))
            return;
        const bool isWhole = tool->reach == application::service::PaintReach::Model;
        submitPaint(where->model, application::tasks::fillTask(scene_, *viewer_, where->model, isWhole ? std::nullopt : std::optional(where->triangle), tool->colour));
    }

    void ModelViewerPanel::ClearPaint(int targetIndex)
    {
        if (!initialized_ || viewer_ == nullptr)
            return;
        auto ids = targetIds(targetIndex);
        std::erase_if(ids, [this](application::service::ModelId id) { return scene_.find(id)->paint == nullptr; });
        if (ids.empty())
            return;
        recordEdit();
        for (const auto id : ids)
            tasks_.submit(application::tasks::fillTask(scene_, *viewer_, id, std::nullopt, std::nullopt));
    }

    void ModelViewerPanel::submitPaint(application::service::ModelId id, application::tasks::Task task)
    {
        task.apply = [this, id, before = scene_.find(id)->paint, apply = std::move(task.apply)] {
            if (scene_.find(id) == nullptr)
                return;
            const auto state = captureState();
            apply();
            if (scene_.find(id)->paint != before) // still there: it was only painted
                history_.record(state);
            viewer_->dropPatches(id); // those of a stroke that changed nothing
            outdateStrain(id);
        };
        task.discard = [this, id, discard = std::move(task.discard)] {
            if (discard)
                discard();
            viewer_->dropPatches(id);
        };
        tasks_.submit(std::move(task));
    }

    void ModelViewerPanel::showCursor(bool overCutArrow)
    {
        over_cut_arrow_ = overCutArrow;
        if (overCutArrow)
            canvas_->SetCursor(wxCursor(wxCURSOR_HAND));
        else
            canvas_->SetCursor(!picked_ && load_tool_.tool == application::service::LoadTool::None ? wxNullCursor : wxCursor(wxCURSOR_CROSS));
    }

    void ModelViewerPanel::placeLoad(const wxPoint& point)
    {
        const auto found = viewer_ != nullptr ? viewer_->surfaceAt(point) : std::nullopt;
        if (!found)
            return;
        const auto& [id, where] = *found;
        if (load_tool_.tool == application::service::LoadTool::Force)
            loads_.addForce(scene_, id, where, application::service::vectorOf(load_tool_.direction, where.normal) * load_tool_.newtons, load_tool_.direction);
        else
            loads_.addHold(scene_, id, where.at);
        onLoadsChanged(id);
    }

    std::vector<ModelViewerPanel::LoadRow> ModelViewerPanel::GetLoads() const
    {
        return loads_.rows(scene_, scene_.ids());
    }

    void ModelViewerPanel::SetLoadNewtons(const LoadRow& row, double newtons)
    {
        loads_.setNewtons(row, newtons);
        onLoadsChanged(row.model);
    }

    void ModelViewerPanel::RemoveLoad(const LoadRow& row)
    {
        loads_.remove(row);
        onLoadsChanged(row.model);
    }

    void ModelViewerPanel::EditLoad(const LoadRow& row, std::optional<application::service::ForceDirection> way, double newtons)
    {
        loads_.edit(scene_, row, way, newtons);
        onLoadsChanged(row.model);
    }

    void ModelViewerPanel::MoveLoad(const LoadRow& row)
    {
        SetPickTool([this, row = row](application::service::ModelId id, const application::service::SurfacePoint& where) {
            if (id != row.model)
                return; // it belongs to its own
            SetPickTool({});
            loads_.move(scene_, row, where);
            onLoadsChanged(id);
        });
    }

    void ModelViewerPanel::SetOnLoadsChanged(std::function<void()> callback)
    {
        on_loads_changed_ = std::move(callback);
    }

    std::vector<application::service::ModelId> ModelViewerPanel::targetIds(int targetIndex) const
    {
        if (targetIndex == application::service::SceneService::kAllModels)
            return scene_.ids();
        return idsOf(targetIndex == kSelectionTarget ? GetSelectedIndices() : std::vector<int>{targetIndex});
    }

    std::optional<ModelViewerPanel::SizeValues> ModelViewerPanel::GetSize(int targetIndex) const
    {
        const auto ids = targetIds(targetIndex);
        const auto box = application::tasks::boxAround(scene_, ids);
        if (!box)
            return std::nullopt;
        // A model twice as large and one half as large are, together, as they came.
        const double scales = std::accumulate(ids.begin(), ids.end(), 0.0, [this](double sum, application::service::ModelId id) { return sum + std::log(application::tasks::scaleOf(*scene_.find(id))); });
        const auto   size   = box->size();
        return SizeValues{{size.x, size.y, size.z}, 100.0 * std::exp(scales / static_cast<double>(ids.size()))};
    }

    void ModelViewerPanel::ScaleModels(int targetIndex, const std::array<double, 3>& factors)
    {
        const auto ids = targetIds(targetIndex);
        if (!initialized_ || viewer_ == nullptr || ids.empty())
            return;
        submitScaling(ids, application::tasks::scaleTask(scene_, *viewer_, ids, {factors[0], factors[1], factors[2]},
                                                         [this](application::service::ModelId id, const application::service::Linear& how) { onScaled(id, how); }));
    }

    void ModelViewerPanel::MirrorModels(int targetIndex, std::size_t axis)
    {
        const auto ids = targetIds(targetIndex);
        if (!initialized_ || viewer_ == nullptr || ids.empty())
            return;
        submitScaling(ids, application::tasks::mirrorTask(scene_, *viewer_, ids, axis,
                                                          [this](application::service::ModelId id, const application::service::Linear& how) { onScaled(id, how); }));
    }

    void ModelViewerPanel::submitScaling(const std::vector<application::service::ModelId>& ids, application::tasks::Task task)
    {
        task.apply = [this, ids = ids, apply = std::move(task.apply)] {
            recordEdit();
            viewer_->changeTogether(Viewer::Camera::Keep, apply);
            if (platform::settings::SettingsRegistry::getInstance().isOn(kComputeBRepSetting))
                for (const auto id : ids)
                    application::tasks::submitConversion(tasks_, scene_, *viewer_, id);
            resetGroup(); // where its models are now
            if (on_gizmo_changed_)
                on_gizmo_changed_();
        };
        tasks_.submit(std::move(task));
    }

    void ModelViewerPanel::Edit(const MakeTask& make)
    {
        if (!initialized_ || viewer_ == nullptr)
            return;
        auto task  = make(scene_, *viewer_);
        task.apply = [this, changed = task.writes, apply = std::move(task.apply)] {
            recordEdit();
            const auto before = scene_.ids();
            viewer_->changeTogether(changed.empty() ? Viewer::Camera::Frame : Viewer::Camera::Keep, apply);
            const bool converts = platform::settings::SettingsRegistry::getInstance().isOn(kComputeBRepSetting);
            for (const auto id : scene_.ids())
            {
                const bool isNew = std::ranges::find(before, id) == before.end();
                if (!isNew && std::ranges::find(changed, id) == changed.end())
                    continue;
                onLoadsChanged(id);
                if (converts)
                    application::tasks::submitConversion(tasks_, scene_, *viewer_, id);
            }
            resetGroup(); // where its models are now
            if (on_gizmo_changed_)
                on_gizmo_changed_();
        };
        tasks_.submit(std::move(task));
    }

    void ModelViewerPanel::SetPickTool(PickCallback picked)
    {
        picked_ = std::move(picked);
        showCursor(false);
    }

    void ModelViewerPanel::ShowPoints(const std::vector<application::service::Vec3>& points)
    {
        if (initialized_ && viewer_ != nullptr)
            viewer_->showPoints(points);
    }

    void ModelViewerPanel::SetAside(std::optional<application::service::ModelId> model)
    {
        if (initialized_ && viewer_ != nullptr)
            viewer_->setAside(model);
    }

    void ModelViewerPanel::onScaled(application::service::ModelId id, const application::service::Linear& how)
    {
        loads_.stretch(id, how);
        onLoadsChanged(id);
    }

    void ModelViewerPanel::onLoadsChanged(application::service::ModelId id)
    {
        if (viewer_ != nullptr)
            viewer_->drawLoads(id);
        outdateStrain(id);
        if (on_loads_changed_)
            on_loads_changed_();
    }

    void ModelViewerPanel::ShowStrain(bool weight, StrainCallback done)
    {
        strain_.isShown = true;
        strain_.weight  = weight;
        strain_.done    = std::move(done);
        const auto ids  = scene_.ids();
        strain_.outdated.insert(ids.begin(), ids.end());
        updateStrain();
    }

    void ModelViewerPanel::HideStrain()
    {
        strain_.isShown = false;
        strain_.done    = {};
        const auto ids  = scene_.ids();
        strain_.outdated.insert(ids.begin(), ids.end());
        updateStrain();
    }

    void ModelViewerPanel::RefreshStrain()
    {
        for (const auto id : scene_.ids())
            outdateStrain(id);
    }

    geometry::section::Core ModelViewerPanel::coreOf() const
    {
        return application::service::coreOf(print_settings_ ? print_settings_() : application::service::PrintSettings{});
    }

    void ModelViewerPanel::outdateStrain(application::service::ModelId id)
    {
        constexpr int kSoon = 300; // ms: a drag, or a number being typed, changes it many times a second
        if (!strain_.isShown)
            return;
        strain_.outdated.insert(id);
        strain_timer_.StartOnce(kSoon);
    }

    void ModelViewerPanel::updateStrain()
    {
        strain_timer_.Stop();
        auto outdated = std::exchange(strain_.outdated, {});
        if (viewer_ != nullptr && !outdated.empty())
            for (const auto& whole : wholeAssemblies()) // its parts bear together what each of them does
            {
                const bool isOutdated = std::ranges::any_of(whole.parts, [&](const auto& part) { return outdated.contains(part.model); });
                for (const auto& part : whole.parts)
                    outdated.erase(part.model);
                if (isOutdated)
                    updateStrainOf(whole);
            }
        for (const auto id : outdated)
            updateStrainOf(id);
        if (viewer_ != nullptr)
            viewer_->paint();
    }

    void ModelViewerPanel::cancelStrainOf(application::service::ModelId id)
    {
        if (const auto running = strain_.running.find(id); running != strain_.running.end())
        {
            tasks_.cancel(running->second);
            strain_.running.erase(running);
        }
    }

    void ModelViewerPanel::updateStrainOf(const application::service::Assembly& whole)
    {
        std::vector<application::service::ModelId> parts(whole.parts.size());
        std::ranges::transform(whole.parts, parts.begin(), &application::service::Assembly::Part::model);
        std::ranges::for_each(parts, [this](application::service::ModelId id) { cancelStrainOf(id); });
        const auto loads = application::tasks::loadsOn(whole, loads_, strain_.weight);
        if (!strain_.isShown || loads.empty())
        {
            for (const auto id : parts)
                viewer_->setShades(id, nullptr);
            viewer_->setJoints(whole, nullptr);
            return;
        }
        const auto show = [this, whole = whole, parts = parts](const application::tasks::StrainReport& report) {
            for (std::size_t i = 0; i < parts.size(); ++i)
                viewer_->setShades(parts[i], report.parts.at(i));
            viewer_->setJoints(whole, report.balls);
            viewer_->paint();
            if (strain_.done)
                strain_.done(report);
        };
        const auto core = coreOf();
        if (const auto known = strain_.wholes.find(parts.front()); known != strain_.wholes.end() && known->second.parts == parts && known->second.loads == loads && known->second.core == core)
        {
            show(known->second.report);
            return;
        }
        strain_.running[parts.front()] = tasks_.submit(application::tasks::assemblyStrainTask(scene_, whole, loads, core, [this, parts = parts, loads = loads, core = core, show = show](const application::tasks::StrainReport& report) {
            strain_.running.erase(parts.front());
            strain_.wholes[parts.front()] = {parts, loads, core, report};
            show(report);
        }));
    }

    void ModelViewerPanel::updateStrainOf(application::service::ModelId id)
    {
        cancelStrainOf(id);
        if (viewer_ == nullptr || scene_.find(id) == nullptr)
            return;
        auto loads   = loads_.of(id);
        loads.weight = strain_.weight;
        // What a part bears once assembled is known as it was cut: not at another size.
        const auto ofPart  = strain_.ofParts.find(id);
        const bool isAsCut = ofPart != strain_.ofParts.end() && scene_.find(id)->stretch == application::service::Linear{};
        if (!strain_.isShown || (loads.forces.empty() && (isAsCut || !loads.weight)))
        {
            viewer_->setShades(id, strain_.isShown && isAsCut ? ofPart->second : nullptr);
            return;
        }
        strain_.running[id] = tasks_.submit(application::tasks::strainTask(scene_, id, loads, coreOf(), [this](const application::tasks::StrainReport& report) {
            strain_.running.erase(report.model);
            viewer_->setShades(report.model, report.shades);
            viewer_->paint();
            if (strain_.done)
                strain_.done(report);
        }));
    }

    void ModelViewerPanel::saveParts(const std::vector<int>& modelIndices)
    {
        wxDirDialog dialog(this, tr("section.choose_folder"));
        if (dialog.ShowModal() == wxID_OK)
            exportParts(modelIndices, toPath(dialog.GetPath()));
    }

    bool ModelViewerPanel::mayReplace(const std::vector<std::filesystem::path>& files)
    {
        const auto existing = static_cast<std::size_t>(std::ranges::count_if(files, [](const std::filesystem::path& file) {
            std::error_code ec;
            return std::filesystem::exists(file, ec);
        }));
        if (existing == 0)
            return true;
        if (confirm_overwrite_)
            return confirm_overwrite_(existing);
        wxMessageDialog dialog(this, tr("dialogs.overwrite_parts.message", {{"count", wxString::Format("%zu", existing)}}),
                               tr("dialogs.overwrite_parts.title"), wxYES_NO | wxNO_DEFAULT | wxICON_WARNING);
        dialog.SetYesNoLabels(tr("dialogs.overwrite_parts.confirm"), tr("dialogs.overwrite_parts.cancel"));
        return dialog.ShowModal() == wxID_YES;
    }

    void ModelViewerPanel::SetPrintSettings(std::function<application::service::PrintSettings()> settings)
    {
        print_settings_ = std::move(settings);
    }

    void ModelViewerPanel::savePrint(const std::vector<int>& modelIndices, const application::service::PrintSettings& settings, std::function<void(const application::tasks::PrintReport&)> done)
    {
        const auto     ids      = idsOf(modelIndices);
        const wxString name     = ids.empty() ? wxString("model") : wxFileName(wxString::FromUTF8(scene_.find(ids.front())->name)).GetName();
        const bool     isSliced = settings.slicer == application::service::Slicer::Splinter3D;
        wxFileDialog   dialog(this, tr("print.dialog"), "", name + (isSliced ? ".gcode" : ".3mf"), tr(isSliced ? "print.filter_gcode" : "print.filter"), wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
        if (dialog.ShowModal() == wxID_OK)
            exportPrint(modelIndices, settings, toPath(dialog.GetPath()), std::move(done));
    }

    void ModelViewerPanel::saveLayers(std::function<void(const application::tasks::PrintReport&)> done)
    {
        const auto shown = GetLayers();
        if (!shown)
            return;
        const auto     print = shown->print; // it may be gone once the dialog is
        const wxString name  = wxFileName(wxString::FromUTF8(print->models.front().name)).GetName();
        wxFileDialog   dialog(this, tr("print.dialog"), "", name + ".gcode", tr("print.filter_gcode"), wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
        if (dialog.ShowModal() == wxID_OK)
            writeLayers(print, toPath(dialog.GetPath()), std::move(done));
    }

    bool ModelViewerPanel::writeLayers(const std::shared_ptr<const application::service::SlicedPrint>& print, const std::filesystem::path& file,
                                       std::function<void(const application::tasks::PrintReport&)> done)
    {
        auto files = application::tasks::plateFiles(file, print->plates.size());
        std::erase(files, file); // the user said so
        if (!mayReplace(files))
            return false;
        tasks_.submit(application::tasks::gcodeTask(print, file, std::move(done)));
        return true;
    }

    bool ModelViewerPanel::exportPrint(const std::vector<int>& modelIndices, const application::service::PrintSettings& settings, const std::filesystem::path& file,
                                       std::function<void(const application::tasks::PrintReport&)> done)
    {
        const auto ids = idsOf(modelIndices);
        if (ids.empty())
        {
            wxLogError("%s", tr("viewer.error.export_empty"));
            return false;
        }
        auto files = application::tasks::plateFiles(file, application::tasks::printPlates(scene_, ids, settings).size());
        std::erase(files, file); // the user said so
        if (!mayReplace(files))
            return false;
        tasks_.submit(application::tasks::printTask(scene_, ids, settings, file, std::move(done)));
        return true;
    }

    bool ModelViewerPanel::exportParts(const std::vector<int>& modelIndices, const std::filesystem::path& folder)
    {
        const auto ids = idsOf(modelIndices);
        if (ids.empty())
        {
            wxLogError("%s", tr("viewer.error.export_empty"));
            return false;
        }
        const auto files = application::tasks::partFiles(scene_, ids, folder);
        if (!mayReplace(files))
            return false;
        tasks_.submit(application::tasks::exportPartsTask(scene_, ids, folder));
        return true;
    }

    void ModelViewerPanel::saveGuide(const std::vector<std::shared_ptr<const application::service::AssemblyPlan>>& plans)
    {
        if (plans.empty())
            return;
        wxString name = tr("section.guide_file", {{"name", wxString::FromUTF8(plans.back()->name)}});
        for (const wxUniChar forbidden : wxFileName::GetForbiddenChars())
            name.Replace(wxString(forbidden), "_");
        wxFileDialog dialog(this, tr("section.guide_dialog"), "", name, tr("section.guide_filter"), wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
        if (dialog.ShowModal() == wxID_OK)
            tasks_.submit(application::tasks::assemblyGuideTask(plans, toPath(dialog.GetPath())));
    }

    bool ModelViewerPanel::CanUndo() const
    {
        return canUseHistory() && history_.canUndo();
    }

    bool ModelViewerPanel::CanRedo() const
    {
        return canUseHistory() && history_.canRedo();
    }

    bool ModelViewerPanel::Undo()
    {
        if (!canUseHistory())
            return false;
        const auto state = history_.undo(captureState());
        if (!state)
            return false;
        restoreState(*state);
        return true;
    }

    bool ModelViewerPanel::Redo()
    {
        if (!canUseHistory())
            return false;
        const auto state = history_.redo(captureState());
        if (!state)
            return false;
        restoreState(*state);
        return true;
    }

    bool ModelViewerPanel::canUseHistory() const
    {
        if (!initialized_ || viewer_ == nullptr || gizmo_dragging_)
            return false;
        // A move still queued would land after the restore, and undo it.
        const auto ids = scene_.ids();
        return std::ranges::none_of(ids, [this](application::service::ModelId id) { return tasks_.wouldWait(id); });
    }

    application::commands::History::State ModelViewerPanel::captureState() const
    {
        application::commands::History::State state{scene_.models(), GetModelVisibility()};
        for (auto& model : state.models)
        {
            model.transform = latestTransform(model.id);
            model.brep.reset(); // not kept: no need to copy it
        }
        return state;
    }

    void ModelViewerPanel::recordEdit(std::string mergeKey)
    {
        if (viewer_ != nullptr)
        {
            viewer_->finishGlide(); // what is edited is where it is said to be
            endAssembly(false);
            EndLayers();
        }
        history_.record(captureState(), std::move(mergeKey));
    }

    void ModelViewerPanel::restoreState(const application::commands::History::State& state)
    {
        viewer_->finishGlide();
        endAssembly(false);
        viewer_->changeTogether(Viewer::Camera::Keep, [&] {
            for (const auto id : scene_.ids())
                if (std::ranges::none_of(state.models,
                                         [id](const application::service::SceneService::Model& model) { return model.id == id; }))
                    viewer_->removeModel(id);

            // The models both have are in the same order: putting the others
            // back at their index in turn restores the order.
            for (std::size_t i = 0; i < state.models.size(); ++i)
                restoreModel(state, i);
        });
        pending_drags_.clear();
        queued_moves_.clear();

        resetGroup(); // the selected models moved
        if (on_gizmo_changed_)
            on_gizmo_changed_();
        viewer_->paint();
    }

    void ModelViewerPanel::restoreModel(const application::commands::History::State& state, std::size_t index)
    {
        const auto& model   = state.models[index];
        const auto* current = scene_.find(model.id);
        if (current != nullptr && current->shape.value().IsSame(model.shape.value()) && current->paint == model.paint)
        {
            if (current->transform != model.transform)
                viewer_->setTransform(model.id, model.transform);
            return;
        }
        if (current == nullptr)
            viewer_->insertModel(model, index, index >= state.visibility.size() || state.visibility[index]);
        else
        {
            const auto back = model.stretch.after(current->stretch.inverse());
            viewer_->setForm(model.id, {model.shape, model.transform, model.stretch, model.paint});
            if (back != application::service::Linear{})
                onScaled(model.id, back);
        }
        if (platform::settings::SettingsRegistry::getInstance().isOn(kComputeBRepSetting))
            application::tasks::submitConversion(tasks_, scene_, *viewer_, model.id);
    }

    void ModelViewerPanel::FocusModel(int modelIndex)
    {
        if (!initialized_ || viewer_ == nullptr)
            return;
        endAssembly(false);
        viewer_->focusModel(modelIndex);
    }

    void ModelViewerPanel::setTransform(int targetIndex, const TransformValues& transform)
    {
        if (!initialized_ || viewer_ == nullptr)
            return;

        if (targetIndex == kSelectionTarget)
        {
            if (!isGroup() || group_.offset == transform)
                return;
            std::string key = "move:selection";
            for (const auto& [id, start] : group_.start)
                key += ":" + std::to_string(id);
            recordEdit(std::move(key));
            group_.offset = transform;
            const gp_Pnt pivot(group_.pivot[0], group_.pivot[1], group_.pivot[2]);
            viewer_->setGroupGizmo(pivot, transform);
            // Always from where the models were when the selection changed, so
            // edits never pile up rounding errors.
            for (const auto& [id, start] : group_.start)
                submitMove(id, application::service::placeInGroup(start, pivot, transform));
            return;
        }

        std::vector<application::service::ModelId> targets;
        if (targetIndex == application::service::SceneService::kAllModels)
            targets = scene_.ids();
        else if (targetIndex >= 0 && static_cast<std::size_t>(targetIndex) < scene_.size())
            targets.push_back(scene_.models()[static_cast<std::size_t>(targetIndex)].id);

        if (std::ranges::all_of(targets,
                                [&](application::service::ModelId id) { return latestTransform(id) == transform; }))
            return; // e.g. the fields showing what was just undone
        std::string key = "move";
        for (const auto id : targets)
            key += ":" + std::to_string(id);
        recordEdit(std::move(key));

        // Each applies at once, or queues behind a task still changing that model.
        for (const auto id : targets)
            submitMove(id, transform);
    }

    ModelViewerPanel::TransformValues ModelViewerPanel::GetTransform(int targetIndex) const
    {
        if (targetIndex == kSelectionTarget)
            return isGroup() ? group_.offset : TransformValues{};
        // While a drag on a busy model is previewed, show what is previewed.
        if (targetIndex >= 0 && static_cast<std::size_t>(targetIndex) < scene_.size())
            if (const auto pending = pending_drags_.find(scene_.models()[static_cast<std::size_t>(targetIndex)].id);
                pending != pending_drags_.end())
                return pending->second;
        return scene_.transform(targetIndex);
    }

    void ModelViewerPanel::SetGizmoState(int targetIndex, GizmoTool tool)
    {
        if (!initialized_ || viewer_ == nullptr)
            return;

        if (targetIndex == kSelectionTarget && !isGroup())
            targetIndex = application::service::SceneService::kAllModels; // nothing to show
        viewer_->setGizmoTarget(targetIndex, tool);
    }

    void ModelViewerPanel::SetOnGizmoChanged(std::function<void()> callback)
    {
        on_gizmo_changed_ = std::move(callback);
    }

    void ModelViewerPanel::SetOnModelStateChanged(std::function<void(bool)> callback)
    {
        on_model_state_changed_ = std::move(callback);
    }

    void ModelViewerPanel::notifyModelStateChanged()
    {
        const auto                              ids = scene_.ids();
        std::set<application::service::ModelId> present(ids.begin(), ids.end());
        for (const auto id : ids)
            if (!strain_.known.contains(id))
                outdateStrain(id);
        strain_.known = std::move(present);
        // Models first: selection listeners then see the current list.
        if (on_model_state_changed_)
            on_model_state_changed_(hasModel());
        selection_.retainOnly(scene_.ids());
    }

    void ModelViewerPanel::onPaint()
    {
        const wxPaintDC paintDc(canvas_);

        try
        {
            initializeViewer();
            viewer_->paint();
        }
        catch (const std::exception& error)
        {
            wxLogError("%s", tr("viewer.error.init", {{"error", wxString::FromUTF8(error.what())}}));
        }
    }

    void ModelViewerPanel::onSize(wxSizeEvent& event)
    {
        if (initialized_)
        {
            viewer_->resize();
            CallAfter([this] { viewer_->catchUp(); }); // the window may only get that size now
        }
        event.Skip();
    }

    void ModelViewerPanel::onMouseDown(wxMouseEvent& event)
    {
        last_mouse_position_ = event.GetPosition();
        // Keys go to the viewport now (e.g. Delete), not a field typed in before.
        canvas_->SetFocus();
        if (event.LeftDown() && initialized_)
        {
            if (viewer_->grabCutArrow(last_mouse_position_)) // drawn over everything else
            {
                cut_dragging_ = true;
                canvas_->CaptureMouse();
                return;
            }
            if (viewer_->startGizmoDragIfHit(last_mouse_position_))
            {
                gizmo_dragging_ = true;
                canvas_->CaptureMouse();
                return;
            }
            if (beginStroke(last_mouse_position_))
            {
                canvas_->CaptureMouse();
                return;
            }

            press_position_ = last_mouse_position_;
            click_pending_  = true;
            rotating_       = true;
            viewer_->startRotation(last_mouse_position_);
        }
        if (event.MiddleDown())
            panning_ = true;
        canvas_->CaptureMouse();
    }

    void ModelViewerPanel::dragGizmoTo(int modelIndex, const application::service::Transform& transform)
    {
        // The whole drag is one step, from where the models were before it.
        if (!std::exchange(gizmo_recorded_, true))
            recordEdit();
        if (modelIndex == kSelectionTarget)
        {
            if (!isGroup())
                return;
            group_.offset = transform;
            const gp_Pnt pivot(group_.pivot[0], group_.pivot[1], group_.pivot[2]);
            viewer_->setGroupGizmo(pivot, transform);
            for (const auto& [id, start] : group_.start)
                dragModelTo(id, application::service::placeInGroup(start, pivot, transform));
            return;
        }
        if (modelIndex < 0 || static_cast<std::size_t>(modelIndex) >= scene_.size())
            return;
        dragModelTo(scene_.models()[static_cast<std::size_t>(modelIndex)].id, transform);
    }

    void ModelViewerPanel::dragModelTo(application::service::ModelId id, const application::service::Transform& transform)
    {
        if (tasks_.wouldWait(id))
        {
            if (const auto index = scene_.indexOf(id))
                viewer_->previewTransform(static_cast<int>(*index), transform);
            pending_drags_[id] = transform;
        }
        else
        {
            pending_drags_.erase(id);
            submitMove(id, transform);
        }
    }

    void ModelViewerPanel::submitMove(application::service::ModelId id, const application::service::Transform& transform)
    {
        queued_moves_[id] = transform;
        tasks_.submit(application::tasks::moveTask(scene_, *viewer_, id, transform));
    }

    application::service::Transform ModelViewerPanel::latestTransform(application::service::ModelId id) const
    {
        if (const auto pending = pending_drags_.find(id); pending != pending_drags_.end())
            return pending->second;
        if (const auto queued = queued_moves_.find(id); queued != queued_moves_.end() && tasks_.wouldWait(id))
            return queued->second;
        const auto* model = scene_.find(id);
        return model != nullptr ? model->transform : application::service::Transform{};
    }

    void ModelViewerPanel::resetGroup()
    {
        group_ = {};
        if (!initialized_ || viewer_ == nullptr || selection_.size() < 2)
        {
            if (initialized_ && viewer_ != nullptr && viewer_->gizmoTargetIndex() == kSelectionTarget)
                viewer_->setGizmoTarget(application::service::SceneService::kAllModels, GizmoTool::None);
            return;
        }
        // From where the models are headed, so a move still queued isn't undone.
        std::vector<std::pair<int, application::service::Transform>> placements;
        for (const int index : GetSelectedIndices())
        {
            const auto id        = scene_.models()[static_cast<std::size_t>(index)].id;
            const auto transform = latestTransform(id);
            group_.start.emplace_back(id, transform);
            placements.emplace_back(index, transform);
        }
        const gp_Pnt pivot = viewer_->boundsCentre(placements);
        group_.pivot       = {pivot.X(), pivot.Y(), pivot.Z()};
        viewer_->setGroupGizmo(pivot, group_.offset);
    }

    bool ModelViewerPanel::isGroup() const noexcept
    {
        return selection_.size() >= 2 && !group_.start.empty();
    }

    void ModelViewerPanel::releaseGizmo()
    {
        if (gizmo_dragging_ && initialized_)
        {
            viewer_->stopGizmoDrag();
            // A model was busy: what was previewed becomes a queued move.
            const auto pending = std::move(pending_drags_);
            pending_drags_.clear();
            for (const auto& [id, transform] : pending)
            {
                if (const auto index = scene_.indexOf(id))
                    viewer_->restoreLocation(static_cast<int>(*index));
                submitMove(id, transform);
            }
        }
        gizmo_dragging_ = false;
        gizmo_recorded_ = false;
    }

    void ModelViewerPanel::UsePrinter(const application::service::BuildVolume& printer)
    {
        if (printer == printer_)
            return;
        printer_ = printer;
        if (initialized_)
            viewer_->setSurroundings(printer_, wx::theme::ThemeManager::get().isDark());
    }

#if defined(SPLINTER3D_TESTING)
    bool ModelViewerPanel::SimulateStroke(const std::vector<wxPoint>& points)
    {
        if (!initialized_ || points.empty())
            return false;
        hoverBrush(points.front());
        if (!beginStroke(points.front()))
            return false;
        for (const auto& point : points)
            continueStroke(point);
        endStroke();
        return true;
    }

    void ModelViewerPanel::SimulateGizmoDrag(int modelIndex, const TransformValues& transform)
    {
        if (!initialized_)
            return;
        gizmo_dragging_ = true;
        dragGizmoTo(modelIndex, transform);
        if (on_gizmo_changed_)
            on_gizmo_changed_();
    }

    void ModelViewerPanel::SimulateGizmoRelease()
    {
        releaseGizmo();
    }

    std::array<double, 3> ModelViewerPanel::CameraEye() const
    {
        return initialized_ ? viewer_->cameraEye() : std::array<double, 3>{};
    }

    wxPoint ModelViewerPanel::ProjectToCanvas(const gp_Pnt& point) const
    {
        return initialized_ ? viewer_->project(point) : wxPoint();
    }

    std::optional<application::service::Box3> ModelViewerPanel::GetShownBounds(int modelIndex) const
    {
        return viewer_ != nullptr ? viewer_->drawnBox(modelIndex) : std::nullopt;
    }

    const WorkshopScene* ModelViewerPanel::GetWorkshop() const
    {
        return viewer_ != nullptr ? &viewer_->workshop() : nullptr;
    }

    void ModelViewerPanel::FitAll()
    {
        if (initialized_)
            viewer_->fitAll();
    }

    wxImage ModelViewerPanel::Capture(const wxSize& size)
    {
        wxImage image(size);
        if (!initialized_ || !viewer_->capture(image))
            return {};
        return image;
    }

    void ModelViewerPanel::SimulateClick(const wxPoint& point, bool toggle)
    {
        if (!initialized_)
            return;
        // As onMouseDown()/onMouseUp(): a press on the gizmo is a drag.
        if (viewer_->startGizmoDragIfHit(point))
        {
            gizmo_dragging_ = true;
            releaseGizmo();
            return;
        }
        handleClick(point, toggle);
    }

    bool ModelViewerPanel::IsCutPlaneShown() const
    {
        return initialized_ && viewer_->isCutPlaneShown();
    }

    bool ModelViewerPanel::SimulateCutDrag(const wxPoint& from, const wxPoint& to)
    {
        if (!initialized_ || !viewer_->grabCutArrow(from))
            return false;
        dragCutPlane(to);
        return true;
    }

    bool ModelViewerPanel::IsHighlighted(int modelIndex) const
    {
        return initialized_ && viewer_->isHighlighted(modelIndex);
    }

    bool ModelViewerPanel::PickDataReady() const
    {
        return initialized_ && viewer_->pickIndicesReady();
    }

    bool ModelViewerPanel::DisplayReady() const
    {
        return initialized_ && viewer_->displaysReady();
    }

    bool ModelViewerPanel::IsStrainDrawn(int modelIndex) const
    {
        return initialized_ && viewer_->isShaded(modelIndex);
    }

    bool ModelViewerPanel::HasHoverHighlight() const
    {
        return initialized_ && viewer_->hasDetected();
    }

    bool ModelViewerPanel::IsSmoothShadingEnabled() const
    {
        return initialized_ && viewer_->isSmoothShadingEnabled();
    }

    void ModelViewerPanel::SetConfirmConvertLoaded(
        std::function<bool(LoadedModelsQuestion question, std::size_t models)> confirm)
    {
        confirm_convert_loaded_ = std::move(confirm);
    }

    void ModelViewerPanel::SetConfirmOverwrite(std::function<bool(std::size_t files)> confirm)
    {
        confirm_overwrite_ = std::move(confirm);
    }

    const application::service::SceneService& ModelViewerPanel::Scene() const noexcept
    {
        return scene_;
    }
#endif

    void ModelViewerPanel::onMouseUp(wxMouseEvent& event)
    {
        if (event.LeftUp())
        {
            releaseGizmo();
            endStroke();
            cut_dragging_ = false;
            rotating_     = false;
            // Motion events may not come in between (a fast flick): check the release too.
            const wxPoint release = event.GetPosition();
            if (click_pending_ && std::abs(release.x - press_position_.x) <= kClickSlop &&
                std::abs(release.y - press_position_.y) <= kClickSlop)
                handleClick(release, event.ControlDown()); // Cmd on macOS
            click_pending_ = false;
        }
        if (event.MiddleUp())
            panning_ = false;
        if (!rotating_ && !panning_ && canvas_->HasCapture())
            canvas_->ReleaseMouse();
    }

    void ModelViewerPanel::onMouseMove(wxMouseEvent& event)
    {
        if (!initialized_)
            return;

        const wxPoint position = event.GetPosition();

        // Note: this deliberately does no gizmo hit-testing while just
        // hovering (no button down). Continuously calling into OCCT's
        // AIS_InteractiveContext::MoveTo() on every pixel of mouse motion
        // appeared to trigger an internal redraw of its own. Detection is
        // instead redone fresh at the moment of each click (see
        // startGizmoDragIfHit()), which is all that is needed for dragging
        // to work; the only thing lost is highlighting a handle before it
        // is clicked.
        if (cut_dragging_)
        {
            dragCutPlane(position);
            last_mouse_position_ = position;
            return;
        }
        if (gizmo_dragging_)
        {
            // Both paths redraw; no need to redraw again here.
            if (const auto transform = viewer_->gizmoDragTransform(position))
                dragGizmoTo(viewer_->gizmoTargetIndex(), *transform);
            last_mouse_position_ = position;
            if (on_gizmo_changed_)
                on_gizmo_changed_();
            return;
        }

        if (painting_.stroke)
        {
            continueStroke(position);
            last_mouse_position_ = position;
            return;
        }

        if (!rotating_ && !panning_)
        {
            hoverBrush(position);
            if (const bool over = viewer_->isOnCutArrow(position); over != over_cut_arrow_)
                showCursor(over);
            return;
        }

        // Until the pointer leaves the click zone, this may still be a click:
        // don't nudge the camera.
        if (click_pending_)
        {
            if (std::abs(position.x - press_position_.x) <= kClickSlop &&
                std::abs(position.y - press_position_.y) <= kClickSlop)
                return;
            click_pending_ = false;
        }

        const int dx = position.x - last_mouse_position_.x;
        const int dy = position.y - last_mouse_position_.y;

        if (rotating_)
            viewer_->rotate(position);
        else if (panning_)
            viewer_->pan(dx, dy);

        viewer_->paint();
        last_mouse_position_ = position;
    }

    void ModelViewerPanel::onMouseWheel(wxMouseEvent& event)
    {
        if (!initialized_ || event.GetWheelAxis() != wxMOUSE_WHEEL_VERTICAL || event.GetWheelRotation() == 0)
            return;
        const int delta = event.GetWheelDelta() > 0 ? event.GetWheelDelta() : 120;
        viewer_->zoom(static_cast<double>(event.GetWheelRotation()) / delta);
        viewer_->paint();
    }
} // namespace ui::framework::occt
