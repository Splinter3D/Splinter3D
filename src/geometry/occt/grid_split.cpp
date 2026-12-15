#include <BRepAlgoAPI_Splitter.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <Message_ProgressScope.hxx>
#include <NCollection_List.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>
#include <cmath>
#include <geometry/occt/grid_split.hpp>
#include <gp_Dir.hxx>
#include <gp_Pln.hxx>
#include <gp_Pnt.hxx>
#include <stdexcept>

namespace geometry::occt
{
    namespace
    {
        // Bnd_OBB's half-sizes carry a little numeric noise from however the box was
        // built (inertia axes, point fit, ...) - observed up to ~2e-7mm on its full
        // size. 1 micron is well below anything that matters for a printable part,
        // but comfortably absorbs that noise; Precision::Confusion() (1e-7) is not
        // quite enough once it is doubled from half-size to full-size.
        constexpr double kObbNoiseTolerance = 1e-6;

        // Appends the interior cuts needed along one OBB axis so every
        // resulting cell is no larger than maxDim; nothing if it already fits.
        void appendAxisPlanes(std::vector<GridPlane>& planes, GridPlane::Axis axis, double halfSize, double maxDim)
        {
            if (!(maxDim > 0.0))
                throw std::invalid_argument("gridPlanes: maxX/maxY/maxZ must be strictly positive");

            const double fullSize = 2.0 * halfSize;
            // A size within tolerance of a clean multiple of maxDim is treated as that
            // multiple, both here (already fits) and below (cell count), so OBB noise
            // never adds a spurious extra cut right at an exact boundary.
            const double sizeForCellCount = fullSize - kObbNoiseTolerance;
            if (sizeForCellCount <= maxDim)
                return;

            const auto   numCells = static_cast<int>(std::ceil(sizeForCellCount / maxDim));
            const double cellSize = fullSize / static_cast<double>(numCells);
            for (int i = 1; i < numCells; ++i)
                planes.push_back(GridPlane{axis, -halfSize + cellSize * static_cast<double>(i)});
        }

        gp_Dir axisDirection(const Bnd_OBB& box, GridPlane::Axis axis)
        {
            switch (axis)
            {
                case GridPlane::Axis::X:
                    return gp_Dir(box.XDirection());
                case GridPlane::Axis::Y:
                    return gp_Dir(box.YDirection());
                case GridPlane::Axis::Z:
                default:
                    return gp_Dir(box.ZDirection());
            }
        }
    } // namespace

    std::vector<GridPlane> gridPlanes(const Bnd_OBB& box, double maxX, double maxY, double maxZ)
    {
        std::vector<GridPlane> planes;
        appendAxisPlanes(planes, GridPlane::Axis::X, box.XHSize(), maxX);
        appendAxisPlanes(planes, GridPlane::Axis::Y, box.YHSize(), maxY);
        appendAxisPlanes(planes, GridPlane::Axis::Z, box.ZHSize(), maxZ);
        return planes;
    }

    Shape splitOnGrid(const Shape& shape, const Bnd_OBB& box, const std::vector<GridPlane>& planes,
                      const ProgressRange& progress)
    {
        if (shape.isNull())
            throw std::invalid_argument("splitOnGrid: shape is null");
        if (!shape.mesh().IsNull())
            throw std::invalid_argument("splitOnGrid: shape is a mesh shape, convert with Shape::toBRep() first");
        if (planes.empty())
            return shape;

        // Half-extent of a cutting face, generous enough to fully cross the OBB from
        // any of its three faces regardless of which two axes the plane spans.
        const double halfExtent = 1.2 * (box.XHSize() + box.YHSize() + box.ZHSize());

        NCollection_List<TopoDS_Shape> tools;
        for (const GridPlane& plane : planes)
        {
            const gp_Dir normal = axisDirection(box, plane.axis);
            const gp_Pnt origin(box.Center() + normal.XYZ() * plane.offset);
            const gp_Pln pln(origin, normal);

            BRepBuilderAPI_MakeFace faceMaker(pln, -halfExtent, halfExtent, -halfExtent, halfExtent);
            if (!faceMaker.IsDone())
                throw std::runtime_error("splitOnGrid: failed to build a cutting plane");
            tools.Append(faceMaker.Face());
        }

        NCollection_List<TopoDS_Shape> objects;
        objects.Append(shape.value());

        BRepAlgoAPI_Splitter splitter;
        splitter.SetArguments(objects);
        splitter.SetTools(tools);

        Message_ProgressScope scope(progress, "Grid split", 1);
        splitter.Build(scope.Next());
        if (scope.UserBreak())
            throw std::runtime_error("Grid split cancelled");
        if (splitter.HasErrors() || splitter.Shape().IsNull())
            throw std::runtime_error("Grid split failed");

        return Shape(splitter.Shape());
    }
} // namespace geometry::occt
