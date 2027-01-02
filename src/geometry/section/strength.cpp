#include "geometry/section/strength.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <limits>
#include <numbers>
#include <numeric>
#include <utility>

namespace geometry::section
{
    namespace
    {
        // How much of a joint is there to hold: all of its walls, and what is inside as much as it is stiff, since both stretch alike. As if it were round.
        double solidShare(const Joint& joint, const Core& core, bool isLying)
        {
            const double radius = std::sqrt(joint.strength / std::numbers::pi);
            if (core.isSolid() || !(radius > core.walls))
                return 1.0;
            const double inside = (1.0 - core.walls / radius) * (1.0 - core.walls / radius);
            return 1.0 - inside * (1.0 - (isLying ? core.stiffness.pulledAside() : core.stiffness.pulledUp()));
        }

        // The stress a joint breaks at, over the area Joint::strength gives.
        double holds(const Joint& joint, const Material& material)
        {
            if (joint.loose && joint.loose->kind == LoosePiece::Kind::Magnet)
                return material.betweenLayers; // not printed
            const bool isLying = joint.loose.has_value();
            return (isLying ? material.strength : material.betweenLayers) * solidShare(joint, material.core, isLying);
        }

        bool slides(std::span<const std::vector<Joint>> joints)
        {
            return std::ranges::any_of(joints, [](const auto& some) { return std::ranges::any_of(some, [](const Joint& j) { return j.slide != Vec2{}; }); });
        }

        // How a joint resists being bent on its own, mm4: as if it were round.
        double ownInertia(const Joint& joint)
        {
            return joint.strength * joint.strength / (4.0 * std::numbers::pi);
        }

        // The stress joints share out when nothing else holds the parts together, over the cut, from its middle.
        struct Opening
        {
            double base = 0.0;
            Vec2   slope;

            [[nodiscard]] double at(const Vec2& p) const
            {
                return base + dot(slope, p);
            }
        };

        Opening openingOf(std::span<const Joint> joints, const Vec2& middle, const CutLoad& load)
        {
            // What the joints hold adds up to the pull, and turns as the load does: three equations.
            std::array<std::array<double, 4>, 3> m{};
            for (const Joint& joint : joints)
            {
                const Vec2                  p = joint.position - middle;
                const std::array<double, 3> by{1.0, p.x, p.y};
                for (std::size_t i = 0; i < 3; ++i)
                    for (std::size_t j = 0; j < 3; ++j)
                        m[i][j] += joint.strength * by[i] * by[j] + (i == j && i > 0 ? ownInertia(joint) : 0.0);
            }
            m[0][3] = load.pull;
            m[1][3] = load.bend.x;
            m[2][3] = load.bend.y;
            for (std::size_t i = 0; i < 3; ++i) // symmetric and positive: in order will do
                for (std::size_t row = 0; row < 3; ++row)
                    if (const double factor = row == i ? 0.0 : m[row][i] / m[i][i]; factor != 0.0)
                        for (std::size_t column = i; column < 4; ++column)
                            m[row][column] -= factor * m[i][column];
            return {m[0][3] / m[0][0], {m[1][3] / m[1][1], m[2][3] / m[2][2]}};
        }

        // The radius of a round joint as strong.
        double reachOf(const Joint& joint)
        {
            return std::sqrt(joint.strength / std::numbers::pi);
        }

        // How much each joint is pulled, for its area. If the cut opens everywhere, joints hold it all, as evenly as a plate can: the
        // stress is a plane over the cut. Else it turns around the edge the part above leans on, a little inside of it since plastic gives.
        std::vector<double> pulledOn(std::span<const Joint> joints, const Vec2& middle, std::span<const Vec2> rim, const CutLoad& load)
        {
            const auto          from = [&](const Joint& joint) { return joint.position - middle; };
            std::vector<double> pulled(joints.size(), 0.0);
            const Opening       plane = openingOf(joints, middle, load);
            if (load.pull > 0.0 && std::ranges::all_of(rim, [&](const Vec2& p) { return plane.at(p - middle) >= 0.0; }))
            {
                for (std::size_t i = 0; i < joints.size(); ++i)
                    pulled[i] = std::max(plane.at(from(joints[i])) + length(plane.slope) * reachOf(joints[i]), 0.0);
                return pulled;
            }
            constexpr double kLean   = 0.9;
            const double     bend    = length(load.bend);
            const Vec2       open    = bend > 0.0 ? load.bend * (1.0 / bend) : Vec2{1.0, 0.0};
            const double     edge    = kLean * std::accumulate(rim.begin(), rim.end(), 0.0, [&](double most, const Vec2& p) { return std::max(most, -dot(p - middle, open)); });
            const double     turning = bend + load.pull * edge; // around it
            const auto       arm     = [&](const Joint& joint) { return std::max(dot(from(joint), open) + edge, 0.0); };
            // The joints' areas, by the square of how far they are.
            const double held = std::accumulate(joints.begin(), joints.end(), 0.0, [&](double sum, const Joint& joint) { return sum + (joint.strength * arm(joint) * arm(joint) + ownInertia(joint)); });
            for (std::size_t i = 0; i < joints.size(); ++i)
                pulled[i] = std::max(turning, 0.0) * (arm(joints[i]) + reachOf(joints[i])) / held;
            return pulled;
        }

        // See stressOf(): each of the joints of a face with that middle, and those ends. A single one, infinite, if there are none.
        std::vector<JointStress> stressOn(std::span<const Joint> joints, const Vec2& middle, std::span<const Vec2> rim, const CutLoad& load, const Material& material)
        {
            const double bend  = length(load.bend);
            const double shear = length(load.shear);
            if (bend == 0.0 && shear == 0.0 && load.pull <= 0.0 && load.twist == 0.0)
                return std::vector<JointStress>(joints.size());
            if (joints.empty())
            {
                constexpr double kInfinity = std::numeric_limits<double>::infinity();
                return {JointStress{kInfinity, kInfinity}};
            }

            const auto from   = [&](const Joint& joint) { return joint.position - middle; };
            const auto pulled = pulledOn(joints, middle, rim, load);

            // Along the cut: shared, and more on those a twist moves the most.
            double area = 0.0;
            Vec2   center;
            for (const Joint& joint : joints)
            {
                area += joint.strength;
                center = center + from(joint) * joint.strength;
            }
            center             = center * (1.0 / area);
            const double twist = std::abs(load.twist - cross(center, load.shear)); // the load goes through the middle of the contact
            double       spin  = 0.0;
            for (const Joint& joint : joints)
            {
                const Vec2 r = from(joint) - center;
                spin += joint.strength * (dot(r, r) + 0.5 * reachOf(joint) * reachOf(joint));
            }

            std::vector<JointStress> stresses(joints.size());
            for (std::size_t i = 0; i < joints.size(); ++i)
            {
                const double cut   = shear / area + twist * (length(from(joints[i]) - center) + reachOf(joints[i])) / spin;
                const double limit = holds(joints[i], material);
                stresses[i]        = {pulled[i] / limit, std::sqrt(pulled[i] * pulled[i] + 3.0 * cut * cut) / limit};
            }
            return stresses;
        }
    } // namespace

    namespace
    {
        // Whether a face has so little to bear that parts hold without it: a sliver beside the joints between them, mostly.
        bool isIdle(const CutLoad& load, double area, const Material& material)
        {
            constexpr double kNothing = 0.01;                      // of what holds layers together
            const double     modulus  = std::pow(area, 1.5) / 6.0; // a square's
            const double     pull     = std::max(load.pull, 0.0) / area + length(load.bend) / modulus;
            const double     cut      = length(load.shear) / area + std::abs(load.twist) / modulus;
            return std::sqrt(pull * pull + 3.0 * cut * cut) < kNothing * material.betweenLayers;
        }
    } // namespace

    double JointStress::safety() const noexcept
    {
        return total > 0.0 ? 1.0 / total : std::numeric_limits<double>::infinity();
    }

    Seam seamOf(const Contact& contact, std::span<const Joint> joints)
    {
        Seam seam{.middle = contact.center(), .area = contact.area, .rim = contact.rim(), .load = contact.load, .joints = {}};
        seam.joints.reserve(joints.size());
        std::ranges::transform(joints, std::back_inserter(seam.joints), [](const Joint& joint) {
            return Joint{.type = joint.type, .position = joint.position, .strength = joint.strength, .room = {}, .plug = {}, .socket = {}, .slide = {}, .loose = joint.loose};
        });
        return seam;
    }

    CutLoad loadOn(std::span<const Force> forces, const Vec3& middle, const Basis& basis)
    {
        Vec3 force;
        Vec3 moment;
        for (const Force& f : forces)
        {
            force  = force + f.newtons;
            moment = moment + cross(f.at - middle, f.newtons);
        }
        const auto along = [&](const Vec3& v) { return Vec3{dot(basis.u, v), dot(basis.v, v), dot(basis.n, v)}; };
        return CutLoad::of(along(force), along(moment));
    }

    JointStress stressOf(std::span<const Joint> joints, const Contact& contact, const CutLoad& load, const Material& material)
    {
        const auto stresses = stressOn(joints, contact.center(), contact.rim(), load, material);
        if (stresses.empty())
            return {};
        return {std::ranges::max(stresses, {}, &JointStress::pull).pull, std::ranges::max(stresses, {}, &JointStress::total).total};
    }

    std::vector<JointStress> stressesOf(std::span<const Seam> seams, const Material& material)
    {
        Vec2   middle;
        double area = 0.0;
        for (const Seam& seam : seams)
        {
            middle = middle + seam.middle * seam.area;
            area += seam.area;
        }
        if (area > 0.0)
            middle = middle * (1.0 / area);
        else if (!seams.empty())
            middle = seams.front().middle;

        CutLoad            all;
        bool               isLoaded = false;
        std::vector<Joint> together;
        std::vector<Vec2>  rim;
        for (const Seam& seam : seams)
        {
            rim.insert(rim.end(), seam.rim.begin(), seam.rim.end());
            together.insert(together.end(), seam.joints.begin(), seam.joints.end());
            if (!seam.load)
                continue;
            const CutLoad& load = *seam.load;
            const Vec2     arm  = seam.middle - middle;
            isLoaded            = true;
            all.pull += load.pull;
            all.shear = all.shear + load.shear;
            all.bend  = all.bend + load.bend + arm * load.pull;
            all.twist += load.twist + cross(arm, load.shear);
        }
        if (!isLoaded || (together.empty() && isIdle(all, area, material)))
            return std::vector<JointStress>(together.size());
        return stressOn(together, middle, rim, all, material);
    }

    std::vector<double> safetyOf(std::span<const Contact> contacts, std::span<const std::vector<Joint>> joints, const Material& material)
    {
        constexpr double    kInfinity = std::numeric_limits<double>::infinity();
        std::vector<double> safety(contacts.size(), kInfinity);
        std::vector<char>   done(contacts.size(), 0);
        for (std::size_t first = 0; first < contacts.size(); ++first)
        {
            if (done[first] != 0)
                continue;
            std::vector<std::size_t> pair; // the contacts of the same two parts
            std::vector<Seam>        seams;
            for (std::size_t i = first; i < contacts.size(); ++i)
                if (contacts[i].below == contacts[first].below && contacts[i].above == contacts[first].above)
                {
                    pair.push_back(i);
                    done[i] = 1;
                    seams.push_back(seamOf(contacts[i], joints[i]));
                }
            const auto   stresses = stressesOf(seams, material);
            const double weakest  = stresses.empty() ? kInfinity : std::ranges::min(stresses, {}, &JointStress::safety).safety();
            for (const auto i : pair)
                safety[i] = weakest;
        }
        return safety;
    }

    std::vector<std::vector<Joint>> designJoints(const JointType& type, std::span<const Contact> contacts, const JointSettings& settings, const Monitor& monitor)
    {
        const auto design = [&](double reinforcement) {
            JointSettings tougher = settings;
            tougher.reinforcement = settings.reinforcement * reinforcement;
            auto joints           = type.designTogether(contacts, tougher, monitor);
            for (auto& some : joints)
                for (auto& joint : some)
                    if (joint.type.empty())
                        joint.type = type.id();
            return joints;
        };

        auto best   = design(1.0);
        auto safety = safetyOf(contacts, best, settings.material);
        for (const double reinforcement : {2.0, 4.0})
        {
            if (std::ranges::all_of(safety, [&](double s) { return s >= settings.safety; }))
                break;
            auto       tougher = design(reinforcement);
            const auto after   = safetyOf(contacts, tougher, settings.material);
            // Joints that slide are all of one cut or of none.
            if (slides(best) || slides(tougher))
            {
                if (std::ranges::min(after) > std::ranges::min(safety))
                {
                    best   = std::move(tougher);
                    safety = after;
                }
                continue;
            }
            for (std::size_t i = 0; i < contacts.size(); ++i)
                if (safety[i] < settings.safety && after[i] > safety[i])
                {
                    best[i]   = std::move(tougher[i]);
                    safety[i] = after[i];
                }
        }
        return best;
    }
} // namespace geometry::section
