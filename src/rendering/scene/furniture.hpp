#pragma once

#include "rendering/scene/scene_mesh.hpp"
#include "rendering/scene/workshop.hpp"

#include <cstdint>

/**
 * @file furniture.hpp
 * @brief What stands in the workshop. Everything is at its real size: it is
 * there to tell how large the models are.
 *
 * Each is built around the point of the floor, desk or wall it stands on,
 * its front towards -Y.
 */

namespace rendering::scene
{
    /** @brief A colour as screens have it, 0xRRGGBB, as light. */
    [[nodiscard]] Vec3 light(std::uint32_t rgb);

    namespace materials
    {
        [[nodiscard]] Material wood();
        [[nodiscard]] Material steel();
        [[nodiscard]] Material black();
        [[nodiscard]] Material charcoal();
        [[nodiscard]] Material orange();
        [[nodiscard]] Material plastic(std::uint32_t rgb, double gloss = 0.35);
    } // namespace materials

    void addDesk(const Builder& floor);
    /** @brief The plate models lie on, its top at the height of `top`. */
    void addPrintPlate(const Builder& top, const Vec2& size, bool isRound);
    void addPedestal(const Builder& floor, const Vec2& top, double height);

    void addPrinter(const Builder& desk);
    /** @brief A desk lamp; gives where its light is, and which way it goes. */
    [[nodiscard]] lights::Lamp addDeskLamp(const Builder& desk, const Vec3& brightness);
    void                       addMug(const Builder& desk);
    void                       addPencils(const Builder& desk);
    void                       addRuler(const Builder& desk);
    void                       addCaliper(const Builder& desk);
    void                       addSpool(const Builder& base, std::uint32_t rgb);

    /** @brief A board with tools on it, its middle on the wall. */
    void addPegboard(const Builder& wall);
    void addShelves(const Builder& floor);
    void addToolChest(const Builder& floor);
    void addStool(const Builder& floor);
    void addPlant(const Builder& floor);
    void addDoor(const Builder& floor);
    void addExtinguisher(const Builder& wall);
} // namespace rendering::scene
