#pragma once

#include "geometry/section/joint.hpp"

namespace geometry::section
{
    /**
     * @brief Sliding dovetails: tongues wider at their end than at their foot,
     * locked in a slot. The part above goes down on the other a little
     * aside, then slides into place: it can't be pulled off any more.
     *
     * - The slot starts with a pocket as wide as the end of the tongue, where
     *   it goes in. All of it stays within the contact: nothing shows once the
     *   parts are together, and sliding ends where they are aligned.
     * - The slot gets slightly tighter as the tongue slides in, which takes up
     *   the clearance it needs to enter.
     * - All the parts across a cut slide in one move, so its dovetails all have
     *   the same size and direction: designTogether() picks those that hold
     *   the most.
     *
     * They need about twice the room of a tenon.
     */
    class DovetailJoint final : public JointType
    {
      public:
        /** @brief Share of the contact's area the tongues should cover. */
        static constexpr double kCoverage = 0.1;
        /** @brief Most dovetails on one contact. */
        static constexpr std::size_t kMaxCount = 4;

        [[nodiscard]] std::string_view                id() const noexcept override;
        [[nodiscard]] double                          reach(const JointSettings& settings) const override;
        [[nodiscard]] JointRoom                       room(double size, const JointSettings& settings) const override;
        [[nodiscard]] std::vector<Joint>              design(const Contact& contact, const JointSettings& settings) const override;
        [[nodiscard]] std::vector<std::vector<Joint>> designTogether(std::span<const Contact> contacts, const JointSettings& settings,
                                                                     const Monitor& monitor) const override;
    };
} // namespace geometry::section
