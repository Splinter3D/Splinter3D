#pragma once

#include "geometry/section/cube_element.hpp"
#include "geometry/section/cube_grid.hpp"
#include "geometry/section/loads.hpp"
#include "geometry/section/mesh.hpp"
#include "geometry/section/monitor.hpp"
#include "geometry/section/voxels.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <vector>

namespace geometry::section
{
    /** @brief What one part does to another where they touch. */
    struct PartLoad
    {
        std::size_t        part  = 0;
        std::size_t        other = 0; // greater than part
        std::vector<Force> on;        // what `other` does to `part`, point by point
    };

    /**
     * @brief How strained a solid is under loads: finite elements on a grid of
     * cubes.
     *
     * The model is taken as one piece, of one material that gives the same way
     * in every direction and springs back (linear elasticity). What is sparse
     * inside (see Core) is taken as a softer and lighter one, as it is on the
     * whole: stiffer one way than another. Its lines bear what the energy it
     * stores tells. Each cube is an element of eight nodes, worked out on what
     * is solid of it only (see CubeElement): slopes, curves and thin walls are
     * as stiff as they should, whatever way the grid cuts them. The
     * displacements are found by conjugate gradients, helped by coarser and
     * coarser grids (see Multigrid).
     *
     * A model that nothing holds stands on all of its base, even one that is
     * not quite flat, as those of scanned models are.
     *
     * Forces between parts come from the balance of their cubes, not from
     * stresses: they add up exactly to the loads, however coarse the grid.
     * Stresses are those the grid can see: rounded where the shape changes
     * faster than it.
     */
    class StressField
    {
      public:
        /** @brief About how many cubes the solid is made of. */
        static constexpr std::size_t kCells = 160'000;

        /** @throws Cancelled if the monitor says so. */
        StressField(const Mesh& mesh, const Loads& loads, const Material& material, const Monitor& monitor = {}, std::size_t cells = kCells);

        /**
         * @brief The stress around a point, MPa (von Mises: what makes a
         * material yield, whatever its direction); 0 away from the solid. Next
         * to a load, or to what holds the solid, it depends on how that is
         * applied, which is not known: there, it is that of the surroundings.
         */
        [[nodiscard]] double at(const Vec3& p) const;

        /** @brief The stress around a point, or nearly the highest that is within about a cube of it: for what is only strained in a corner to show. */
        [[nodiscard]] double around(const Vec3& p) const;

        /** @brief The highest stress in the solid, and where: not next to loads and what holds it, where it depends on how they are applied. */
        [[nodiscard]] double worst() const noexcept
        {
            return worst_;
        }

        [[nodiscard]] const Vec3& worstAt() const noexcept
        {
            return worstAt_;
        }

        /** @brief The highest stress on a section perpendicular to an axis, within a box. */
        [[nodiscard]] double worstAcross(std::size_t axis, double offset, const Box3& within) const;

        /** @brief How far the solid moves there, mm. */
        [[nodiscard]] Vec3 displacementAt(const Vec3& p) const;

        /** @brief Whether some of the model is not connected to what holds it: it was left out, and the loads on it moved to the closest point left. */
        [[nodiscard]] bool isLoose() const noexcept
        {
            return loose_;
        }

        /**
         * @brief Whether the numbers can be relied on. Not for what is so thin,
         * or held by so little, that no balance was found in the steps allowed,
         * or that it would move by a good part of its size before it breaks.
         */
        [[nodiscard]] bool isSure() const noexcept
        {
            return sure_;
        }

        /**
         * @brief What parts do to each other. The parts must make up the solid,
         * but for the gaps and holes of their joints, which count as theirs.
         * Empty for those that only touch through less than a cube.
         */
        [[nodiscard]] std::vector<PartLoad> between(std::span<const Mesh> parts, const Monitor& monitor = {}) const;

        /** @brief Side of a cube, mm. */
        [[nodiscard]] double cell() const noexcept
        {
            return voxels_.cell;
        }

        /** @brief Steps the solver took; for tests and logs. */
        [[nodiscard]] std::size_t steps() const noexcept
        {
            return steps_;
        }

      private:
        static constexpr std::uint32_t kNone = CubeGrid::kNone;

        // A third of a cube, along each axis.
        struct Piece
        {
            std::uint32_t cube  = 0;
            std::size_t   third = 0;
        };

        class Border;

        // Keeps the cubes a held one is reached from.
        void build(const Mesh& mesh, const Loads& loads, const Core& core, const Monitor& monitor);
        // Works out how much of each cube is solid walls.
        void hollow(const Core& core, const Vec3& down, const Monitor& monitor);
        // The share of a third that is no further than `thickness` from where the solid ends that way.
        [[nodiscard]] double shareWithin(double thickness, const Vec3& third, const Vec3& way, double full) const;
        // How full the third around a point is.
        [[nodiscard]] float fullAt(const Vec3& p) const;
        // Works out how stiff cubes are.
        void cutCubes(const Monitor& monitor);
        // What a cube is made of.
        [[nodiscard]] CubeElement::Content contentOf(std::size_t cube) const;
        // In each third of a cube, which eighths are full: on the side where there is more around. `full` tells how full thirds are.
        template <typename Full>
        [[nodiscard]] std::array<CubeElement::Eighths, CubeElement::kThirds> eighthsOf(std::size_t cube, const Full& full) const;
        // Holds what can't move.
        void hold(const Loads& loads);
        // The pieces of solid the model stands on.
        [[nodiscard]] std::vector<Piece> base(const Vec3& down) const;
        // Per cube, whether it is connected to a held one.
        [[nodiscard]] std::vector<char> reachedFromHeld() const;
        void                            solve(const Loads& loads, const Material& material, const Monitor& monitor);
        // What the loads do to each node; tells which nodes they touch.
        [[nodiscard]] std::vector<Vec3> forcesOf(const Loads& loads, const Material& material);
        void                            recover(const Material& material, const Monitor& monitor);
        // Whether a model of that size moves more than can be worked out.
        [[nodiscard]] bool movesTooFar(double size, const Material& material) const;
        // Gives nodes near loads, and near what holds the solid, the stresses around: theirs depend on how these are applied.
        void smoothTouched();
        // Adds the nodes around to those touched, that many times, and lists them all.
        std::vector<std::uint32_t> widenTouched(int rings);
        // The mean stress of the nodes around one that are known; none if none is.
        [[nodiscard]] std::optional<Tensor> stressAround(std::uint32_t node, const std::vector<char>& known) const;
        void                                findHighest(const Monitor& monitor);
        void                                forNeighbours(std::size_t node, const std::function<void(std::uint32_t)>& body) const;

        // Calls body(p) with points all over what is solid of a cube, up to its sides.
        template <typename Body>
        void forSolidPoints(std::size_t cube, const Body& body) const;

        [[nodiscard]] Vec3               positionOf(std::size_t node) const;
        [[nodiscard]] Vec3               positionOf(const Piece& piece) const;
        [[nodiscard]] Piece              nearestPiece(const Vec3& p) const;
        [[nodiscard]] std::vector<Piece> patchAround(const Vec3& p) const; // a point would be dented
        // The value of something known at nodes, between them.
        template <typename Value>
        [[nodiscard]] Value interpolated(const std::vector<Value>& values, const Vec3& p) const;
        // The mean of the nodes of a cube, and of those up to `reach` further, for a point at `share` of it; none if there are none.
        template <typename Value>
        [[nodiscard]] std::optional<Value> meanAround(const std::vector<Value>& values, const Voxels::Cell& cube, const Vec3& share, std::int32_t reach) const;

        CubeElement                               element_;
        Voxels                                    voxels_;
        CubeGrid                                  grid_;            // of the cubes kept
        double                                    grain_     = 0.0; // mm: what loads are spread over, and stresses told apart from them by; the same however fine the grid
        double                                    stiffness_ = 0.0; // of a cube, N/mm for unit displacements of the reference element
        double                                    plastic_   = 1.0; // the share of the inside that is
        std::vector<CubeElement::Fill>            thirds_;          // how full each cube is, third by third
        std::vector<CubeElement::Fill>            solid_;           // how much of them is walls; the rest is the inside
        std::vector<CubeElement::Matrix>          matrices_;
        std::vector<std::uint32_t>                matrixOf_; // the place of each cube in these
        std::vector<CubeElement::Springs>         springs_;  // that hold some
        std::vector<std::uint32_t>                springOf_; // the place of each cube in these, or kNone
        std::vector<std::array<std::uint32_t, 8>> around_;   // per node, the cubes it is a corner of, by which corner; or kNone
        std::vector<char>                         touched_;  // per node: whether a load, or what holds the solid, is there or near
        std::vector<Vec3>                         moved_;    // per node, mm
        std::vector<Tensor>                       stress_;   // per node, MPa
        std::vector<double>                       most_;     // per cube: the highest in it,
        std::vector<Vec3>                         where_;    // and where
        double                                    worst_ = 0.0;
        Vec3                                      worstAt_;
        std::size_t                               steps_ = 0;
        bool                                      loose_ = false;
        bool                                      sure_  = true;
    };
} // namespace geometry::section
