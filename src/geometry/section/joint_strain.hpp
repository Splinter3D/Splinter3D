#pragma once

#include "geometry/section/loads.hpp"
#include "geometry/section/placement.hpp"
#include "geometry/section/strength.hpp"
#include "geometry/section/stress.hpp"

#include <cstddef>
#include <span>
#include <vector>

/**
 * @file joint_strain.hpp
 * @brief How strained the joints of a split model are once it is assembled.
 */

namespace geometry::section
{
    /** @brief What holds the parts on one side of a cut to those on the other. A part that was cut again is several of them. */
    struct Bond
    {
        std::vector<std::size_t> below; // index of the parts
        std::vector<std::size_t> above;
        Placement                plane; // from the axes of the cut (along it, then its normal) to the model's
        std::vector<Seam>        seams;
    };

    /** @brief How strained one joint is, on the same scale as Strain: 1 where it bears all that is allowed. */
    struct JointStrain
    {
        Vec3   at;           // in the model
        double radius = 0.0; // mm; of a round one as strong
        double strain = 0.0;
    };

    struct BondStrain
    {
        Vec3                     load;           // N: what the parts above do to those below
        bool                     isBare = false; // they bear something, and no joint holds them: only glue can
        std::vector<JointStrain> joints;

        /** @brief The most strained joint's; 0 without any. */
        [[nodiscard]] double worst() const noexcept;
    };

    /**
     * @brief How strained each joint is by what parts do to each other.
     *
     * As when joints are designed (see stressesOf()): what StressField::between()
     * says goes through a cut is shared out between the joints across it.
     *
     * @param exchanged In the same axes as the bonds.
     * @param safety How many times less than it breaks at is allowed.
     */
    [[nodiscard]] std::vector<BondStrain> strainOf(std::span<const Bond> bonds, std::span<const PartLoad> exchanged, const Material& material, double safety);
} // namespace geometry::section
