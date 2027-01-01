#pragma once

#include "geometry/section/joint.hpp"

namespace geometry::section
{
    /**
     * @brief Pairs of disc magnets, one glued in each part: for models to be
     * taken apart again.
     *
     * - Of common sizes, from 5 x 2 to 12 x 3 mm.
     * - The one in the part below stands a little proud, and goes into the
     *   pocket of the other: the parts can't slip sideways, which magnets
     *   alone do little against.
     *
     * They hold far less than any other joint, and that is what their
     * strength says. The parts are as strong as with any: the material around
     * pockets is checked the same way.
     */
    class MagnetJoint final : public JointType
    {
      public:
        /** @brief Share of the contact's area the magnets should cover. */
        static constexpr double kCoverage = 0.05;
        /** @brief Most pairs on one contact. */
        static constexpr std::size_t kMaxCount = 6;

        [[nodiscard]] std::string_view   id() const noexcept override;
        [[nodiscard]] double             reach(const JointSettings& settings) const override;
        [[nodiscard]] JointRoom          room(double size, const JointSettings& settings) const override;
        [[nodiscard]] std::vector<Joint> design(const Contact& contact, const JointSettings& settings) const override;
    };
} // namespace geometry::section
