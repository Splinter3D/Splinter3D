#include "geometry/section/strain.hpp"

#include "geometry/section/parallel.hpp"

#include <Poly_Triangulation.hxx>
#include <algorithm>
#include <array>
#include <cstddef>
#include <gp_Pnt.hxx>

namespace geometry::section
{
    namespace
    {
        bool hasLongerEdge(const Poly_Triangulation& mesh, double limit, const Monitor& monitor)
        {
            return gather(
                monitor, static_cast<std::size_t>(mesh.NbTriangles()), false,
                [&](bool& found, std::size_t i) {
                    std::array<int, 3> n{};
                    mesh.Triangle(static_cast<int>(i) + 1).Get(n[0], n[1], n[2]);
                    const std::array<gp_Pnt, 3> corners{mesh.Node(n[0]), mesh.Node(n[1]), mesh.Node(n[2])};
                    for (std::size_t corner = 0; corner < 3; ++corner)
                        found = found || corners.at(corner).SquareDistance(corners.at((corner + 1) % 3)) > limit * limit;
                },
                [](bool& found, bool other) { found = found || other; });
        }
    } // namespace

    Strain::Strain(const Mesh& mesh, const Loads& loads, const Material& material, const Options& options, const Monitor& monitor)
        : frame_(options.frame)
        , allowed_(material.betweenLayers / options.safety)
        , field_(mesh, relocated(loads, [&](const Vec3& point) { return options.frame * point; }, options.frame), material, monitor, options.cells)
    { }

    double Strain::scale() const noexcept
    {
        return worst() > 0.0 ? std::min(worst(), 1.0) : 1.0;
    }

    StrainDrawing drawStrain(const Strain& strain, const occt::Shape& shape, const Placement& placement, double scale, const Monitor& monitor)
    {
        constexpr std::size_t kMost = 500'000; // triangles more: plenty for a screen
        if (shape.mesh().IsNull())
            return {};
        StrainDrawing drawing{.shape = shape, .shades = {}};
        const double  longest = 1.5 * strain.field().cell(); // nothing changes faster than that
        if (hasLongerEdge(*shape.mesh(), longest, monitor))
        {
            Mesh mesh = fromShape(shape, monitor);
            subdivide(mesh, longest, kMost, monitor);
            drawing.shape = toShape(mesh, shape.precision().value_or(occt::Shape::Precision::Single), monitor);
        }
        const occ::handle<Poly_Triangulation> mesh = drawing.shape.mesh();
        drawing.shades.resize(static_cast<std::size_t>(mesh->NbNodes()));
        forEachItem(monitor, drawing.shades.size(), [&](std::size_t i) {
            const gp_Pnt p      = mesh->Node(static_cast<int>(i) + 1);
            const Vec3   where  = placement({p.X(), p.Y(), p.Z()});
            const double here   = strain.at(where) / scale;
            const double around = std::min(strain.around(where) / scale, 1.0);
            // The worst is often a sharp corner no wider than a cube, lost between nodes. Elsewhere, the steps of the cubes would show.
            drawing.shades[i] = static_cast<float>(std::min(here + (around - here) * around * around * around, 1.0));
        });
        return drawing;
    }

    Vec3 Strain::worstAt() const
    {
        return inverse(frame_) * field_.worstAt();
    }
} // namespace geometry::section
