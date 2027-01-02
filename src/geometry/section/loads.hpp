#pragma once

#include "geometry/section/cube_element.hpp"
#include "geometry/section/math.hpp"

#include <algorithm>
#include <vector>

/**
 * @file loads.hpp
 * @brief What a model has to bear, and what it is made of. Lengths in mm,
 * forces in newtons, stresses in MPa (N/mm2).
 */

namespace geometry::section
{
    /**
     * @brief What is inside of a print: sparse lines, further in than the
     * walls, the top and the bottom. Solid all through by default.
     */
    struct Core
    {
        LayeredStiffness stiffness;     // the way it goes up is Loads::down, turned over
        double           plastic = 1.0; // share of it that is plastic; all of it: solid, whatever the rest
        double           walls   = 0.0; // how thick what is solid around it is, mm: on the sides,
        double           caps    = 0.0; // above and below

        [[nodiscard]] constexpr bool isSolid() const noexcept
        {
            return plastic >= 1.0;
        }

        friend bool operator==(const Core&, const Core&) = default;
    };

    /**
     * @brief What parts are printed in. PLA by default, as measured on printed
     * samples: see docs/SECTIONING.md for the source.
     */
    struct Material
    {
        double strength      = 50.0;    // along the lines the nozzle draws, MPa
        double betweenLayers = 17.0;    // what holds one layer to the next, MPa
        double stiffness     = 2300.0;  // Young's modulus, MPa
        double poisson       = 0.35;    // how much it narrows when stretched
        double density       = 1.24e-6; // kg/mm3
        Core   core{};                  // as the model stands: how parts are turned to be printed is not known yet

        friend bool operator==(const Material&, const Material&) = default;
    };

    /** @brief A push or a pull on a point of the model. */
    struct Force
    {
        Vec3 at{};
        Vec3 newtons{};

        friend bool operator==(const Force&, const Force&) = default;
    };

    /** @brief What acts on a model once assembled, in its own coordinates. */
    struct Loads
    {
        std::vector<Force> forces;
        std::vector<Vec3>  held;                 // points that can't move; none: it stands on its base
        bool               weight = false;       // its own
        Vec3               down{0.0, 0.0, -1.0}; // unit vector

        /** @brief Whether there is nothing to bear. */
        [[nodiscard]] bool empty() const noexcept
        {
            return forces.empty() && !weight;
        }

        friend bool operator==(const Loads&, const Loads&) = default;
    };

    /** @brief The same loads in other coordinates: `place` tells where a point is there, and `turn` turns directions. */
    template <typename Place>
    [[nodiscard]] Loads relocated(Loads loads, const Place& place, const Rotation& turn)
    {
        std::ranges::transform(loads.forces, loads.forces.begin(), [&](const Force& force) { return Force{place(force.at), turn * force.newtons}; });
        std::ranges::transform(loads.held, loads.held.begin(), place);
        loads.down = turn * loads.down;
        return loads;
    }

    /**
     * @brief What the part above a cut does to the one below where they touch,
     * as the cut sees it: directions along it are those of Plane::basis().
     */
    struct CutLoad
    {
        double pull = 0.0;  // N, apart; negative: together
        Vec2   shear;       // N, along the cut
        Vec2   bend;        // N mm: how strongly it opens the cut, and on which side
        double twist = 0.0; // N mm, around the normal

        /** @brief That of a force and a moment, given in the cut's axes (along it, then its normal), around the middle of the contact. */
        [[nodiscard]] static CutLoad of(const Vec3& force, const Vec3& moment) noexcept
        {
            // A pull at (x, y) from the middle has a moment of (y, -x) times itself.
            return {force.z, {force.x, force.y}, {-moment.y, moment.x}, moment.z};
        }

        friend bool operator==(const CutLoad&, const CutLoad&) = default;
    };

    /** @brief Standard gravity, m/s2: newtons for a kilogram. */
    inline constexpr double kGravity = 9.80665;
} // namespace geometry::section
