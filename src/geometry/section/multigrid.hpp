#pragma once

#include "geometry/section/cube_element.hpp"
#include "geometry/section/cube_grid.hpp"
#include "geometry/section/math.hpp"
#include "geometry/section/monitor.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace geometry::section
{
    /** @brief What the cubes of a grid do when their corners move: each has one of these matrices, and some are held by springs. */
    struct CubeSystem
    {
        std::span<const CubeElement::Matrix>  matrices;
        std::span<const std::uint32_t>        matrixOf; // per cube
        std::span<const CubeElement::Springs> springs;
        std::span<const std::uint32_t>        springOf; // per cube, or CubeGrid::kNone; empty: nothing is held
    };

    /**
     * @brief A guess at how the corners of cubes move under forces, good
     * enough for a few dozen of them to lead to the answer, however many cubes
     * there are (a multigrid cycle).
     *
     * What changes from one cube to the next is soon found by looking at each
     * node on its own. What goes through the whole solid is found on a grid
     * twice as coarse, which looks at yet a coarser one, and so on until there
     * are few enough nodes to solve it whole.
     */
    class Multigrid
    {
      public:
        /** @brief Both must outlive it. */
        Multigrid(const CubeGrid& grid, const CubeSystem& system, const Monitor& monitor);

        /** @brief The forces that hold nodes where they moved. */
        void apply(const std::vector<Vec3>& moved, std::vector<Vec3>& forces) const;

        /** @brief How nodes move under forces, more or less. */
        void guess(const std::vector<Vec3>& forces, std::vector<Vec3>& moved) const;

      private:
        // In single precision: it only has to be a guess.
        struct Light
        {
            float x = 0.0F;
            float y = 0.0F;
            float z = 0.0F;
        };

        using Lights = std::vector<Light>;
        using Block  = std::array<float, 9>;

        struct Level
        {
            const CubeGrid*                            grid = nullptr;
            CubeSystem                                 system;
            CubeGrid                                   ownGrid; // but for the finest
            std::vector<CubeElement::Matrix>           ownMatrices;
            std::vector<std::uint32_t>                 ownMatrixOf;
            std::vector<Block>                         own;             // per node: how it moves under a force, if no other does
            std::vector<std::array<std::uint32_t, 8>>  parents;         // per node: those of the coarser grid it moves with, an eighth each
            std::vector<std::array<std::uint32_t, 27>> children;        // per node: those of the finer grid around it, or kNone
            float                                      stiffest = 1.0F; // the most a node gives back of its own force
        };

        // What a cycle needs on each grid.
        struct Work
        {
            Lights force;
            Lights moved;
            Lights left; // of the force
            Lights step;
            Lights pushed;
        };

        void                addLevels(const CubeGrid& grid, const CubeSystem& system);
        static void         connect(Level& fine, Level& coarse);
        void                coarsen(const Level& fine, Level& coarse) const;
        void                findOwn(Level& level) const;
        [[nodiscard]] float stiffestOf(const Level& level) const;
        void                solveCoarsest(Work& work) const;
        void                factorCoarsest();
        void                cycle() const;
        // What is left of the force, to a coarser grid; then how that one moves, back.
        void passDown(const Level& coarse, const Work& fine, Work& work) const;
        void passUp(const Level& fine, const Work& coarse, Work& work) const;
        // Out of what is left of the force, what moving took.
        void takePushed(Work& work) const;
        // Looks at each node on its own, a few times: first from nowhere, then from where they are.
        void smooth(const Level& level, Work& work, bool isFirst) const;
        void applyLight(const Level& level, const Lights& moved, Lights& forces) const;
        template <typename Body>
        void forNodes(std::size_t count, const Body& body) const;

        const Monitor*            monitor_;
        std::vector<Level>        levels_;   // finest first
        mutable std::vector<Work> work_;     // one each
        std::vector<double>       coarsest_; // Cholesky's decomposition of the last one's equations
        std::size_t               size_ = 0; // of these
    };
} // namespace geometry::section
