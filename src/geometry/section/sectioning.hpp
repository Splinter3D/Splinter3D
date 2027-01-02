#pragma once

#include "geometry/section/build_volume.hpp"
#include "geometry/section/cut.hpp"
#include "geometry/section/error.hpp"
#include "geometry/section/joint.hpp"
#include "geometry/section/layout.hpp"
#include "geometry/section/mesh.hpp"
#include "geometry/section/monitor.hpp"
#include "geometry/section/orientation.hpp"
#include "geometry/section/placement.hpp"
#include "geometry/section/strain.hpp"
#include "geometry/section/strength.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

/**
 * @file sectioning.hpp
 * @brief Splitting a model into parts a printer can print, assembled with
 * joints. docs/SECTIONING.md explains the whole process.
 */

namespace geometry::section
{
    struct SectionSettings
    {
        BuildVolume      volume{};
        double           margin = 2.0;                  // mm kept clear along the edges and top of the build volume
        const JointType* joint  = jointTypes().front(); // null: flat cuts, to glue
        JointSettings    joints{};
        bool             orient        = true; // turn each part to need the least support; else print it as it stands in the model if it fits
        double           overhangAngle = 45.0; // degrees from vertical, see OrientationSettings
        double           gap           = 5.0;  // mm between parts on a plate
        Loads            loads{};              // what the assembled model bears: cuts and joints are chosen for it. Empty: only to be handled
        /** @brief The one cut to make, chosen by hand, instead of those it takes to fit the volume: parts may then be too large for it. */
        std::optional<Plane> plane       = std::nullopt;
        std::size_t          strainCells = StressField::kCells; // how finely the strain those loads cause is worked out
    };

    /** @brief How many joints of one type there are. */
    struct JointCount
    {
        std::string_view type; // JointType::id()
        std::size_t      count = 0;

        friend bool operator==(const JointCount&, const JointCount&) = default;
    };

    struct SectionPart
    {
        Mesh        mesh;      // turned as in the model, the middle of its bounding box at the origin
        Placement   assembled; // where it is in the model
        Placement   printed;   // on its plate, whose middle is the origin, lying on z = 0
        std::size_t plate  = 0;
        double      volume = 0.0; // mm3
        Vec3        size;         // as printed
        PrintCost   cost;
    };

    /** @brief How two parts hold together. */
    struct Connection
    {
        std::size_t             below  = 0; // index of the parts
        std::size_t             above  = 0;
        std::size_t             cut    = 0;   // the last one is assembled first
        double                  area   = 0.0; // mm2 where they touch
        std::size_t             joints = 0;
        std::vector<JointCount> types;           // of those: one type, unless it was chosen automatically
        double                  jointSize = 0.0; // mm, of the widest
        double                  strength  = 0.0; // mm2, see Joint::strength
        Vec3                    apart;           // unit vector: the way the part above is lifted off the other, as the model stands
        Vec3                    slide;           // how it then moves to lock, once back down, mm; null if it does not (see Joint::slide)
        std::vector<Vec3>       at;              // where the joints are, in the model; without any, where the parts touch
        Placement               plane{};         // from the axes of the cut to the model's
        std::vector<Seam>       seams;           // what it takes to tell how strained the joints are (see strainOf()): in the order of `at`
        // With loads only:
        Vec3   load;               // N: what the part above does to the other
        double safety = kInfinity; // how many times the loads its weakest joint would hold; infinite if it bears nothing

        static constexpr double kInfinity = std::numeric_limits<double>::infinity();
    };

    /** @brief A dowel, or a pair of magnets, between two parts. */
    struct LooseItem
    {
        LoosePiece  piece;
        std::size_t below = 0; // index of the parts
        std::size_t above = 0;
        std::size_t cut   = 0;
        Placement   assembled; // of meshOf(piece), in the model; of a pair of magnets, the middle
        // Dowels only: they are printed with the parts, lying down.
        Placement   printed;
        std::size_t plate = 0;
    };

    /**
     * @brief The part each of these points of the model's surface is on, or
     * the nearest to it: loads go there once the model is split.
     *
     * @param points As the model was given.
     */
    [[nodiscard]] std::vector<std::size_t> partsAt(std::span<const SectionPart> parts, std::span<const Vec3> points, const Monitor& monitor = {});

    /** @brief Something the user should know before printing. */
    enum class IssueKind : std::uint8_t
    {
        OpenSurface, // the model is not a closed surface: parts may need repairs in the slicer
        NoJoint,     // two parts only touch where the material is too thin for a joint, and no other holds them together: glue
        SmallPart,   // easily lost or broken
        WeakJoint,   // the joints between two parts would not hold the loads as many times over as asked (JointSettings::safety)
        Overloaded,  // nor would the model itself, in one piece
        LooseLoad,   // some of the model is not connected to what holds it: loads on it are not counted right
        UnsureLoad,  // it is too thin, or held by too little, for what goes through it to be worked out well
        TooLarge,    // does not fit the printer: only after a cut along a plane chosen by hand
    };

    struct Issue
    {
        IssueKind   kind  = IssueKind::OpenSurface;
        std::size_t part  = 0; // SmallPart, NoJoint, WeakJoint, TooLarge
        std::size_t other = 0; // NoJoint, WeakJoint
    };

    struct SectionResult
    {
        std::vector<SectionPart>      parts; // one, the whole model, if it fits
        std::vector<Connection>       connections;
        std::vector<LooseItem>        loose; // for joints made of a piece of their own
        std::vector<Issue>            issues;
        std::size_t                   cuts   = 0;
        std::size_t                   plates = 0;
        std::shared_ptr<const Strain> strain; // null without loads
    };

    /**
     * @brief Splits a model into parts that fit a printer, gives them joints
     * and chooses how to print each.
     *
     * 1. If it has loads to bear, StressField tells how strained it is.
     * 2. planCuts() cuts it until every part fits, avoiding places that would
     *    leave weak parts, or joints where strain is high. With a plane chosen
     *    by hand, cutAcross() makes that one cut.
     * 3. The joint type designs joints wherever two parts touch, all cuts being
     *    known: no later cut goes through a joint. They are made tougher where
     *    loads ask for it (designJoints()).
     * 4. bestOrientation() turns each part, and arrangeOnPlates() lays them out.
     *
     * @throws SectionError if it can't be done, Cancelled if the monitor says so.
     */
    [[nodiscard]] SectionResult sectionMesh(Mesh mesh, const SectionSettings& settings, const Monitor& monitor = {});
} // namespace geometry::section
