#pragma once

// Must come before any OCCT header (see the file).
#include "geometry/occt/windows_prelude.hpp"
// clang-format off: keep the prelude first
#include "geometry/occt/progress.hpp"
#include "geometry/occt/shape.hpp"
// clang-format on

#include <Bnd_OBB.hxx>
#include <vector>

namespace geometry::occt
{
    /**
     * @brief One cutting plane of a grid split, perpendicular to one local
     * axis of the Bnd_OBB it was built from (see gridPlanes()).
     */
    struct GridPlane
    {
        enum class Axis
        {
            X,
            Y,
            Z,
        };

        /** @brief Which local axis of the OBB this plane is perpendicular to. */
        Axis axis;

        /** @brief Signed distance (mm) from the OBB's center to this plane, along `axis`. */
        double offset;
    };

    /**
     * @brief The interior planes (see GridPlane) that cut `box` into a grid of
     * cells each fitting within `maxX` x `maxY` x `maxZ` (mm), one evenly
     * spaced set of parallel cuts per local axis that overflows its matching
     * maximum. Empty if `box` already fits as is.
     *
     * This follows the OBB's own axes, not the world's: a piece rotated 45°
     * is still split into straight cells along its own length/width/height,
     * not diagonally.
     *
     * @throws std::invalid_argument if `maxX`, `maxY` or `maxZ` is not
     * strictly positive.
     */
    [[nodiscard]] std::vector<GridPlane> gridPlanes(const Bnd_OBB& box, double maxX, double maxY, double maxZ);

    /**
     * @brief Splits `shape` along `planes` using BRepAlgoAPI_Splitter: one
     * shape holding every resulting piece, still joined into a single
     * compound. Separating it into one piece per cell (so each can be tested
     * against the build volume and exported on its own) is a later step, not
     * done here yet.
     *
     * Returns `shape` unchanged if `planes` is empty.
     *
     * @param shape A B-Rep shape (see Shape::toBRep(); a mesh shape has no
     * real faces for BRepAlgoAPI_Splitter to cut).
     * @param box The same Bnd_OBB `planes` was computed from (see
     * gridPlanes()): each plane's axis and offset are read in this box's
     * frame.
     * @param planes The cuts to apply, as returned by gridPlanes().
     * @param progress Receives the progress of the underlying boolean split;
     * a user break on it cancels the operation.
     * @throws std::invalid_argument if `shape` is null or a mesh shape,
     * std::runtime_error if cancelled or the split failed.
     */
    [[nodiscard]] Shape splitOnGrid(const Shape&                  shape,
                                    const Bnd_OBB&                box,
                                    const std::vector<GridPlane>& planes,
                                    const ProgressRange&          progress = ProgressRange());
} // namespace geometry::occt
