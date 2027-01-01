#pragma once

#include "geometry/section/math.hpp"

#include <cmath>
#include <numbers>

namespace rendering
{
    /**
     * @brief How a picture without perspective is taken: parallel lines stay
     * parallel and lengths comparable, as in assembly instructions.
     */
    struct OrthographicCamera
    {
        geometry::section::Vec3 right{1.0, 0.0, 0.0}; // unit vectors: the picture's own axes
        geometry::section::Vec3 up{0.0, 1.0, 0.0};
        geometry::section::Vec3 toward{0.0, 0.0, 1.0}; // the viewer
        geometry::section::Vec3 middle;                // drawn in the middle of the picture
        double                  scale = 1.0;           // pixels per mm

        /**
         * @brief Seen from a direction around the vertical (Z), in degrees:
         * azimuth from +X towards +Y, elevation from the horizon. An azimuth
         * of -90 is the front, and with an elevation of 90, a map with +Y up.
         */
        [[nodiscard]] static OrthographicCamera from(double azimuth, double elevation)
        {
            const double       a = azimuth * std::numbers::pi / 180.0;
            const double       e = elevation * std::numbers::pi / 180.0;
            OrthographicCamera camera;
            camera.toward = {std::cos(e) * std::cos(a), std::cos(e) * std::sin(a), std::sin(e)};
            camera.right  = {-std::sin(a), std::cos(a), 0.0};
            camera.up     = cross(camera.toward, camera.right);
            return camera;
        }

        /** @brief In pixels from the middle of the picture, y down; z: how close to the viewer, in pixels too. */
        [[nodiscard]] geometry::section::Vec3 project(const geometry::section::Vec3& p) const
        {
            const geometry::section::Vec3 offset = p - middle;
            return {dot(offset, right) * scale, -dot(offset, up) * scale, dot(offset, toward) * scale};
        }
    };
} // namespace rendering
