#include "workshop_scene.hpp"

#include "platform/threading/dispatcher.hpp"
#include "workshop_shader.hpp"

#include <Graphic3d_AspectFillArea3d.hxx>
#include <Graphic3d_Buffer.hxx>
#include <Graphic3d_Camera.hxx>
#include <Graphic3d_Group.hxx>
#include <Graphic3d_IndexBuffer.hxx>
#include <Graphic3d_ZLayerSettings.hxx>
#include <Prs3d_Presentation.hxx>
#include <PrsMgr_PresentationManager.hxx>
#include <SelectMgr_Selection.hxx>
#include <V3d_Viewer.hxx>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <gp_Trsf.hxx>
#include <type_traits>
#include <utility>

namespace ui::framework::occt
{
    using application::service::Box3;
    using application::service::Vec3;
    using application::service::Workshop;
    using application::service::WorkshopPiece;
    using application::service::WorkshopVertex;

    namespace
    {
        constexpr int kNoSelection = -1;

        // A piece of the workshop: its corners as the shader takes them.
        class PieceObject final : public AIS_InteractiveObject
        {
            DEFINE_STANDARD_RTTI_INLINE(PieceObject, AIS_InteractiveObject)

          public:
            // `piece` is only read while it is first displayed.
            PieceObject(const WorkshopPiece& piece, const occ::handle<Graphic3d_ShaderProgram>& program)
                : aspect_(new Graphic3d_AspectFillArea3d())
                , corners_(new Graphic3d_Buffer(Graphic3d_Buffer::DefaultAllocator()))
                , triangles_(new Graphic3d_IndexBuffer(Graphic3d_Buffer::DefaultAllocator()))
                , box_(piece.box)
            {
                const std::array<Graphic3d_Attribute, 4> attributes{{{Graphic3d_TOA_POS, Graphic3d_TOD_VEC3}, {Graphic3d_TOA_NORM, Graphic3d_TOD_VEC3}, {Graphic3d_TOA_UV, Graphic3d_TOD_VEC4}, {Graphic3d_TOA_COLOR, Graphic3d_TOD_VEC4UB}}};
                static_assert(std::is_standard_layout_v<WorkshopVertex> && sizeof(WorkshopVertex) == 12 + 12 + 16 + 4); // one right after the other
                if (corners_->Init(static_cast<int>(piece.vertices.size()), attributes.data(), static_cast<int>(attributes.size())))
                    std::memcpy(corners_->ChangeData(), piece.vertices.data(), piece.vertices.size() * sizeof(WorkshopVertex));
                if (triangles_->Init<unsigned int>(static_cast<int>(piece.triangles.size())))
                    std::memcpy(triangles_->ChangeData(), piece.triangles.data(), piece.triangles.size() * sizeof(std::uint32_t));
                aspect_->SetShaderProgram(program);
                aspect_->SetFaceCulling(Graphic3d_TypeOfBackfacingModel_BackCulled);
                aspect_->SetInteriorStyle(Aspect_IS_SOLID);
                myDrawer->SetDisplayMode(0); // the only one: what Presentation() looks for
                aspect_->SetEdgeOff();
            }

            [[nodiscard]] bool AcceptDisplayMode(const int mode) const override
            {
                return mode == 0;
            }

          private:
            void Compute(const occ::handle<PrsMgr_PresentationManager>& /*manager*/, const occ::handle<Prs3d_Presentation>& presentation, const int /*mode*/) override
            {
                const auto group = presentation->NewGroup();
                group->SetGroupPrimitivesAspect(aspect_);
                group->AddPrimitiveArray(Graphic3d_TOPA_TRIANGLES, triangles_, corners_, nullptr, false);
                group->SetMinMaxValues(box_.min.x, box_.min.y, box_.min.z, box_.max.x, box_.max.y, box_.max.z);
            }

            void ComputeSelection(const occ::handle<SelectMgr_Selection>& /*selection*/, const int /*mode*/) override
            { }

            occ::handle<Graphic3d_AspectFillArea3d> aspect_;
            occ::handle<Graphic3d_Buffer>           corners_;
            occ::handle<Graphic3d_IndexBuffer>      triangles_;
            Box3                                    box_;
        };

        // The shadow under the models: a grid just over what they stand on.
        class ShadowObject final : public AIS_InteractiveObject
        {
            DEFINE_STANDARD_RTTI_INLINE(ShadowObject, AIS_InteractiveObject)

          public:
            explicit ShadowObject(const application::service::ContactShadow& shadow)
                : aspect_(new Graphic3d_AspectFillArea3d())
                , corners_(new Graphic3d_Buffer(Graphic3d_Buffer::DefaultAllocator()))
                , triangles_(new Graphic3d_IndexBuffer(Graphic3d_Buffer::DefaultAllocator()))
                , area_(shadow.area)
            {
                struct Corner
                {
                    std::array<float, 3>        position{};
                    std::array<std::uint8_t, 4> colour{};
                };

                const std::array<Graphic3d_Attribute, 2> attributes{{{Graphic3d_TOA_POS, Graphic3d_TOD_VEC3}, {Graphic3d_TOA_COLOR, Graphic3d_TOD_VEC4UB}}};
                const Vec3                               size = area_.size();
                std::vector<Corner>                      corners;
                std::vector<std::uint32_t>               triangles;
                corners.reserve(shadow.density.size());
                for (std::size_t row = 0; row < shadow.rows; ++row)
                    for (std::size_t column = 0; column < shadow.columns; ++column)
                    {
                        const auto at = static_cast<std::uint32_t>(corners.size());
                        const auto up = static_cast<std::uint32_t>(at + shadow.columns);
                        const auto x  = static_cast<float>(area_.min.x + size.x * static_cast<double>(column) / static_cast<double>(shadow.columns - 1));
                        const auto y  = static_cast<float>(area_.min.y + size.y * static_cast<double>(row) / static_cast<double>(shadow.rows - 1));
                        corners.push_back({{x, y, 0.0F}, {0, 0, 0, shadow.density[at]}});
                        if (row + 1 == shadow.rows || column + 1 == shadow.columns)
                            continue;
                        if (shadow.density[at] + shadow.density[at + 1] + shadow.density[up] + shadow.density[up + 1] > 0)
                            triangles.insert(triangles.end(), {at, at + 1, up + 1, at, up + 1, up});
                    }
                if (corners_->Init(static_cast<int>(corners.size()), attributes.data(), static_cast<int>(attributes.size())))
                    std::memcpy(corners_->ChangeData(), corners.data(), corners.size() * sizeof(Corner));
                if (triangles_->Init<unsigned int>(static_cast<int>(triangles.size())))
                    std::memcpy(triangles_->ChangeData(), triangles.data(), triangles.size() * sizeof(std::uint32_t));
                static const auto program = makeShadowProgram();
                aspect_->SetShaderProgram(program);
                aspect_->SetAlphaMode(Graphic3d_AlphaMode_Blend);
                aspect_->SetInteriorStyle(Aspect_IS_SOLID);
                myDrawer->SetDisplayMode(0); // the only one: what Presentation() looks for
                aspect_->SetEdgeOff();
                aspect_->SetPolygonOffsets(Aspect_POM_Fill, -2.0F, -8.0F); // over what it falls on
            }

            [[nodiscard]] bool AcceptDisplayMode(const int mode) const override
            {
                return mode == 0;
            }

          private:
            void Compute(const occ::handle<PrsMgr_PresentationManager>& /*manager*/, const occ::handle<Prs3d_Presentation>& presentation, const int /*mode*/) override
            {
                if (triangles_->NbElements == 0)
                    return;
                const auto group = presentation->NewGroup();
                group->SetGroupPrimitivesAspect(aspect_);
                group->AddPrimitiveArray(Graphic3d_TOPA_TRIANGLES, triangles_, corners_, nullptr, false);
                group->SetMinMaxValues(area_.min.x, area_.min.y, -1.0, area_.max.x, area_.max.y, 1.0);
            }

            void ComputeSelection(const occ::handle<SelectMgr_Selection>& /*selection*/, const int /*mode*/) override
            { }

            occ::handle<Graphic3d_AspectFillArea3d> aspect_;
            occ::handle<Graphic3d_Buffer>           corners_;
            occ::handle<Graphic3d_IndexBuffer>      triangles_;
            Box3                                    area_;
        };

        double distanceTo(const Box3& box, const Vec3& point)
        {
            const auto off = [](double low, double high, double at) { return std::max({low - at, at - high, 0.0}); };
            return std::hypot(off(box.min.x, box.max.x, point.x), off(box.min.y, box.max.y, point.y), off(box.min.z, box.max.z, point.z));
        }
    } // namespace

    WorkshopScene::WorkshopScene(occ::handle<AIS_InteractiveContext> context, occ::handle<V3d_View> view)
        : context_(std::move(context))
        , view_(std::move(view))
    {
        const auto& viewer = context_->CurrentViewer();
        viewer->InsertLayerBefore(layer_, Graphic3d_ZLayerSettings(), Graphic3d_ZLayerId_Default);
        // Models are drawn over the workshop, whatever is closer.
        Graphic3d_ZLayerSettings models = viewer->ZLayerSettings(Graphic3d_ZLayerId_Default);
        models.SetClearDepth(true);
        viewer->SetZLayerSettings(Graphic3d_ZLayerId_Default, models);
    }

    void WorkshopScene::setRunOnUi(std::function<void(std::function<void()>)> runOnUi, std::function<void()> onChanged)
    {
        runOnUi_   = std::move(runOnUi);
        onChanged_ = std::move(onChanged);
    }

    void WorkshopScene::turn(bool on)
    {
        isOn_    = on;
        isStale_ = true;
        if (!on)
        {
            clear();
            wanted_.reset();
        }
    }

    void WorkshopScene::setUp(const application::service::BuildVolume& printer, bool isEvening)
    {
        isStale_   = isStale_ || printer != printer_ || isEvening != isEvening_;
        printer_   = printer;
        isEvening_ = isEvening;
    }

    bool WorkshopScene::isSettled() const
    {
        return isOn_ && workshop_ != nullptr && wanted_ == workshop_->plan && (isOnStage_ || !isStale_);
    }

    void WorkshopScene::prepare(const std::vector<Model>& models, bool isMoving)
    {
        if (!isOn_)
            return;
        isOnStage_ = false;
        std::vector<Stood> stood;
        stood.reserve(models.size());
        for (const auto& [id, shape, at] : models)
            stood.push_back({id, shape.mesh().get(), {at.moveX, at.moveY, at.moveZ, at.rotateX, at.rotateY, at.rotateZ}});
        if (isStale_ || stood != stood_)
        {
            const bool areOthers = stood.empty() != stood_.empty() || !std::ranges::equal(stood, stood_, [](const Stood& a, const Stood& b) { return a.id == b.id && a.mesh == b.mesh; });
            areNew_              = areNew_ || areOthers;
            if (areOthers)
                std::erase_if(feet_, [&](const auto& foot) { return std::ranges::none_of(models, [&](const Model& model) { return model.id == foot.first; }); });
            stood_ = std::move(stood);
            follow(models, isMoving);
        }
        if (workshop_)
            arrange();
    }

    bool WorkshopScene::isKnown(const std::vector<Model>& models) const
    {
        return std::ranges::all_of(models, [&](const Model& model) { return feet_.at(model.id).isKnown; });
    }

    void WorkshopScene::follow(const std::vector<Model>& models, bool isMoving)
    {
        updateFeet(models, isMoving);
        isStale_ = isMoving || !isKnown(models);

        box_ = {};
        for (const Model& model : models)
            if (const auto& print = feet_.at(model.id).print; print && !print->box.empty())
            {
                const Vec3 move{model.transform.moveX, model.transform.moveY, model.transform.moveZ};
                box_.add(print->box.min + move);
                box_.add(print->box.max + move);
            }
        if (!isMoving && isKnown(models))
            suit(box_);
        if (!workshop_)
            return;
        std::vector<application::service::Standing> standing;
        for (const Model& model : models)
            if (const auto& print = feet_.at(model.id).print)
                standing.push_back({print.get(), {model.transform.moveX, model.transform.moveY, model.transform.moveZ}});
        castShadow(standing);
    }

    void WorkshopScene::suit(const Box3& standing)
    {
        standing_       = standing;
        const auto plan = application::service::workshopFor(standing, printer_, isEvening_);
        if (wanted_ != plan)
            want(plan);
        else if (workshop_ && workshop_->plan == plan)
            moveTo(application::service::seatOf(standing, plan, areNew_ ? std::nullopt : std::optional(seat_)));
        areNew_ = false;
    }

    void WorkshopScene::prepareStage(const Stage& stage, const std::optional<std::vector<application::service::Standing>>& standing)
    {
        if (!isOn_)
            return;
        isOnStage_ = true;
        box_       = stage.all;
        areNew_    = true;
        suit(stage.resting);
        // Once they no longer move, all is to be looked at anew.
        areNew_  = true;
        isStale_ = true;
        if (!workshop_)
            return;
        if (standing && (shadow_.IsNull() || *standing != cast_ || seat_ != castFrom_))
            castShadow(*standing, stage.all);
        arrange();
    }

    void WorkshopScene::updateFeet(const std::vector<Model>& models, bool isMoving)
    {
        constexpr int                              kAtOnce = 150'000; // triangles: takes a few milliseconds
        constexpr std::size_t                      kFew    = 8;       // models: parts have large faces, which take longer
        std::vector<application::service::ModelId> ids;
        std::vector<application::service::Turned>  turned;
        std::int64_t                               triangles = 0;
        for (const Model& model : models)
        {
            const auto&      at   = model.transform;
            const auto*      mesh = model.shape.mesh().get();
            const std::array angles{at.rotateX, at.rotateY, at.rotateZ};
            Foot&            foot = feet_[model.id];
            if (foot.print && foot.mesh != mesh)
                foot.print.reset(); // another shape: nothing of the old one holds
            if (foot.mesh == mesh && foot.turned == angles && (foot.isKnown || foot.request != 0))
                continue;
            foot.isKnown = false;
            if (isMoving && foot.print && model.shape.triangleCount() > kAtOnce)
                continue; // once it is put down
            foot.mesh   = mesh;
            foot.turned = angles;
            ids.push_back(model.id);
            turned.push_back({model.shape, at});
            triangles += model.shape.triangleCount();
        }
        if (ids.empty())
            return;
        const auto request = ++requests_;
        for (const auto id : ids)
            feet_.at(id).request = request;
        auto arrived = [this, ids, request](const std::vector<application::service::Footprint>& prints) {
            for (std::size_t i = 0; i < ids.size(); ++i)
                if (const auto known = feet_.find(ids[i]); known != feet_.end() && known->second.request == request)
                {
                    known->second.print   = std::make_shared<const application::service::Footprint>(prints[i]);
                    known->second.isKnown = true;
                    known->second.request = 0;
                }
        };
        auto& dispatcher = platform::threading::Dispatcher::getInstance();
        if (!runOnUi_ || (triangles <= kAtOnce && ids.size() <= kFew))
        {
            arrived(dispatcher.run(application::service::kFootprintOperation, [&] { return application::service::footprintsOf(turned); }));
            return;
        }
        dispatcher.submit(application::service::kFootprintOperation, [this, arrived = std::move(arrived), turned = std::move(turned), runOnUi = runOnUi_] {
            auto prints = application::service::footprintsOf(turned);
            runOnUi([this, arrived = arrived, prints = std::move(prints)] {
                arrived(prints);
                isStale_ = true;
                if (onChanged_)
                    onChanged_();
            });
        });
    }

    void WorkshopScene::want(const application::service::WorkshopPlan& plan)
    {
        constexpr std::size_t kKept = 4;
        wanted_                     = plan;
        if (const auto known = std::ranges::find(built_, plan, [](const auto& workshop) -> const auto& { return workshop->plan; }); known != built_.end())
        {
            std::rotate(built_.begin(), known, known + 1);
            show(built_.front());
            return;
        }
        const auto arrived = [this](std::shared_ptr<const Workshop> workshop) {
            built_.insert(built_.begin(), workshop);
            if (built_.size() > kKept)
                built_.pop_back();
            if (wanted_ == workshop->plan)
                show(std::move(workshop));
        };
        auto& dispatcher = platform::threading::Dispatcher::getInstance();
        if (!runOnUi_)
        {
            arrived(std::make_shared<const Workshop>(dispatcher.run(application::service::kWorkshopOperation, [&] { return application::service::buildWorkshop(plan); })));
            return;
        }
        dispatcher.submit(application::service::kWorkshopOperation, [this, plan, arrived, runOnUi = runOnUi_] {
            auto workshop = std::make_shared<const Workshop>(application::service::buildWorkshop(plan));
            runOnUi([this, arrived, workshop = std::move(workshop)] {
                arrived(workshop);
                isStale_ = true;
                if (onChanged_)
                    onChanged_();
            });
        });
    }

    void WorkshopScene::show(std::shared_ptr<const Workshop> workshop)
    {
        clear();
        workshop_          = std::move(workshop);
        const auto program = makeWorkshopProgram(*workshop_);
        pieces_.reserve(workshop_->pieces.size());
        for (const WorkshopPiece& piece : workshop_->pieces)
        {
            pieces_.emplace_back(new PieceObject(piece, program));
            pieces_.back()->SetZLayer(layer_);
        }
        moveTo(application::service::seatOf(standing_, workshop_->plan));
        for (const auto& piece : pieces_)
            display(piece);
        view_->SetAutoZFitMode(false); // arrange() sees to it
    }

    void WorkshopScene::moveTo(const Vec3& seat)
    {
        seat_ = seat;
        gp_Trsf move;
        move.SetTranslation(gp_Vec(seat.x, seat.y, seat.z));
        for (const auto& piece : pieces_)
            context_->SetLocation(piece, TopLoc_Location(move));
    }

    void WorkshopScene::castShadow(const std::vector<application::service::Standing>& standing, const Box3& within)
    {
        if (!shadow_.IsNull())
            context_->Remove(shadow_, false);
        shadow_.Nullify();
        cast_       = standing;
        castFrom_   = seat_;
        auto seated = standing;
        for (auto& shape : seated)
            shape.move = shape.move - seat_;
        const auto shadow = application::service::contactShadow(seated, application::service::groundOf(workshop_->plan), within.empty() ? within : Box3{within.min - seat_, within.max - seat_});
        if (shadow.density.empty())
            return;
        shadow_ = new ShadowObject(shadow);
        shadow_->SetZLayer(layer_);
        gp_Trsf move;
        move.SetTranslation(gp_Vec(seat_.x, seat_.y, seat_.z));
        shadow_->SetLocalTransformation(move);
        display(shadow_);
    }

    void WorkshopScene::display(const occ::handle<AIS_InteractiveObject>& object) const
    {
        context_->Display(object, 0, kNoSelection, false);
        object->SetInfiniteState(true); // does not count when the view is framed; only takes once it is displayed
    }

    void WorkshopScene::clear()
    {
        for (const auto& piece : pieces_)
            context_->Remove(piece, false);
        pieces_.clear();
        if (!shadow_.IsNull())
            context_->Remove(shadow_, false);
        shadow_.Nullify();
        workshop_.reset();
        view_->SetAutoZFitMode(true);
    }

    void WorkshopScene::arrange() const
    {
        const auto&  camera = view_->Camera();
        const gp_Pnt at     = camera->Eye();
        const Vec3   eye    = Vec3{at.X(), at.Y(), at.Z()} - seat_;
        Box3         own;
        if (!box_.empty())
        {
            own.add(box_.min - seat_);
            own.add(box_.max - seat_);
        }
        if (!shadow_.IsNull() && !shadow_->Presentation().IsNull())
            shadow_->Presentation()->SetVisible(eye.z > 0.0);
        for (std::size_t i = 0; i < pieces_.size(); ++i)
            if (const auto presentation = pieces_[i]->Presentation(); !presentation.IsNull())
                presentation->SetVisible(isInSight(*workshop_, workshop_->pieces[i], eye, own));

        // As far as the farthest corner; as near as what is looked at allows:
        // the nearer, the less the depths of things far away are told apart.
        Box3 all = workshop_->room;
        all.add(own);
        const Vec3   farthest{std::max(eye.x - all.min.x, all.max.x - eye.x), std::max(eye.y - all.min.y, all.max.y - eye.y), std::max(eye.z - all.min.z, all.max.z - eye.z)};
        const double depth   = 1.02 * std::hypot(farthest.x, farthest.y, farthest.z);
        const double looked  = std::max(own.empty() ? camera->Distance() : distanceTo(own, eye), camera->Distance() * 1e-3);
        const double closest = looked * std::clamp(20.0 / looked, 0.03, 0.2);
        camera->SetZRange(std::max(closest, depth * 1e-7), depth + looked);
    }
} // namespace ui::framework::occt
