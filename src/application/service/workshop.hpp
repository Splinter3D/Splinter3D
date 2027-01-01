#pragma once

#include "application/service/scene_geometry.hpp"
#include "geometry/occt/footprint.hpp"
#include "rendering/lights/contact_shadow.hpp"
#include "rendering/scene/workshop.hpp"

#include <optional>
#include <vector>

/**
 * @file workshop.hpp
 * @brief Which workshop the models are shown in, and where in it: depends on
 * how large they are, so that they look as large as they would be.
 */

namespace application::service
{
    using rendering::scene::isInSight;
    using rendering::scene::kBrightest;
    using rendering::scene::Support;
    using rendering::scene::Workshop;
    using rendering::scene::WorkshopPlan;
    using WorkshopPiece  = rendering::scene::Piece;
    using WorkshopVertex = rendering::scene::Vertex;
    using geometry::section::Footprint;
    using geometry::section::Vec2;
    using rendering::lights::contactShadow;
    using rendering::lights::ContactShadow;
    using rendering::lights::Standing;

    /** @brief The operation a workshop is built under, in the background. */
    inline constexpr const char* kWorkshopOperation = "viewer.workshop";
    /** @brief The operation large models' footprints are worked out under. */
    inline constexpr const char* kFootprintOperation = "viewer.footprint";

    /**
     * @brief The workshop that suits models within a box: on the printer's
     * plate if it can print them, else on the desk, on a pedestal, or on the
     * floor of a room large enough to walk around them. With no model, a
     * plate that waits for one.
     *
     * Sizes that are nearly the same give the same plan: it is only built
     * anew when it would look different.
     */
    [[nodiscard]] WorkshopPlan workshopFor(const Box3& models, const BuildVolume& printer, bool isEvening);

    /**
     * @brief Where the middle of the support goes for models to stand on it:
     * under the lowest one. Around the middle of them, or where it was
     * (`before`) for as long as they are all over it: what the user moves
     * then moves in the room, rather than the room with it.
     */
    [[nodiscard]] Vec3 seatOf(const Box3& models, const WorkshopPlan& plan, const std::optional<Vec3>& before = std::nullopt);

    /** @brief What models may stand on, around the middle of the support. */
    [[nodiscard]] Box3 groundOf(const WorkshopPlan& plan);

    struct Turned
    {
        Shape     shape;
        Transform transform;
    };

    /** @brief What each shape covers of the ground once it is turned, not moved: see geometry::occt::footprintOf(). On the threads of the current Dispatcher::run(). */
    [[nodiscard]] std::vector<Footprint> footprintsOf(const std::vector<Turned>& shapes);

    /** @brief Builds a workshop on the threads of the current Dispatcher::run(). */
    [[nodiscard]] Workshop buildWorkshop(const WorkshopPlan& plan);
} // namespace application::service
