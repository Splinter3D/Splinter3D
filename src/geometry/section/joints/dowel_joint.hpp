#pragma once

#include "geometry/section/joint.hpp"

namespace geometry::section
{
    /**
     * @brief Loose dowels: a hole in each part, and a pin going into both.
     *
     * - Pins are printed lying down, so their layers run along them: they are
     *   several times harder to snap than pegs, printed standing up.
     * - Nothing sticks out of the parts: each can lie on any of its cuts, and
     *   be as large as the printer allows.
     * - Diameters are those dowels are sold in, so wooden or metal ones fit too.
     * - At least two on a contact; where only one fits, it is square, and
     *   can't turn.
     */
    class DowelJoint final : public JointType
    {
      public:
        /** @brief Share of the contact's area the dowels should cover. */
        static constexpr double kCoverage = 0.03;
        /** @brief Most dowels on one contact. */
        static constexpr std::size_t kMaxCount = 9;

        [[nodiscard]] std::string_view   id() const noexcept override;
        [[nodiscard]] double             reach(const JointSettings& settings) const override;
        [[nodiscard]] JointRoom          room(double size, const JointSettings& settings) const override;
        [[nodiscard]] std::vector<Joint> design(const Contact& contact, const JointSettings& settings) const override;
    };
} // namespace geometry::section
