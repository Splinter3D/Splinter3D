#pragma once

#include "geometry/section/monitor.hpp"
#include "geometry/section/placement.hpp"
#include "rendering/camera/orthographic_camera.hpp"
#include "rendering/renderer/color.hpp"
#include "rendering/renderer/figure.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

/**
 * @file illustrator.hpp
 * @brief Draws figures the way assembly instructions do: plain colours, a soft
 * light and dark outlines. On the processor, without a window or a graphics
 * card: it works in a script on a server, and gives the same picture everywhere.
 */

namespace rendering
{
    /** @brief A picture: rows from the top, three bytes (red, green, blue) for each pixel. */
    struct Image
    {
        std::size_t               width  = 0;
        std::size_t               height = 0;
        std::vector<std::uint8_t> rgb;
    };

    /** @brief A figure somewhere in the scene. */
    struct Drawn
    {
        const Figure*                figure = nullptr;
        geometry::section::Placement placement;
        renderer::Color              color{255, 255, 255};
        bool                         named = false; // Picture::names tells where its name fits
    };

    /** @brief A straight line in the scene, hidden where something is in front. */
    struct DrawnLine
    {
        geometry::section::Vec3 from;
        geometry::section::Vec3 to;
        double                  width = 2.0; // pixels
        renderer::Color         color{0, 0, 0};
    };

    struct Picture
    {
        /** @brief The middle of the largest visible area of a figure. */
        struct Name
        {
            geometry::section::Vec2 at;         // pixels, from the top left corner
            double                  room = 0.0; // distance from there to the edge of that area
        };

        Image                            image;
        std::vector<std::optional<Name>> names; // one for each figure: none if it can't be seen, or was not asked for
    };

    /** @brief The camera, moved and scaled for the scene to fill a picture of that size but for a margin (pixels). */
    [[nodiscard]] OrthographicCamera fitted(OrthographicCamera camera, std::span<const Drawn> scene, std::size_t width, std::size_t height, double margin);

    /** @brief What a picture is drawn on. */
    struct Canvas
    {
        std::size_t     width  = 0; // pixels
        std::size_t     height = 0;
        renderer::Color background{255, 255, 255};
    };

    [[nodiscard]] Picture draw(std::span<const Drawn> scene, std::span<const DrawnLine> lines, const OrthographicCamera& camera, const Canvas& canvas,
                               const geometry::section::Monitor& monitor = {});
} // namespace rendering
