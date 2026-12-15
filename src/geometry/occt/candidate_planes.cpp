#include <geometry/occt/candidate_planes.hpp>
#include <stdexcept>

namespace geometry::occt
{
    namespace
    {
        void appendAxisCandidates(std::vector<GridPlane>& planes, GridPlane::Axis axis, double halfSize, double step)
        {
            for (double offset = -halfSize + step; offset < halfSize; offset += step)
                planes.push_back(GridPlane{axis, offset});
        }
    } // namespace

    std::vector<GridPlane> candidatePlanes(const Bnd_OBB& box, double step)
    {
        if (!(step > 0.0))
            throw std::invalid_argument("candidatePlanes: step must be strictly positive");

        std::vector<GridPlane> planes;
        appendAxisCandidates(planes, GridPlane::Axis::X, box.XHSize(), step);
        appendAxisCandidates(planes, GridPlane::Axis::Y, box.YHSize(), step);
        appendAxisCandidates(planes, GridPlane::Axis::Z, box.ZHSize(), step);
        return planes;
    }
} // namespace geometry::occt
