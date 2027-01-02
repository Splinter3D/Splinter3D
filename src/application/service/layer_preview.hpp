#pragma once

#include "application/service/gcode_file.hpp"
#include "application/service/paint.hpp"
#include "application/service/print_file.hpp"
#include "application/service/scene_service.hpp"
#include "geometry/section/monitor.hpp"
#include "geometry/slicing/toolpaths.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <set>
#include <span>
#include <string_view>
#include <vector>

/**
 * @file layer_preview.hpp
 * @brief Models as they will be printed, line by line, to be looked at before (see docs/PRINTING.md).
 */

namespace application::service
{
    using LineKind = geometry::slicing::Kind;

    /// In the order they are printed.
    inline constexpr std::array<LineKind, 8> kLineKinds{LineKind::Skirt, LineKind::Brim, LineKind::Support, LineKind::InnerWall,
                                                        LineKind::OuterWall, LineKind::Bridge, LineKind::Solid, LineKind::Infill};

    /** @brief What a kind of line is drawn in: about the same as in most slicers. */
    [[nodiscard]] Rgb colourOf(LineKind kind) noexcept;

    /** @brief As texts are called after it. */
    [[nodiscard]] std::string_view idOf(LineKind kind) noexcept;

    /** @brief A corner of what is drawn, laid out as graphics cards take it. */
    struct LineVertex
    {
        std::array<float, 3>        at{};
        std::array<float, 3>        normal{};
        std::array<std::uint8_t, 4> colour{}; ///< linear
    };

    static_assert(sizeof(LineVertex) == 28);

    /** @brief Models looked at, by their place on a plate; all if there is none. */
    using ChosenModels = std::set<std::size_t>;

    /** @brief Lines of plastic as triangles. */
    struct LineMesh
    {
        std::vector<LineVertex>    vertices;
        std::vector<std::uint32_t> indices; ///< three for each triangle
        Box3                       box;

        void add(const LineMesh& other);
    };

    /**
     * @brief The lines of a layer: each like a roof, as high as the layer and as wide as the plastic.
     * @param height Of the layer, mm.
     * @param tolerance How far from where they are lines may be drawn, mm: the more, the lighter it is.
     * @param models Those whose lines are wanted.
     */
    [[nodiscard]] LineMesh meshOf(const geometry::slicing::Layer& layer, double height, double tolerance, const ChosenModels& models = {});

    /// How many points lines are drawn with at most, about: more would be slow without a graphics card of its own.
    inline constexpr std::size_t kMostLinePoints = 700'000;

    /**
     * @brief Those of several layers, drawn less finely if that takes more than `most` points.
     * @return the lines of each of so many models, then those that are of none.
     */
    [[nodiscard]] std::vector<LineMesh> meshesOf(std::span<const geometry::slicing::Layer> layers, std::size_t models, double height, std::size_t most,
                                                 const geometry::section::Monitor& monitor);

    /** @brief What is printed at once, sliced. Lines say which of the items they are of. */
    struct SlicedPlate
    {
        PrintPlate                            items;
        std::vector<geometry::slicing::Layer> layers;
        PrintEstimate                         estimate;
        std::vector<LineMesh>                 looks; ///< of every layer: that of each item, then what goes around several
    };

    /** @brief Models, sliced. */
    struct SlicedPrint
    {
        PrintSettings                    settings;
        std::vector<SceneService::Model> models;
        std::vector<SlicedPlate>         plates;
        Vec3                             origin; ///< Of the plates, in the scene: what is on them is where the models are.

        [[nodiscard]] PrintEstimate estimate() const;
        /** @brief Whether it is that of these models, and of no other. */
        [[nodiscard]] bool isOf(const std::vector<ModelId>& ids) const;
    };

    /** @brief Where one is when looking at a print layer by layer. */
    struct ShownLayer
    {
        std::shared_ptr<const SlicedPrint> print;
        std::size_t                        plate = 0;
        std::size_t                        layer = 0;
        ChosenModels                       models; ///< of the plate

        /** @brief All that is printed at once with it. */
        [[nodiscard]] const SlicedPlate& onPlate() const
        {
            return print->plates.at(plate);
        }
    };

    /** @brief The corner of the plates, in a scene where models take this much room. */
    [[nodiscard]] Vec3 plateOrigin(const Box3& models, const BuildVolume& volume);
} // namespace application::service
