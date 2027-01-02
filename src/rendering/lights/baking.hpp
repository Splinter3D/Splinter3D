#pragma once

#include "geometry/occt/parallel_for.hpp"
#include "rendering/scene/scene_mesh.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

/**
 * @file baking.hpp
 * @brief Works out the light in a room once, on the processor: at every
 * corner of what is drawn, so that drawing it costs next to nothing.
 */

namespace rendering::lights
{
    using geometry::section::Box3;
    using geometry::section::Vec3;

    /** @brief A flat light: gives its light on the side where u turns left to v. */
    struct Lamp
    {
        Vec3 corner;
        Vec3 u;
        Vec3 v;
        Vec3 brightness;
    };

    /** @brief Rows of windows along the wall at the lowest X, all alike: those let the sun in. */
    struct Windows
    {
        double first  = 0.0; ///< where the first one starts along Y
        double pitch  = 1.0; ///< from one to the next
        int    count  = 0;
        double width  = 0.0;
        double bottom = 0.0;
        double top    = 0.0;
    };

    struct Sun
    {
        Vec3 towards;    ///< a unit vector
        Vec3 brightness; ///< of a white surface it shines straight on; none: it is not up
    };

    /** @brief The walls around it all, from the inside. */
    struct Shell
    {
        Box3                box;
        std::array<Vec3, 6> colours{}; ///< towards -X, +X, -Y, +Y, -Z (the floor), +Z
        Windows             windows;
    };

    /** @brief What stops light, sorted so that a ray only meets the few near it. */
    class Solids
    {
      public:
        explicit Solids(std::span<const scene::Solid> solids);

        /** @brief The first one a ray enters before `reach`, which becomes how far; kNoSolid if none. */
        [[nodiscard]] std::uint32_t firstHit(const Vec3& from, const Vec3& along, double& reach) const;
        /** @brief Whether a ray enters any before `reach`. */
        [[nodiscard]] bool isBlocked(const Vec3& from, const Vec3& along, double reach) const;
        /** @brief Whether a point is inside one, other than the one it belongs to. */
        [[nodiscard]] bool isBuried(const Vec3& point, std::uint32_t own) const;

        [[nodiscard]] const scene::Solid& operator[](std::uint32_t index) const
        {
            return solids_[index];
        }

      private:
        struct Node
        {
            Box3          box;
            std::uint32_t first = 0; // its solids in order_, or its first child: the other follows
            std::uint32_t count = 0; // 0: it has children
        };

        void split(std::uint32_t node);
        // Calls visit(solid) for those whose box a ray may meet before `reach`, until it returns true.
        template <typename Visit>
        bool meetAlong(const Vec3& from, const Vec3& direction, const double& reach, const Visit& visit) const;

        std::span<const scene::Solid> solids_;
        std::vector<std::uint32_t>    order_;
        std::vector<Node>             nodes_;
    };

    struct Setting
    {
        Shell             shell;
        std::vector<Lamp> lamps;
        Sun               sun;
        double            usual = 1.0; // what gets straight to the walls, the floor and the ceiling, on average
    };

    /**
     * @brief Fills in the light at every corner of these pieces: straight from
     * the lamps, the windows and the sun, and what the room sends back. Solids
     * soften or stop it.
     * A room brighter than `setting.usual` is dimmed to it, as eyes do.
     * @return what every light was multiplied by for that, 1 at most.
     */
    double bake(std::span<scene::Piece> pieces, std::span<const scene::Solid> solids, const Setting& setting, const geometry::occt::ParallelFor& parallelFor = {});
} // namespace rendering::lights
