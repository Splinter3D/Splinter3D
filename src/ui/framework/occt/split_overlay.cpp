#include "split_overlay.hpp"

#include <AIS_InteractiveObject.hxx>
#include <Graphic3d_ArrayOfPoints.hxx>
#include <Graphic3d_ArrayOfSegments.hxx>
#include <Graphic3d_ArrayOfTriangles.hxx>
#include <Graphic3d_AspectFillArea3d.hxx>
#include <Graphic3d_AspectLine3d.hxx>
#include <Graphic3d_AspectMarker3d.hxx>
#include <Graphic3d_Group.hxx>
#include <Prs3d_Presentation.hxx>
#include <PrsMgr_PresentationManager.hxx>
#include <SelectMgr_Selection.hxx>
#include <TopLoc_Location.hxx>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <gp_Trsf.hxx>
#include <numbers>
#include <utility>

namespace ui::framework::occt
{
    using application::service::Box3;
    using application::service::CutOutline;
    using application::service::ModelId;
    using application::service::Vec3;

    namespace
    {
        constexpr int    kNoSelection = -1;
        constexpr double kSweep       = 1.5;  // seconds along an axis
        constexpr double kFlash       = 0.6;  // seconds a new outline takes to settle
        constexpr double kFade        = 0.9;  // seconds to go away
        constexpr double kThrough     = 0.3;  // how strong what is behind the model is
        constexpr double kSheet       = 0.16; // and the sheet of light

        gp_Pnt toPoint(const Vec3& p)
        {
            return {p.x, p.y, p.z};
        }

        double eased(double share)
        {
            const double s = std::clamp(share, 0.0, 1.0);
            return s * s * (3.0 - 2.0 * s);
        }

        Vec3 along(std::size_t axis, double by)
        {
            return application::service::Vec3{axis == 0 ? by : 0.0, axis == 1 ? by : 0.0, axis == 2 ? by : 0.0};
        }
    } // namespace

    // Lines, points, or a sheet with lines around it, in one colour that can change.
    class LinesObject final : public AIS_InteractiveObject
    {
        DEFINE_STANDARD_RTTI_INLINE(LinesObject, AIS_InteractiveObject)

      public:
        LinesObject(CutOutline lines, std::vector<Vec3> points, std::vector<Vec3> sheet, const Graphic3d_ZLayerId layer)
            : lines_(std::move(lines))
            , points_(std::move(points))
            , sheet_(std::move(sheet))
        {
            myDrawer->SetDisplayMode(0); // the only one
            SetZLayer(layer);
            line_->SetAlphaMode(Graphic3d_AlphaMode_Blend);
            line_->SetWidth(2.5F);
            fill_->SetAlphaMode(Graphic3d_AlphaMode_Blend);
            fill_->SetInteriorStyle(Aspect_IS_SOLID);
            fill_->SetShadingModel(Graphic3d_TypeOfShadingModel_Unlit);
            fill_->SetFaceCulling(Graphic3d_TypeOfBackfacingModel_DoubleSided);
            fill_->SetEdgeOff();
            point_->SetType(Aspect_TOM_BALL);
            point_->SetScale(3.0F);
        }

        // `strength`, from 0 to 1, is how much it hides what is behind.
        void setLook(const Quantity_Color& colour, double strength)
        {
            const auto seen = static_cast<float>(std::clamp(strength, 0.0, 1.0));
            line_->SetInteriorColor(Quantity_ColorRGBA(colour, seen)); // the colour of lines and points too
            point_->SetInteriorColor(Quantity_ColorRGBA(colour, seen));
            fill_->SetInteriorColor(Quantity_ColorRGBA(colour, seen * static_cast<float>(kSheet)));
            SynchronizeAspects();
        }

        [[nodiscard]] bool AcceptDisplayMode(const int mode) const override
        {
            return mode == 0;
        }

      private:
        void Compute(const occ::handle<PrsMgr_PresentationManager>& /*manager*/, const occ::handle<Prs3d_Presentation>& presentation, const int /*mode*/) override
        {
            if (sheet_.size() == 4)
            {
                const occ::handle<Graphic3d_ArrayOfTriangles> faces = new Graphic3d_ArrayOfTriangles(4, 6);
                for (const auto& corner : sheet_)
                    faces->AddVertex(toPoint(corner));
                faces->AddEdges(1, 2, 3);
                faces->AddEdges(1, 3, 4);
                const auto group = presentation->NewGroup();
                group->SetGroupPrimitivesAspect(fill_);
                group->AddPrimitiveArray(faces);
            }
            if (!lines_.empty())
            {
                const occ::handle<Graphic3d_ArrayOfSegments> segments = new Graphic3d_ArrayOfSegments(static_cast<int>(2 * lines_.size()));
                for (const auto& line : lines_)
                {
                    segments->AddVertex(toPoint(line.from));
                    segments->AddVertex(toPoint(line.to));
                }
                const auto group = presentation->NewGroup();
                group->SetGroupPrimitivesAspect(line_);
                group->AddPrimitiveArray(segments);
            }
            if (!points_.empty())
            {
                const occ::handle<Graphic3d_ArrayOfPoints> dots = new Graphic3d_ArrayOfPoints(static_cast<int>(points_.size()));
                for (const auto& point : points_)
                    dots->AddVertex(toPoint(point));
                const auto group = presentation->NewGroup();
                group->SetGroupPrimitivesAspect(point_);
                group->AddPrimitiveArray(dots);
            }
        }

        void ComputeSelection(const occ::handle<SelectMgr_Selection>& /*selection*/, const int /*mode*/) override
        { }

        CutOutline                              lines_;
        std::vector<Vec3>                       points_;
        std::vector<Vec3>                       sheet_; // its corners
        occ::handle<Graphic3d_AspectLine3d>     line_  = new Graphic3d_AspectLine3d();
        occ::handle<Graphic3d_AspectFillArea3d> fill_  = new Graphic3d_AspectFillArea3d();
        occ::handle<Graphic3d_AspectMarker3d>   point_ = new Graphic3d_AspectMarker3d();
    };

    SplitOverlay::SplitOverlay(occ::handle<AIS_InteractiveContext> context, const Quantity_Color& light)
        : context_(std::move(context))
        , light_(light)
    { }

    void SplitOverlay::display(const occ::handle<LinesObject>& object)
    {
        context_->Display(object, 0, kNoSelection, false);
        object->SetInfiniteState(true); // framing the models leaves it out
    }

    void SplitOverlay::begin(ModelId model, const Box3& box)
    {
        finish(model, false);
        Show         show;
        const double beyond = 0.06 * length(box.size()); // of the model, all around
        const Vec3   margin = Vec3{beyond, beyond, beyond};
        show.box            = {box.min - margin, box.max + margin};
        const Vec3 size     = show.box.size();
        for (std::size_t axis = 0; axis < show.sheets.size(); ++axis)
        {
            const std::size_t across = (axis + 1) % 3;
            const std::size_t up     = (axis + 2) % 3;
            const Vec3        first  = show.box.min; // where the model starts: it is moved from there
            const Vec3        second = first + along(across, size[across]);
            const Vec3        third  = second + along(up, size[up]);
            const Vec3        fourth = first + along(up, size[up]);
            show.sheets.at(axis)     = new LinesObject({{first, second}, {second, third}, {third, fourth}, {fourth, first}}, {}, {first, second, third, fourth}, Graphic3d_ZLayerId_Top);
        }
        shows_.emplace(model, std::move(show));
    }

    void SplitOverlay::add(ModelId model, const application::service::SplitProgress::News& news)
    {
        const auto found = shows_.find(model);
        if (found == shows_.end())
            return;
        const auto mark = [&](const CutOutline& lines, const std::vector<Vec3>& points) {
            Mark made;
            made.seen    = new LinesObject(lines, points, {}, Graphic3d_ZLayerId_Top);
            made.through = new LinesObject(lines, points, {}, Graphic3d_ZLayerId_Topmost);
            for (const auto& object : {made.seen, made.through})
                display(object);
            found->second.marks.push_back(std::move(made));
        };
        for (const auto& outline : news.cuts)
            if (!outline.empty())
                mark(outline, {});
        if (!news.joints.empty())
            mark({}, news.joints);
    }

    void SplitOverlay::finish(ModelId model, bool fades)
    {
        const auto found = shows_.find(model);
        if (found == shows_.end())
            return;
        auto& show = found->second;
        if (fades && !show.marks.empty())
        {
            show.fading = 0.0;
            for (const auto& sheet : show.sheets)
                context_->Remove(sheet, false);
            return;
        }
        remove(show);
        shows_.erase(found);
    }

    void SplitOverlay::remove(const Show& show)
    {
        for (const auto& sheet : show.sheets)
            context_->Remove(sheet, false);
        for (const auto& mark : show.marks)
        {
            context_->Remove(mark.seen, false);
            context_->Remove(mark.through, false);
        }
    }

    // One axis after the other, from one end of the model to the other.
    void SplitOverlay::sweep(const Show& show)
    {
        const double turn = show.age / kSweep;
        const auto   axis = static_cast<std::size_t>(turn) % show.sheets.size();
        const double way  = turn - std::floor(turn);
        for (std::size_t i = 0; i < show.sheets.size(); ++i)
        {
            const auto& sheet = show.sheets.at(i);
            if (i != axis)
            {
                if (context_->IsDisplayed(sheet))
                    context_->Erase(sheet, false);
                continue;
            }
            sheet->setLook(light_, std::sin(way * std::numbers::pi)); // comes and goes at the ends
            const Vec3 move = along(axis, eased(way) * show.box.size()[axis]);
            gp_Trsf    to;
            to.SetTranslation(gp_Vec(move.x, move.y, move.z));
            context_->SetLocation(sheet, TopLoc_Location(to));
            if (!context_->IsDisplayed(sheet))
                display(sheet);
        }
    }

    bool SplitOverlay::advance(double seconds)
    {
        for (auto at = shows_.begin(); at != shows_.end();)
        {
            auto& show = at->second;
            show.age += seconds;
            if (show.fading >= 0.0)
                show.fading += seconds;
            if (show.fading >= kFade)
            {
                remove(show);
                at = shows_.erase(at);
                continue;
            }
            const double left = show.fading < 0.0 ? 1.0 : 1.0 - eased(show.fading / kFade);
            for (auto& mark : show.marks)
            {
                mark.age += seconds;
                const Quantity_Color colour(Quantity_Color(Quantity_NOC_WHITE).Rgb() * static_cast<float>(1.0 - eased(mark.age / kFlash)) + light_.Rgb() * static_cast<float>(eased(mark.age / kFlash)));
                mark.seen->setLook(colour, left);
                mark.through->setLook(colour, left * kThrough);
            }
            if (show.fading < 0.0)
                sweep(show);
            ++at;
        }
        return !shows_.empty();
    }

    bool SplitOverlay::isEmpty() const noexcept
    {
        return shows_.empty();
    }
} // namespace ui::framework::occt
