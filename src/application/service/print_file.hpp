#pragma once

#include "application/service/print_settings.hpp"
#include "application/service/scene_service.hpp"
#include "geometry/section/monitor.hpp"

#include <array>
#include <cstddef>
#include <ostream>
#include <string>
#include <vector>

namespace application::service
{
    /** @brief A model on a plate. */
    struct PrintItem
    {
        std::size_t model = 0; ///< Its place in the list given to platesFor().
        Vec3        move;      ///< From where the scene has it to the plate.
        Vec3        center;    ///< The middle of what it covers of the plate.
    };

    /** @brief The middle of the bed, as slicers measure: from a corner of it, or from the middle of a round one. */
    [[nodiscard]] Vec3 middleOf(const BuildVolume& volume) noexcept;

    /** @brief What is printed at once. */
    using PrintPlate = std::vector<PrintItem>;

    /**
     * @brief Puts models on as few plates as it easily can, each down on the bed.
     *
     * They stay as they lie next to each other in the scene if that fits one
     * plate without any over another; one too large for the bed has a plate of its own.
     *
     * @param boxes What each takes of the scene.
     * @param gap How far apart those that are moved are, mm.
     */
    [[nodiscard]] std::vector<PrintPlate> platesFor(const std::vector<Box3>& boxes, const BuildVolume& volume, double gap);

    /**
     * @brief Writes a plate as a 3MF file (3dmanufacturing.org): the models,
     * their colours, and how to print them in the way settings.slicer reads.
     *
     * Each colour is a material of the file, and a filament: in the order they
     * are met, that of what is not painted first. Besides the standard's,
     * triangles have the painting of the slicer, which goes by the numbers of
     * its filaments.
     *
     * @throws std::length_error if it would be over 4 GB.
     */
    void writePrintFile(std::ostream& out, const std::vector<SceneService::Model>& models, const PrintPlate& plate, const PrintSettings& settings,
                        const geometry::section::Monitor& monitor);

    /** @brief The filament a whole triangle is painted with, the first being 1, as slicers write it. */
    [[nodiscard]] std::string paintingCode(std::size_t filament);
} // namespace application::service
