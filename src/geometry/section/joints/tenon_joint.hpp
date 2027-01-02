#pragma once

#include "geometry/section/joint.hpp"

namespace geometry::section
{
    /**
     * @brief Tenons and mortises: long keys with rounded corners, going
     * straight into a hole of the same shape.
     *
     * - Two and a half times as long as wide, laid the way the material runs:
     *   where a contact is long and thin, they hold several times what the
     *   pegs that fit there would.
     * - One is enough to keep the parts from turning. More, up to kMaxCount,
     *   cover kCoverage of a large contact.
     * - Foot, tip and hole are shaped as those of pegs, for the same reasons.
     */
    class TenonJoint final : public JointType
    {
      public:
        /** @brief Share of the contact's area the tenons should cover. */
        static constexpr double kCoverage = 0.1;
        /** @brief Most tenons on one contact. */
        static constexpr std::size_t kMaxCount = 6;

        [[nodiscard]] std::string_view   id() const noexcept override;
        [[nodiscard]] double             reach(const JointSettings& settings) const override;
        [[nodiscard]] JointRoom          room(double size, const JointSettings& settings) const override;
        [[nodiscard]] std::vector<Joint> design(const Contact& contact, const JointSettings& settings) const override;
    };
} // namespace geometry::section
