#pragma once

#include "geometry/occt/parallel_for.hpp"
#include "rendering/lights/baking.hpp"
#include "rendering/scene/scene_mesh.hpp"

#include <cstdint>
#include <vector>

/**
 * @file workshop.hpp
 * @brief The room models are shown in: a maker's workshop, built and lit here
 * from nothing but this code. See docs/WORKSHOP.md.
 */

namespace rendering::scene
{
    /** @brief What the models stand on. */
    enum class Support : std::uint8_t
    {
        Plate, ///< a printer's plate, on the desk
        Desk,
        Pedestal,
        Floor,
    };

    /** @brief What a workshop is to be like. Two that are equal are the same room. */
    struct WorkshopPlan
    {
        Support support = Support::Plate;
        Vec2    top{220.0, 220.0}; ///< the plate, or the top of the pedestal: along X and Y, mm
        bool    isRound = false;   ///< the plate: `top` is then its diameter
        double  height  = 800.0;   ///< the pedestal's
        Vec3    room{8000.0, 6400.0, 3200.0};
        bool    isEvening = false; ///< lit by its lamps, rather than by the day

        friend bool operator==(const WorkshopPlan&, const WorkshopPlan&) = default;
    };

    /** @brief Lamps on the ceiling, in rows, all alike. */
    struct CeilingLamps
    {
        Vec2   first; ///< the middle of the one at the lowest X and Y
        Vec2   pitch{1.0, 1.0};
        int    alongX = 0;
        int    alongY = 0;
        Vec2   half; ///< of each
        double z = 0.0;
        Vec3   brightness;
    };

    /**
     * @brief A room ready to be drawn. The point models stand on, the middle
     * of their support, is its origin; Z is up.
     */
    struct Workshop
    {
        WorkshopPlan       plan;
        std::vector<Piece> pieces;
        std::size_t        desk = 0; // which piece is the desk
        Box3               room;
        // What the shader shows in what shines, and on the floor in the sun.
        lights::Windows windows;
        Vec3            sky;
        lights::Sun     sun;
        CeilingLamps    lamps;
    };

    /** @brief How large a desk is, and how much of it is left free around its middle. */
    inline constexpr Vec3 kDesk{2400.0, 850.0, 760.0};
    inline constexpr Vec2 kFreeDesk{1040.0, 660.0};

    [[nodiscard]] Workshop buildWorkshop(const WorkshopPlan& plan, const geometry::occt::ParallelFor& parallelFor = {});

    /**
     * @brief Whether a piece is drawn: not when it would stand between the
     * eye and the models, or against a wall the eye is behind.
     */
    [[nodiscard]] bool isInSight(const Workshop& workshop, const Piece& piece, const Vec3& eye, const Box3& models);
} // namespace rendering::scene
