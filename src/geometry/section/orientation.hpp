#pragma once

#include "geometry/section/build_volume.hpp"
#include "geometry/section/math.hpp"
#include "geometry/section/mesh.hpp"
#include "geometry/section/monitor.hpp"

#include <optional>
#include <span>
#include <vector>

namespace geometry::section
{
    struct OrientationSettings
    {
        BuildVolume volume;
        double      overhangAngle = 45.0; // degrees from vertical a surface may lean out before it needs support
        double      firstLayer    = 0.3;  // mm: what is lower than this lies on the bed
    };

    /** @brief A joint plug, for what its direction changes: standing up it is weak across its layers. */
    struct PlugAxis
    {
        Vec3   direction;
        double strength = 0.0; // mm2, see Joint::strength
    };

    /** @brief What printing a part one way up costs. */
    struct PrintCost
    {
        double supportVolume = 0.0; // mm3 of space to fill with supports
        double supportedArea = 0.0; // mm2 of the part resting on them, seen from above
        double contactArea   = 0.0; // mm2 of the part lying on the bed
        double height        = 0.0; // mm
        double footprint     = 0.0; // mm2, of its bounding box on the bed
        double uprightPlugs  = 0.0; // mm2 of joint plugs that would stand up

        /**
         * @brief In mm3 of support: supports first, then the marks they
         * leave, too little contact with the bed, plugs standing up, and the
         * height when nothing else decides.
         */
        [[nodiscard]] double total() const noexcept;
    };

    struct Orientation
    {
        Rotation  rotation; // then move it up or down so that its lowest point is at 0
        PrintCost cost;
    };

    /**
     * @brief What printing a part with `up` upwards costs. Supports go from
     * each overhang down to the part or bed under it, measured column by
     * column on a grid. The inside of joint sockets does not count: narrow
     * enough to print without support.
     */
    [[nodiscard]] PrintCost printCost(const Mesh& mesh, const Vec3& up, std::span<const PlugAxis> plugs, const OrientationSettings& settings,
                                      const Monitor& monitor = {});

    /**
     * @brief That rotation, turned further around the vertical to take the
     * least room on the bed; empty if the part is too wide for it however
     * turned. Its height is not looked at.
     */
    [[nodiscard]] std::optional<Rotation> placedOnBed(const Mesh& mesh, const Rotation& rotation, const BuildVolume& volume, const Monitor& monitor = {});

    /**
     * @brief The way up that needs the least support among those that fit the
     * build volume, turned to take the least room on the bed; empty if none fits.
     *
     * Tried: each large flat face of the part on the bed (its cut faces are),
     * its six sides, and directions all around. All are first compared by a
     * quick estimate (supports going down to the bed through anything, see
     * direction_scan.hpp), then the best by printCost().
     */
    [[nodiscard]] std::optional<Orientation> bestOrientation(const Mesh& mesh, std::span<const PlugAxis> plugs, const OrientationSettings& settings,
                                                             const Monitor& monitor = {});
} // namespace geometry::section
