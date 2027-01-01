#include "geometry/section/joints/automatic_joint.hpp"

#include "geometry/section/strength.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace geometry::section
{
    namespace
    {
        // The load a contact is to be designed for.
        CutLoad demandOn(const Contact& contact)
        {
            if (contact.load)
                return *contact.load;
            constexpr double kTimes = AutomaticJoint::kHandling;
            const CutLoad&   weight = contact.standing;
            return {weight.pull * kTimes, weight.shear * kTimes, weight.bend * kTimes, weight.twist * kTimes};
        }

        // What one type gives on one contact.
        struct Offer
        {
            std::vector<Joint> joints;
            JointStress        stress;

            [[nodiscard]] bool isStrong(const JointSettings& settings) const
            {
                return !joints.empty() && stress.safety() >= settings.safety;
            }

            // More to pull on than to cut through.
            [[nodiscard]] bool isPulled() const
            {
                return !joints.empty() && stress.pull > 0.5 * stress.total;
            }
        };
    } // namespace

    AutomaticJoint::AutomaticJoint(const JointType& pegs, const JointType& tenons, const JointType& dovetails, const JointType& dowels) noexcept
        : pegs_(pegs)
        , tenons_(tenons)
        , dovetails_(dovetails)
        , dowels_(dowels)
    { }

    std::string_view AutomaticJoint::id() const noexcept
    {
        return "auto";
    }

    double AutomaticJoint::reach(const JointSettings& settings) const
    {
        return std::max({pegs_.reach(settings), tenons_.reach(settings), dovetails_.reach(settings), dowels_.reach(settings)});
    }

    JointRoom AutomaticJoint::room(double size, const JointSettings& settings) const
    {
        // Where one type has room, there will be a joint.
        const std::array rooms{pegs_.room(size, settings), tenons_.room(size, settings), dowels_.room(size, settings)};
        return *std::ranges::min_element(rooms, {}, &JointRoom::radius);
    }

    std::vector<Joint> AutomaticJoint::design(const Contact& contact, const JointSettings& settings) const
    {
        return designTogether({&contact, 1}, settings, {}).front();
    }

    std::vector<std::vector<Joint>> AutomaticJoint::designTogether(std::span<const Contact> contacts, const JointSettings& settings,
                                                                   const Monitor& monitor) const
    {
        const auto offerOf = [&](const JointType& type, std::vector<Joint> joints, const Contact& contact) {
            for (auto& joint : joints)
                joint.type = type.id();
            Offer offer{std::move(joints), {}};
            offer.stress = stressOf(offer.joints, contact, demandOn(contact), settings.material);
            return offer;
        };

        constexpr std::size_t                         kStraight = 3; // types that go straight in
        const std::array<const JointType*, kStraight> straight{&pegs_, &tenons_, &dowels_};
        constexpr std::array<std::size_t, kStraight>  kPressed{0, 1, 2}; // the order they are preferred in
        constexpr std::array<std::size_t, kStraight>  kPulled{1, 2, 0};

        std::vector<Offer>                        best(contacts.size());
        std::vector<std::array<Offer, kStraight>> offers(contacts.size());
        monitor.forEach(contacts.size() * kStraight, [&](std::size_t i) {
            const std::size_t c      = i / kStraight;
            const JointType&  type   = *straight[i % kStraight];
            offers[c][i % kStraight] = offerOf(type, type.design(contacts[c], settings), contacts[c]);
        });
        double pulled = 0.0; // mm2 of the cut
        double held   = 0.0;
        for (std::size_t c = 0; c < contacts.size(); ++c)
        {
            auto&       some     = offers[c];
            const bool  isPulled = std::ranges::any_of(some, &Offer::isPulled);
            const auto& order    = isPulled ? kPulled : kPressed;
            auto        picked   = std::ranges::find_if(order, [&](std::size_t type) { return some[type].isStrong(settings); });
            if (picked == order.end()) // the strongest, then; the first of those as strong
                picked = std::ranges::min_element(order, {}, [&](std::size_t type) { return std::pair{some[type].joints.empty(), some[type].stress.total}; });
            best[c] = std::move(some[*picked]);
            if (best[c].joints.empty())
                continue;
            held += contacts[c].area;
            pulled += isPulled ? contacts[c].area : 0.0;
        }

        if (pulled > 0.5 * held)
        {
            auto               joints = dovetails_.designTogether(contacts, settings, monitor);
            std::vector<Offer> sliding(contacts.size());
            bool               better = true;
            for (std::size_t c = 0; c < contacts.size() && better; ++c)
            {
                sliding[c] = offerOf(dovetails_, std::move(joints[c]), contacts[c]);
                better     = best[c].joints.empty() || sliding[c].isStrong(settings) ||
                             (!sliding[c].joints.empty() && !best[c].isStrong(settings) && sliding[c].stress.total <= best[c].stress.total);
            }
            if (better)
                best = std::move(sliding);
        }

        std::vector<std::vector<Joint>> result(contacts.size());
        std::ranges::transform(best, result.begin(), [](Offer& offer) { return std::move(offer.joints); });
        return result;
    }
} // namespace geometry::section
