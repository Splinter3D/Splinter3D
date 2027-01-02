#pragma once

#include "geometry/section/footprint.hpp"
#include "geometry/section/math.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace rendering::lights
{
    /** @brief A shape over the ground: its footprint, and how far it was moved since. */
    struct Standing
    {
        const geometry::section::Footprint* footprint = nullptr;
        geometry::section::Vec3             move;

        friend bool operator==(const Standing&, const Standing&) = default;
    };

    /**
     * @brief The soft shadow shapes cast on the ground (z = 0) under a wide
     * light: dark and sharp where they touch it, lighter and wider the higher
     * they are over it.
     */
    struct ContactShadow
    {
        geometry::section::Box3   area;        ///< flat
        std::size_t               columns = 0; ///< of corners, along X
        std::size_t               rows    = 0;
        std::vector<std::uint8_t> density; ///< by corner, row by row from the lowest Y: 0 is none, 255 is black
    };

    /**
     * @param ground What it may fall on: nothing outside of it. Empty: everywhere.
     * @param within Where shapes that move stay, if they do: their shadows are
     * then drawn on the same grid all along, and don't shimmer.
     */
    [[nodiscard]] ContactShadow contactShadow(std::span<const Standing> shapes, const geometry::section::Box3& ground, const geometry::section::Box3& within = {});
} // namespace rendering::lights
