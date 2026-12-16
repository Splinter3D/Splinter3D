#include <Poly_Triangulation.hxx>
#include <algorithm>
#include <geometry/manifold/manifold_split.hpp>
#include <geometry/manifold/mesh_conversion.hpp>
#include <gp_Pnt.hxx>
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

        gp_Pnt minPoint = triangulation->Node(1);
        gp_Pnt maxPoint = minPoint;
        for (int i = 2; i <= triangulation->NbNodes(); ++i)
        {
            const gp_Pnt node = triangulation->Node(i);
            minPoint.SetX(std::min(minPoint.X(), node.X()));
            minPoint.SetY(std::min(minPoint.Y(), node.Y()));
            minPoint.SetZ(std::min(minPoint.Z(), node.Z()));
            maxPoint.SetX(std::max(maxPoint.X(), node.X()));
            maxPoint.SetY(std::max(maxPoint.Y(), node.Y()));
            maxPoint.SetZ(std::max(maxPoint.Z(), node.Z()));
        }

        const gp_Pnt center(0.5 * (minPoint.X() + maxPoint.X()), 0.5 * (minPoint.Y() + maxPoint.Y()),
                            0.5 * (minPoint.Z() + maxPoint.Z()));
        return Bnd_OBB(center, gp_Dir(1, 0, 0), gp_Dir(0, 1, 0), gp_Dir(0, 0, 1),
                       0.5 * (maxPoint.X() - minPoint.X()), 0.5 * (maxPoint.Y() - minPoint.Y()),
                       0.5 * (maxPoint.Z() - minPoint.Z()));
    }
} // namespace geometry::manifold
