#include <Poly_Triangulation.hxx>
#include <algorithm>
#include <array>
#include <cstddef>
#include <geometry/manifold/manifold_split.hpp>
#include <geometry/manifold/mesh_conversion.hpp>
#include <geometry/occt/principal_axes.hpp>
#include <gp_Pnt.hxx>
#include <limits>
#include <manifold/manifold.h>
#include <stdexcept>
#include <string>

namespace geometry::manifold
{
    namespace
    {
        void checkStatus(const ::manifold::Manifold& mesh, const char* function, const char* context)
        {
            const auto status = mesh.Status();
            if (status != ::manifold::Manifold::Error::NoError)
                // Manifold::ToString(Error) only exists under its own MANIFOLD_DEBUG
                // build flag, which this project does not set - report the error
                // code's own numeric value instead of duplicating its string table.
                throw std::runtime_error(std::string(function) + ": " + context + " is not a valid manifold mesh (::manifold::Manifold::Error #" + std::to_string(static_cast<int>(status)) + ")");
        }

        gp_Dir axisDirection(const Bnd_OBB& box, occt::GridPlane::Axis axis)
        {
            switch (axis)
            {
                case occt::GridPlane::Axis::X:
                    return gp_Dir(box.XDirection());
                case occt::GridPlane::Axis::Y:
                    return gp_Dir(box.YDirection());
                case occt::GridPlane::Axis::Z:
                default:
                    return gp_Dir(box.ZDirection());
            }
        }

        // The tightest box with these 3 (assumed orthonormal) axes that
        // still contains every one of `nodes`: projects each node onto each
        // axis and keeps the min/max.
        Bnd_OBB obbFromAxes(const std::vector<gp_Pnt>& nodes, const std::array<gp_Dir, 3>& axes)
        {
            const gp_XYZ          origin = nodes.front().XYZ();
            std::array<double, 3> minProjection{std::numeric_limits<double>::max(),
                                                std::numeric_limits<double>::max(),
                                                std::numeric_limits<double>::max()};
            std::array<double, 3> maxProjection{std::numeric_limits<double>::lowest(),
                                                std::numeric_limits<double>::lowest(),
                                                std::numeric_limits<double>::lowest()};
            for (const gp_Pnt& node : nodes)
            {
                const gp_XYZ relative = node.XYZ() - origin;
                for (std::size_t axis = 0; axis < 3; ++axis)
                {
                    const double projection = relative * axes[axis].XYZ();
                    minProjection[axis]     = std::min(minProjection[axis], projection);
                    maxProjection[axis]     = std::max(maxProjection[axis], projection);
                }
            }

            gp_XYZ                center = origin;
            std::array<double, 3> halfSize{};
            for (std::size_t axis = 0; axis < 3; ++axis)
            {
                const double mid = 0.5 * (minProjection[axis] + maxProjection[axis]);
                center += axes[axis].XYZ() * mid;
                halfSize[axis] = 0.5 * (maxProjection[axis] - minProjection[axis]);
            }
            return Bnd_OBB(gp_Pnt(center), axes[0], axes[1], axes[2], halfSize[0], halfSize[1], halfSize[2]);
        }

        double volumeOf(const Bnd_OBB& box)
        {
            return 8.0 * box.XHSize() * box.YHSize() * box.ZHSize();
        }
    } // namespace

    std::pair<occt::Shape, occt::Shape> splitByPlane(const occt::Shape& shape, const gp_Dir& normal,
                                                     double originOffset)
    {
        const ::manifold::Manifold input = toManifold(shape);
        checkStatus(input, "splitByPlane", "the input shape");

        const ::manifold::vec3 n(normal.X(), normal.Y(), normal.Z());
        auto [first, second] = input.SplitByPlane(n, originOffset);
        checkStatus(first, "splitByPlane", "the first half");
        checkStatus(second, "splitByPlane", "the second half");

        return {fromManifold(first), fromManifold(second)};
    }

    std::pair<occt::Shape, occt::Shape> splitByPlane(const occt::Shape& shape, const Bnd_OBB& box,
                                                     const occt::GridPlane& plane)
    {
        const gp_Dir normal       = axisDirection(box, plane.axis);
        const double originOffset = box.Center() * normal.XYZ() + plane.offset;
        return splitByPlane(shape, normal, originOffset);
    }

    std::vector<occt::Shape> decompose(const occt::Shape& shape)
    {
        const ::manifold::Manifold mesh = toManifold(shape);
        checkStatus(mesh, "decompose", "the shape");

        std::vector<occt::Shape> pieces;
        for (const ::manifold::Manifold& piece : mesh.Decompose())
            pieces.push_back(fromManifold(piece));
        return pieces;
    }

    Bnd_OBB meshBoundingBox(const occt::Shape& shape)
    {
        const occ::handle<Poly_Triangulation> triangulation = shape.mesh();
        if (triangulation.IsNull())
            throw std::invalid_argument("meshBoundingBox: shape is not a mesh shape");
        if (triangulation->NbNodes() == 0)
            throw std::invalid_argument("meshBoundingBox: shape's mesh has no node");

        std::vector<gp_Pnt> nodes;
        nodes.reserve(static_cast<std::size_t>(triangulation->NbNodes()));
        for (int i = 1; i <= triangulation->NbNodes(); ++i)
            nodes.push_back(triangulation->Node(i));

        // The mesh's own natural orientation (see geometry::occt::principalAxesOf()),
        // not the world's - the fix for the axis-aligned regression this
        // function started out as (see geometry/README.md and
        // CUTTING_NOTES.txt's step 11). Vertex PCA is a heuristic, not a
        // guaranteed-tightest fit: a non-convex, bent shape (an L, a T, ...)
        // can come out with a *larger* PCA box than the plain world-axis one,
        // confirmed empirically on this project's own L-shape test fixture
        // (PCA: ~12500 mm^3; world-axis: 9000 mm^3, for the same 5000 mm^3
        // part) - so this keeps the world-axis box as a floor, never
        // regressing below what the function already did before this
        // change, and only benefits from PCA when it is actually tighter.
        const occt::PrincipalAxes axes = occt::principalAxesOf(nodes);

        const Bnd_OBB worldAligned = obbFromAxes(nodes, {gp_Dir(1, 0, 0), gp_Dir(0, 1, 0), gp_Dir(0, 0, 1)});
        const Bnd_OBB oriented     = obbFromAxes(nodes, {axes.first, axes.second, axes.third});
        return volumeOf(oriented) < volumeOf(worldAligned) ? oriented : worldAligned;
    }
} // namespace geometry::manifold
