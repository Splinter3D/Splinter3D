#pragma once

#include "geometry/section/build_volume.hpp"
#include "geometry/section/cut.hpp"
#include "geometry/section/joint.hpp"
#include "geometry/section/mesh.hpp"
#include "geometry/section/monitor.hpp"

#include <array>
#include <cstddef>
#include <functional>
#include <vector>

namespace geometry::section
{
    struct PlanSettings
    {
        BuildVolume      volume;          // what each part must fit in
        const JointType* joint = nullptr; // null: parts are only glued
        JointSettings    joints;
        double           minThickness = 10.0; // no cut closer than this to an end of a part, mm
        std::size_t      maxParts     = 500;  // more is a mistake (the wrong unit, or printer)
        /**
         * What a cut perpendicular to an axis would ask of its joints, for a
         * part within that box: from 0, nothing, to 1, all they can bear, or more.
         * Empty if the model bears nothing known.
         */
        std::function<double(std::size_t axis, double offset, const Box3& within)> strain = nullptr;
    };

    /** @brief A part, before it gets its joints. */
    struct PlannedPart
    {
        Mesh                mesh;
        std::array<bool, 3> plugs{}; // along +X, +Y, +Z: whether it ends with a cut there, from which joints may stick out
        Box3                box;     // of the mesh
    };

    struct Plan
    {
        std::vector<PlannedPart> parts;
        std::vector<Plane>       cuts;          // Triangle::cut is an index in it. Joining the parts of the last one first undoes them all.
        bool                     closed = true; // false if a cut went through a gap in the surface
    };

    /** @brief The size of a planned part once the joints it may get stick out of it. */
    [[nodiscard]] Vec3 sizeWithJoints(const Box3& box, const std::array<bool, 3>& plugs, double reach);

    /**
     * @brief What makes a place to cut good or bad. Each term goes from 0 (no
     * concern) to about 1; cost() weighs them, lower being better.
     */
    struct CutScore
    {
        double extraParts = 0.0; // parts it makes, on top of what could not be avoided
        double noRoom     = 0.0; // share of the section with too little material for joints
        double thin       = 0.0; // share of the section with little material over or under it
        double neck       = 0.0; // how much narrower the section is than the part is on average
        double unbalanced = 0.0; // how far it is from cutting in equal lengths
        double pieces     = 0.0; // separate areas in the section, after the first
        double fragments  = 0.0; // tiny parts it makes
        double standing   = 0.0; // how flat the parts it makes are that would have to be printed standing up
        double strain     = 0.0; // how much more of it than the least strained cut that leads to as many parts; up to 1

        [[nodiscard]] double cost() const noexcept;
    };

    /**
     * @brief Scores a cut perpendicular to an axis, all but `extraParts`,
     * `unbalanced`, `fragments`, `standing` and `strain`.
     */
    [[nodiscard]] CutScore scoreSection(const Mesh& mesh, std::size_t axis, double offset, const PlanSettings& settings);

    /**
     * @brief Cuts a mesh into parts that each fit the build volume, along
     * planes perpendicular to X, Y or Z.
     *
     * Parts too large are cut in two again and again. For each, a few dozen
     * places along each axis are scored (CutScore), the best cut for real, and
     * what falls apart separated. Cuts being nested, the parts can always be
     * assembled: at each cut, everything under it is joined to everything
     * above it with one straight move.
     *
     * Follows Luo, Baran, Rusinkiewicz and Matusik, "Chopper: Partitioning
     * Models into 3D-Printable Parts" (SIGGRAPH Asia 2012): the same cut tree
     * and concerns (few parts, room for connectors, no fragile piece), chosen
     * one cut at a time instead of by beam search.
     *
     * @throws SectionError if it would take more than settings.maxParts parts,
     * or the volume is too small to cut for; Cancelled if the monitor says so.
     */
    [[nodiscard]] Plan planCuts(Mesh mesh, const PlanSettings& settings, const Monitor& monitor = {});

    /**
     * @brief Cuts a mesh in two along one plane perpendicular to an axis,
     * chosen by hand: whatever the size of the parts, and however thin. Each
     * side is as many parts as it falls into.
     *
     * The plane moves by a few hundredths of a millimeter if it goes right
     * through vertices or along a face, to the side where it cuts less. What
     * that leaves of a face is dropped.
     *
     * @throws SectionError (CutMisses) if nothing is left on one side.
     */
    [[nodiscard]] Plan cutAcross(Mesh mesh, std::size_t axis, double offset, const Monitor& monitor = {});

    /**
     * @brief The rotation after which a mesh takes the fewest parts: none, or
     * the one aligning it with its principal axes if it lies askew.
     */
    [[nodiscard]] Rotation planningFrame(const Mesh& mesh, const PlanSettings& settings, const Monitor& monitor = {});
} // namespace geometry::section
