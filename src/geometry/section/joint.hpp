#pragma once

#include "geometry/section/contact.hpp"
#include "geometry/section/cut.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace geometry::section
{
    /** @brief What the user (or the printer) decides about joints. Lengths in mm. */
    struct JointSettings
    {
        double clearance = 0.2;  // gap between the two halves of a joint, on each side
        double minWall   = 1.6;  // thinnest wall left around a joint: four lines of a 0.4 mm nozzle
        double minSize   = 3.0;  // smallest joint worth printing
        double maxSize   = 12.0; // largest

        Material material{};          // what the parts are printed in
        double   safety        = 3.0; // how many times the load placed on them joints must hold
        double   reinforcement = 1.0; // how much more of a contact than usual joints may take: set where they have to be tougher
    };

    /** @brief The solid material a joint needs around its centre. */
    struct JointRoom
    {
        double radius     = 0.0; // across the cut
        double depthRoot  = 0.0; // in the part it stands on
        double depthOther = 0.0; // in the part it goes into
    };

    /** @brief A piece that belongs to neither part, and goes into a hole of each. */
    struct LoosePiece
    {
        enum class Kind : std::uint8_t
        {
            Dowel,  // printed along with the parts, lying down
            Magnet, // bought; two for each joint, one in each part
        };

        Kind   kind     = Kind::Dowel;
        double diameter = 0.0;   // mm; of the circle around it
        double length   = 0.0;   // mm
        bool   square   = false; // a dowel that can't turn

        friend bool operator==(const LoosePiece&, const LoosePiece&) = default;
    };

    /**
     * @brief A joint, ready to be built: what is added to one part, and what
     * is taken out of the other to receive it.
     *
     * Both solids are given standing on the cut and going up, into the part
     * above. pointsDown turns them over: the plug then belongs to the part
     * above.
     *
     * A plug that goes down instead is a hole as well: both parts have one, for
     * a loose piece.
     */
    struct Joint
    {
        std::string_view type;               // JointType::id(), filled in by designJoints(): the type that made it, if chosen automatically
        Vec2             position;           // on the cut (see Plane::basis())
        double           size     = 0.0;     // mm across
        double           length   = 0.0;     // how far the plug sticks out
        double           strength = 0.0;     // area that must break for the joint to, mm2
        JointRoom        room;               // the material it relies on: nothing else may use it
        bool             pointsDown = false; // the plug is on the part above
        Loft             plug;
        Loft             socket;
        /**
         * @brief How the part above moves along the cut to lock, after going
         * straight down on the one below; null if there is nothing more to do.
         * The same for all the joints of a cut: see JointType::designTogether().
         */
        Vec2                      slide;
        std::optional<LoosePiece> loose;
    };

    /**
     * @brief A way to assemble two parts.
     *
     * The only thing the rest of sectioning knows about joints: add one by
     * implementing this class and listing it in jointTypes(). Everything
     * around it (where parts touch, how much material there is, sewing
     * shapes to the parts, telling weak contacts) is the same for all. See
     * docs/SECTIONING.md for a walkthrough.
     */
    class JointType
    {
      public:
        JointType()          = default;
        virtual ~JointType() = default;

        JointType(const JointType&)            = delete;
        JointType& operator=(const JointType&) = delete;
        JointType(JointType&&)                 = delete;
        JointType& operator=(JointType&&)      = delete;

        /** @brief Its name in scripts and settings, e.g. "pegs". */
        [[nodiscard]] virtual std::string_view id() const noexcept = 0;

        /** @brief The furthest its plug may stick out of a part: parts are cut that much shorter to fit the printer. */
        [[nodiscard]] virtual double reach(const JointSettings& settings) const = 0;

        /**
         * @brief The room a joint of that size needs. The planner looks for
         * cuts that have some, before any joint is designed.
         */
        [[nodiscard]] virtual JointRoom room(double size, const JointSettings& settings) const = 0;

        /**
         * @brief The joints to put on a contact; none if it has no room for
         * them. Each must stay within what Contact::clearance() allows, and
         * they must not overlap.
         */
        [[nodiscard]] virtual std::vector<Joint> design(const Contact& contact, const JointSettings& settings) const = 0;

        /**
         * @brief The joints of every contact of one cut, which are all put
         * together in one move. By default each contact is designed on its
         * own: that will do for joints that go straight in. Those that slide
         * must agree on which way and how far.
         */
        [[nodiscard]] virtual std::vector<std::vector<Joint>> designTogether(std::span<const Contact> contacts, const JointSettings& settings,
                                                                             const Monitor& monitor) const;
    };

    /** @brief Every joint type offered, the default one first. */
    [[nodiscard]] std::span<const JointType* const> jointTypes();

    /** @brief The joint type of that name; null if there is none. */
    [[nodiscard]] const JointType* findJointType(std::string_view id);

    /** @brief The size a joint should have on a contact of that area: in proportion, within the settings' limits. */
    [[nodiscard]] double preferredJointSize(double area, const JointSettings& settings);

    /**
     * @brief A square with rounded corners, centred, counter-clockwise.
     * corner == half gives a circle. The number of points only depends on
     * `segments`, so two of them can be joined as rings of a Loft.
     */
    [[nodiscard]] std::vector<Vec2> roundedSquare(const Vec2& center, double half, double corner, int segments = 36);

    /** @brief The same for a rectangle, `along` being the unit vector it is halfLength long on each side of its centre. */
    [[nodiscard]] std::vector<Vec2> roundedRectangle(const Vec2& center, const Vec2& along, double halfLength, double halfWidth, double corner,
                                                     int segments = 36);

    /**
     * @brief A loose piece, centred, its length along Z. Flat on the side
     * facing -Y, to be printed lying on it.
     */
    [[nodiscard]] Mesh meshOf(const LoosePiece& piece);

    /** @brief What a joint adds to, or takes out of, the part on that side: see addLofts(). */
    [[nodiscard]] Loft loftOn(const Joint& joint, Side side);

    /** @brief The boxes a joint uses up in the parts below and above, walls around it included. */
    struct JointBoxes
    {
        Box3 below;
        Box3 above;
    };

    [[nodiscard]] JointBoxes boxesOf(const Joint& joint, const Plane& plane);
} // namespace geometry::section
