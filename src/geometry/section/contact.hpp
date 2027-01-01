#pragma once

#include "geometry/section/cut.hpp"
#include "geometry/section/loads.hpp"
#include "geometry/section/math.hpp"
#include "geometry/section/mesh.hpp"
#include "geometry/section/raster.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace geometry::section
{
    /**
     * @brief How much solid material surrounds each point of a contact: from
     * the centre of a cell, nothing is hollow within `distance` of it, over
     * the depth the map was made for.
     */
    struct ClearanceMap
    {
        Grid               grid;
        std::vector<float> distance; // mm, per cell; 0 outside the contact

        /** @brief The cell with the most material around it, and how much. */
        struct Best
        {
            Vec2   position;
            double distance = 0.0;
        };

        [[nodiscard]] Best best() const;

        /**
         * @brief Up to `count` positions with at least `radius` of material
         * around them, as far apart from each other as they can be, none
         * closer than `spacing`.
         */
        [[nodiscard]] std::vector<Vec2> spread(double radius, double spacing, std::size_t count) const;
    };

    /**
     * @brief One connected area where a part below a cut touches a part above
     * it: where joints between the two can go.
     */
    class Contact
    {
      public:
        std::size_t below = 0; // index of the parts
        std::size_t above = 0;
        double      area  = 0.0; // mm2
        /** @brief Whether joints may stick out of the part above rather than the one below (it may be too long for that). */
        bool mayPointDown = true;

        /**
         * @brief The material around each point, considering what is within
         * depthBelow under the cut and depthAbove over it (at most kMaxDepth):
         * walls, other cuts, and joints already there.
         */
        [[nodiscard]] ClearanceMap clearance(double depthBelow, double depthAbove) const;

        /**
         * @brief What it has to bear, if known: forces placed on the model.
         * Joints that would not are designed again, tougher.
         */
        std::optional<CutLoad> load;
        /**
         * @brief The weight of the smaller part, held by the other as the model
         * stands. Tells what joints are for, and how strong they should be for
         * the model to be handled, when no load is known.
         */
        CutLoad standing;

        /** @brief The middle of its area, on the cut. */
        [[nodiscard]] Vec2 center() const;

        /** @brief The ends of every row of cells: how far it goes, whichever way one looks. */
        [[nodiscard]] std::vector<Vec2> rim() const;

        /** @brief How far a point of the cut is from it, about; 0 inside. */
        [[nodiscard]] double distanceTo(const Vec2& p) const;

        /** @brief How deep clearance() can look, mm. */
        static constexpr double kMaxDepth = 40.0;

      private:
        // A piece of surface near the cut: seen from above, and its heights.
        struct Wall
        {
            std::array<Vec2, 3>   flat{};
            std::array<double, 3> heights{};
        };

        Grid              grid_;
        Marks             outside_;
        std::vector<Wall> walls_; // those over or under the grid
        Monitor           monitor_;

        friend class ContactFinder;
    };

    /**
     * @brief Finds the contacts of a cut.
     *
     * @param parts All the parts.
     * @param faces For each part, its cut faces.
     * @param taken For each part, boxes joints already use: kept clear of. Empty if there are none.
     */
    [[nodiscard]] std::vector<Contact> findContacts(std::span<const Mesh> parts, std::span<const CutFaces> faces, std::span<const std::vector<Box3>> taken,
                                                    const Plane& plane, std::int32_t cut, const Monitor& monitor = {});
} // namespace geometry::section
