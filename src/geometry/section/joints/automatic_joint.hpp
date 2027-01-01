#pragma once

#include "geometry/section/joint.hpp"

namespace geometry::section
{
    /**
     * @brief Picks a joint type for each contact, from what it has to do.
     *
     * Every type is designed, and the first of these that is strong enough is
     * taken; if none is, the one that comes closest:
     *
     * - where parts are pressed together, or only slide on each other: pegs,
     *   the quickest to print and put together, then tenons, then dowels;
     * - where they are pulled apart, or bent open: dovetails, which lock, then
     *   tenons, which have more sides to glue, then dowels, then pegs.
     *
     * What a contact has to do is the load it is known to bear (Contact::load).
     * Without one, it is the weight of the smaller part, kHandling times over:
     * a model is picked up, turned and knocked.
     *
     * Parts across a cut slide as one, so a cut has dovetails everywhere or
     * nowhere: they are taken if most of its area is pulled apart and nothing
     * is held less for it. Magnets are never picked: they are weak, and to be
     * bought.
     */
    class AutomaticJoint final : public JointType
    {
      public:
        /** @brief How many times its weight a part should stand being pulled by. */
        static constexpr double kHandling = 20.0;

        /** @param dovetails The type that slides; the others must go straight in. */
        AutomaticJoint(const JointType& pegs, const JointType& tenons, const JointType& dovetails, const JointType& dowels) noexcept;

        [[nodiscard]] std::string_view                id() const noexcept override;
        [[nodiscard]] double                          reach(const JointSettings& settings) const override;
        [[nodiscard]] JointRoom                       room(double size, const JointSettings& settings) const override;
        [[nodiscard]] std::vector<Joint>              design(const Contact& contact, const JointSettings& settings) const override;
        [[nodiscard]] std::vector<std::vector<Joint>> designTogether(std::span<const Contact> contacts, const JointSettings& settings,
                                                                     const Monitor& monitor) const override;

      private:
        const JointType& pegs_;
        const JointType& tenons_;
        const JointType& dovetails_;
        const JointType& dowels_;
    };
} // namespace geometry::section
