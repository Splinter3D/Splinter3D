#include "layer_view.hpp"

#include <Graphic3d_ArrayOfPolylines.hxx>
#include <Graphic3d_AspectFillArea3d.hxx>
#include <Graphic3d_AspectLine3d.hxx>
#include <Graphic3d_Buffer.hxx>
#include <Graphic3d_Group.hxx>
#include <Graphic3d_IndexBuffer.hxx>
#include <Graphic3d_MaterialAspect.hxx>
#include <NCollection_Vec4.hxx>
#include <Prs3d_Presentation.hxx>
#include <PrsMgr_PresentationManager.hxx>
#include <SelectMgr_Selection.hxx>
#include <TopLoc_Location.hxx>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <gp_Trsf.hxx>
#include <numbers>
#include <utility>

namespace ui::framework::occt
{
    using application::service::BedShape;
    using application::service::Box3;
    using application::service::BuildVolume;
    using application::service::ChosenModels;
    using application::service::LineMesh;
    using application::service::LineVertex;
    using application::service::SlicedPrint;

    namespace
    {
        constexpr int    kNoSelection = -1;
        constexpr double kWhole       = 0.8;  // how bright a whole print is: more, and lights wash its shape out
        constexpr double kUnderneath  = 0.28; // what is under the layer shown
        constexpr double kAmbient     = 0.3;  // share of it that comes from everywhere, for both
        constexpr double kFine        = 0.01; // mm: how finely that layer is drawn

        Graphic3d_MaterialAspect plasticOf(double brightness, double ambient)
        {
            const auto               greyOf = [](double level) { return Quantity_Color(level, level, level, Quantity_TOC_RGB); }; // the colour of each vertex is multiplied by it
            Graphic3d_MaterialAspect plastic(Graphic3d_NameOfMaterial_UserDefined);
            plastic.SetAmbientColor(greyOf(brightness * ambient));
            plastic.SetDiffuseColor(greyOf(brightness));
            plastic.SetSpecularColor(Quantity_NOC_BLACK);
            plastic.SetEmissiveColor(Quantity_NOC_BLACK);
            return plastic;
        }

        // The edge of a bed, where slicers measure from.
        class BedOutline final : public AIS_InteractiveObject
        {
            DEFINE_STANDARD_RTTI_INLINE(BedOutline, AIS_InteractiveObject)

          public:
            explicit BedOutline(const BuildVolume& volume)
                : volume_(volume)
            {
                myDrawer->SetDisplayMode(0); // the only one
                line_->SetColor(Quantity_Color(0.35, 0.35, 0.35, Quantity_TOC_RGB));
                line_->SetWidth(1.5F);
            }

            [[nodiscard]] bool AcceptDisplayMode(const int mode) const override
            {
                return mode == 0;
            }

          private:
            void Compute(const occ::handle<PrsMgr_PresentationManager>& /*manager*/, const occ::handle<Prs3d_Presentation>& presentation, const int /*mode*/) override
            {
                constexpr int                                 kSides = 96; // of a round one
                const bool                                    round  = volume_.shape == BedShape::Round;
                const int                                     sides  = round ? kSides : 4;
                const occ::handle<Graphic3d_ArrayOfPolylines> edge   = new Graphic3d_ArrayOfPolylines(sides + 1);
                for (int i = 0; i <= sides; ++i)
                {
                    const int corner = i % sides;
                    if (const double turn = 2.0 * std::numbers::pi * corner / sides; round)
                        edge->AddVertex(volume_.width / 2.0 * std::cos(turn), volume_.width / 2.0 * std::sin(turn), 0.0);
                    else
                        edge->AddVertex(corner == 1 || corner == 2 ? volume_.width : 0.0, corner >= 2 ? volume_.depth : 0.0, 0.0);
                }
                const auto group = presentation->NewGroup();
                group->SetGroupPrimitivesAspect(line_);
                group->AddPrimitiveArray(edge);
            }

            void ComputeSelection(const occ::handle<SelectMgr_Selection>& /*selection*/, const int /*mode*/) override
            { }

            BuildVolume                         volume_;
            occ::handle<Graphic3d_AspectLine3d> line_ = new Graphic3d_AspectLine3d();
        };
    } // namespace

    // Triangles in the colours of their vertices, as bright as asked.
    class LinesOfPlastic final : public AIS_InteractiveObject
    {
        DEFINE_STANDARD_RTTI_INLINE(LinesOfPlastic, AIS_InteractiveObject)

      public:
        explicit LinesOfPlastic(std::shared_ptr<const LineMesh> mesh)
            : mesh_(std::move(mesh))
        {
            myDrawer->SetDisplayMode(0); // the only one
            look_->SetInteriorStyle(Aspect_IS_SOLID);
            look_->SetFaceCulling(Graphic3d_TypeOfBackfacingModel_DoubleSided); // there is nothing under a line
            look_->SetShadingModel(Graphic3d_TypeOfShadingModel_Phong);
            look_->SetEdgeOff();
            setBrightness(1.0, 1.0);
        }

        // Ambient light is the same from everywhere: the less of it, the better the shape shows.
        void setBrightness(double brightness, double ambient)
        {
            look_->SetFrontMaterial(plasticOf(brightness, ambient));
            look_->SetBackMaterial(plasticOf(brightness, ambient));
            SynchronizeAspects();
        }

        [[nodiscard]] bool AcceptDisplayMode(const int mode) const override
        {
            return mode == 0;
        }

      private:
        void Compute(const occ::handle<PrsMgr_PresentationManager>& /*manager*/, const occ::handle<Prs3d_Presentation>& presentation, const int /*mode*/) override
        {
            if (mesh_->indices.empty())
                return;
            const std::array<Graphic3d_Attribute, 3> layout{{{Graphic3d_TOA_POS, Graphic3d_TOD_VEC3}, {Graphic3d_TOA_NORM, Graphic3d_TOD_VEC3}, {Graphic3d_TOA_COLOR, Graphic3d_TOD_VEC4UB}}};
            const occ::handle<Graphic3d_Buffer>      vertices = new Graphic3d_Buffer(Graphic3d_Buffer::DefaultAllocator());
            const occ::handle<Graphic3d_IndexBuffer> indices  = new Graphic3d_IndexBuffer(Graphic3d_Buffer::DefaultAllocator());
            if (!vertices->Init(static_cast<int>(mesh_->vertices.size()), layout.data(), static_cast<int>(layout.size())) || !indices->Init<unsigned int>(static_cast<int>(mesh_->indices.size())))
                return; // out of memory
            std::memcpy(vertices->ChangeData(), mesh_->vertices.data(), mesh_->vertices.size() * sizeof(LineVertex));
            std::memcpy(indices->ChangeData(), mesh_->indices.data(), mesh_->indices.size() * sizeof(std::uint32_t));
            const auto group = presentation->NewGroup();
            group->SetGroupPrimitivesAspect(look_);
            group->SetMinMaxValues(mesh_->box.min.x, mesh_->box.min.y, mesh_->box.min.z, mesh_->box.max.x, mesh_->box.max.y, mesh_->box.max.z);
            group->AddPrimitiveArray(Graphic3d_TOPA_TRIANGLES, indices, vertices, occ::handle<Graphic3d_BoundBuffer>(), /*theToEvalMinMax=*/false);
        }

        void ComputeSelection(const occ::handle<SelectMgr_Selection>& /*selection*/, const int /*mode*/) override
        { }

        std::shared_ptr<const LineMesh>         mesh_;
        occ::handle<Graphic3d_AspectFillArea3d> look_ = new Graphic3d_AspectFillArea3d();
    };

    LayerView::LayerView(occ::handle<AIS_InteractiveContext> context, std::shared_ptr<const SlicedPrint> print)
        : context_(std::move(context))
        , print_(std::move(print))
        , bed_(new BedOutline(print_->settings.volume))
    {
        show(0, print_->plates.front().layers.size());
    }

    LayerView::~LayerView()
    {
        removePlate();
        remove(top_);
        context_->Remove(bed_, false);
    }

    void LayerView::display(const occ::handle<AIS_InteractiveObject>& object) const
    {
        gp_Trsf place;
        place.SetTranslation(gp_Vec(print_->origin.x, print_->origin.y, print_->origin.z));
        context_->SetLocation(object, TopLoc_Location(place));
        context_->Display(object, 0, kNoSelection, false);
    }

    void LayerView::remove(occ::handle<LinesOfPlastic>& object) const
    {
        if (object.IsNull())
            return;
        context_->Remove(object, false);
        object.Nullify();
    }

    void LayerView::removePlate()
    {
        for (auto& lines : all_)
            remove(lines);
        all_.clear();
    }

    bool LayerView::isShown(std::size_t model) const
    {
        return models_.empty() || models_.contains(model);
    }

    void LayerView::show(std::size_t whichPlate, std::size_t upTo)
    {
        whichPlate          = std::min(whichPlate, print_->plates.size() - 1);
        const auto& shown   = print_->plates[whichPlate];
        const auto  last    = shown.layers.empty() ? 0 : shown.layers.size() - 1;
        const bool  isOther = all_.empty() || whichPlate != plate_;
        plate_              = whichPlate;
        layer_              = std::min(upTo, last);
        if (isOther)
        {
            removePlate();
            models_.clear();
            for (const LineMesh& look : shown.looks)
            {
                all_.emplace_back(new LinesOfPlastic(std::shared_ptr<const LineMesh>(print_, &look)))->AddClipPlane(above_);
                display(all_.back());
            }
        }
        drawTop();
    }

    void LayerView::showOnly(ChosenModels models)
    {
        models_ = std::move(models);
        for (std::size_t i = 0; i < all_.size(); ++i)
            if (isShown(i))
                display(all_[i]);
            else
                context_->Erase(all_[i], false);
        drawTop();
    }

    void LayerView::drawTop()
    {
        const auto& shown   = print_->plates[plate_];
        const bool  isWhole = layer_ + 1 >= shown.layers.size();
        remove(top_);
        for (const auto& lines : all_)
            lines->setBrightness(isWhole ? kWhole : kUnderneath, kAmbient);
        above_->SetOn(!isWhole);
        if (isWhole)
            return;
        // Just above where that layer starts: what is left of it is covered by the layer itself.
        const double height = print_->settings.layer;
        const double from   = shown.layers[layer_].top - height;
        above_->SetEquation(NCollection_Vec4<double>(0.0, 0.0, -1.0, print_->origin.z + from + 0.02 * height));
        top_ = new LinesOfPlastic(std::make_shared<const LineMesh>(application::service::meshOf(shown.layers[layer_], height, kFine, models_)));
        display(top_);
    }

    void LayerView::showBed(bool shown)
    {
        if (shown == context_->IsDisplayed(bed_))
            return;
        if (!shown)
        {
            context_->Erase(bed_, false);
            return;
        }
        display(bed_);
        bed_->SetInfiniteState(true); // framing what is printed leaves it out
    }

    Box3 LayerView::bounds() const
    {
        Box3        box;
        const auto& looks = print_->plates[plate_].looks;
        for (std::size_t i = 0; i < looks.size(); ++i)
            if (isShown(i))
                box.add(looks[i].box);
        return box.empty() ? box : Box3{box.min + print_->origin, box.max + print_->origin};
    }
} // namespace ui::framework::occt
