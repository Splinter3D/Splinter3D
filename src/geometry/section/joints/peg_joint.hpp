#pragma once

#include "geometry/section/joint.hpp"

namespace geometry::section
{
    /**
     * @brief Pegs and holes: cylinders standing on one part, going into holes
     * of the other.
     *
     * - At least two per contact where there is room, as far apart as the
     *   material allows, so the parts can't turn around one. Where only one
     *   fits, it is square with rounded corners, which can't turn either.
     * - As wide as the contact calls for (preferredJointSize()), and enough of
     *   them to cover kCoverage of it.
     * - The foot is widened by a small cone: a sharp corner there is where a
     *   printed peg snaps. The hole is widened the same way, which also
     *   leaves room for a first layer squashed by the bed.
     * - The tip is chamfered to find its hole. The hole ends the same way,
     *   so its ceiling prints without support when it faces the bed.
     */
    class PegJoint final : public JointType
    {
      public:
        /** @brief Share of the contact's area the pegs should cover. */
        static constexpr double kCoverage = 0.03;
        /** @brief Most pegs on one contact. */
        static constexpr std::size_t kMaxCount = 9;

        [[nodiscard]] std::string_view   id() const noexcept override;
        [[nodiscard]] double             reach(const JointSettings& settings) const override;
        [[nodiscard]] JointRoom          room(double size, const JointSettings& settings) const override;
        [[nodiscard]] std::vector<Joint> design(const Contact& contact, const JointSettings& settings) const override;
    };
} // namespace geometry::section
