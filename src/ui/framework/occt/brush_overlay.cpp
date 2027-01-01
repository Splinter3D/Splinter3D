#include "brush_overlay.hpp"

#include "colour.hpp"

#include <AIS_DisplayMode.hxx>
#include <AIS_Shape.hxx>
#include <Aspect_PolygonOffsetMode.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <Graphic3d_ZLayerId.hxx>
#include <Poly_Triangulation.hxx>
#include <TopLoc_Location.hxx>
#include <TopoDS_Edge.hxx>
#include <gp_Ax2.hxx>
#include <gp_Ax3.hxx>
#include <gp_Circ.hxx>
#include <gp_Trsf.hxx>
#include <utility>

namespace ui::framework::occt
{
    namespace
    {
        constexpr int kNoSelection = -1;

        gp_Pnt toPoint(const application::service::Vec3& p)
        {
            return {p.x, p.y, p.z};
        }
    } // namespace

    BrushOverlay::BrushOverlay(occ::handle<AIS_InteractiveContext> context)
        : context_(std::move(context))
    { }

    void BrushOverlay::showRing(const application::service::Vec3& at, const application::service::Vec3& normal, double radius)
    {
        if (ring_.IsNull() || radius != radius_)
        {
            hideRing();
            const occ::handle<AIS_Shape> ring = new AIS_Shape(BRepBuilderAPI_MakeEdge(gp_Circ(gp_Ax2(), radius)).Edge());
            ring->SetColor(Quantity_NOC_WHITE);
            ring->SetWidth(2.0);
            ring->SetZLayer(Graphic3d_ZLayerId_Topmost);
            ring_   = ring;
            radius_ = radius;
        }
        gp_Trsf place;
        place.SetTransformation(gp_Ax3(toPoint(at), gp_Dir(normal.x, normal.y, normal.z)), gp_Ax3());
        context_->SetLocation(ring_, TopLoc_Location(place));
        if (!context_->IsDisplayed(ring_))
        {
            context_->Display(ring_, AIS_WireFrame, kNoSelection, false);
            ring_->SetInfiniteState(true); // framing the models leaves it out
        }
    }

    void BrushOverlay::hideRing()
    {
        if (ring_.IsNull())
            return;
        context_->Remove(ring_, false);
        ring_.Nullify();
    }

    void BrushOverlay::addPatch(application::service::ModelId model, const std::vector<application::service::Stroke::Corners>& triangles, const application::service::Transform& place,
                                const application::service::Rgb& colour)
    {
        if (triangles.empty())
            return;
        const auto                            count = static_cast<int>(triangles.size());
        const occ::handle<Poly_Triangulation> mesh  = new Poly_Triangulation(3 * count, count, false);
        for (int i = 0; i < count; ++i)
        {
            const auto& corners = triangles[static_cast<std::size_t>(i)];
            for (int corner = 0; corner < 3; ++corner)
                mesh->SetNode(3 * i + corner + 1, toPoint(corners.at(static_cast<std::size_t>(corner))));
            mesh->SetTriangle(i + 1, {3 * i + 1, 3 * i + 2, 3 * i + 3});
        }
        const auto                          shape = application::service::Shape::fromMesh(mesh);
        const occ::handle<MeshPresentation> patch = new MeshPresentation(shape.value());
        patch->setPending(1); // its only one
        patch->setPrepared(1, prepareMesh(shape));
        paintPlastic(*patch, toQuantity(colour));
        patch->SetPolygonOffsets(Aspect_POM_Fill, -1.0F, -2.0F); // over the model it lies on
        patch->SetZLayer(Graphic3d_ZLayerId_Top);
        context_->SetLocation(patch, TopLoc_Location(application::service::toTrsf(place)));
        context_->Display(patch, AIS_Shaded, kNoSelection, false);
        patch->SetInfiniteState(true);
        patches_[model].push_back(patch);
    }

    void BrushOverlay::dropPatches(application::service::ModelId model)
    {
        const auto found = patches_.find(model);
        if (found == patches_.end())
            return;
        for (const auto& patch : found->second)
            context_->Remove(patch, false);
        patches_.erase(found);
    }
} // namespace ui::framework::occt
