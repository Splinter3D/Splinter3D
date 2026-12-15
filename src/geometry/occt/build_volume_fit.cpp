#include <algorithm>
#include <array>
#include <geometry/occt/build_volume_fit.hpp>
#include <stdexcept>

namespace geometry::occt
{
    namespace
    {
        // Same empirically-observed Bnd_OBB construction noise as
        // grid_split.cpp's kObbNoiseTolerance (see its comment): a box
        // measured a hair over the build volume, by less than this, still
        // counts as fitting.
        constexpr double kObbNoiseTolerance = 1e-6;
    } // namespace

    bool fitsBuildVolume(const Bnd_OBB& box, double maxX, double maxY, double maxZ)
    {
        if (!(maxX > 0.0) || !(maxY > 0.0) || !(maxZ > 0.0))
            throw std::invalid_argument("fitsBuildVolume: maxX/maxY/maxZ must be strictly positive");

        std::array<double, 3> pieceDims{box.XHSize() * 2.0, box.YHSize() * 2.0, box.ZHSize() * 2.0};
        std::array<double, 3> buildDims{maxX, maxY, maxZ};
        std::sort(pieceDims.begin(), pieceDims.end());
        std::sort(buildDims.begin(), buildDims.end());

        for (std::size_t i = 0; i < pieceDims.size(); ++i)
            if (pieceDims[i] > buildDims[i] + kObbNoiseTolerance)
                return false;
        return true;
    }
} // namespace geometry::occt
