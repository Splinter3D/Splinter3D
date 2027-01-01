#pragma once

#include "geometry/section/mesh.hpp"
#include "geometry/section/monitor.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace rendering
{
    /**
     * @brief A mesh ready to be drawn at any size: several versions of it, the
     * coarser the smaller they are drawn, so that what a picture costs depends
     * on its size and not on the model's millions of triangles.
     */
    class Figure
    {
      public:
        /** @brief A direction, in 127ths. */
        using Normal = std::array<std::int8_t, 3>;

        struct Level
        {
            double                                    cell = 0.0; // how far surfaces may have moved, mm
            std::vector<std::array<float, 3>>         points;
            std::vector<std::array<std::uint32_t, 3>> triangles;
            // At each corner: the surface's own direction, smoothed over the
            // neighbours that nearly go the same way. Edges stay sharp.
            std::vector<std::array<Normal, 3>> normals;
        };

        explicit Figure(geometry::section::Mesh mesh, const geometry::section::Monitor& monitor = {});

        /** @brief The coarsest version that looks right where a pixel is that wide, mm. */
        [[nodiscard]] const Level& forPixel(double millimeters) const;

        /** @brief The versions, the finest first. */
        [[nodiscard]] const std::vector<Level>& levels() const noexcept
        {
            return levels_;
        }

        [[nodiscard]] const geometry::section::Box3& box() const noexcept
        {
            return box_;
        }

      private:
        std::vector<Level>      levels_;
        geometry::section::Box3 box_;
    };
} // namespace rendering
