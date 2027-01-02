#include "geometry/section/joint_strain.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <numbers>

namespace geometry::section
{
    namespace
    {
        // What the parts above a cut do to those below it, point by point.
        std::vector<Force> forcesAcross(const Bond& bond, std::span<const PartLoad> exchanged)
        {
            const auto         has = [](const std::vector<std::size_t>& parts, std::size_t part) { return std::ranges::find(parts, part) != parts.end(); };
            std::vector<Force> forces;
            for (const PartLoad& load : exchanged)
            {
                const bool isSame = has(bond.below, load.part) && has(bond.above, load.other);
                if (!isSame && !(has(bond.above, load.part) && has(bond.below, load.other)))
                    continue;
                std::ranges::transform(load.on, std::back_inserter(forces), [&](const Force& force) { return Force{force.at, isSame ? force.newtons : -force.newtons}; });
            }
            return forces;
        }
    } // namespace

    double BondStrain::worst() const noexcept
    {
        return joints.empty() ? 0.0 : std::ranges::max(joints, {}, &JointStrain::strain).strain;
    }

    std::vector<BondStrain> strainOf(std::span<const Bond> bonds, std::span<const PartLoad> exchanged, const Material& material, double safety)
    {
        std::vector<BondStrain> strains;
        strains.reserve(bonds.size());
        for (const Bond& bond : bonds)
        {
            auto& strain = strains.emplace_back();
            if (bond.seams.empty())
                continue;
            const auto& turn   = bond.plane.rotation;
            const Basis basis  = {turn * Vec3{1.0, 0.0, 0.0}, turn * Vec3{0.0, 1.0, 0.0}, turn * Vec3{0.0, 0.0, 1.0}};
            const auto  onCut  = [&](const Vec2& p) { return bond.plane({p.x, p.y, 0.0}); };
            const auto  forces = forcesAcross(bond, exchanged);
            for (const Force& force : forces)
                strain.load = strain.load + force.newtons;

            // The seams bear it together (see stressesOf()): which of them it is told of changes nothing.
            auto seams = bond.seams;
            for (Seam& seam : seams)
                seam.load.reset();
            if (!forces.empty())
                seams.front().load = loadOn(forces, onCut(seams.front().middle), basis);
            const auto  stresses = stressesOf(seams, material);
            std::size_t next     = 0;
            for (const Seam& seam : seams)
                for (const Joint& joint : seam.joints)
                    strain.joints.push_back({onCut(joint.position), std::sqrt(joint.strength / std::numbers::pi), stresses[next++].total * safety});
            strain.isBare = strain.joints.empty() && !stresses.empty();
        }
        return strains;
    }
} // namespace geometry::section
