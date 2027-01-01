#include "geometry/section/placement.hpp"

#include <gp_Quaternion.hxx>
#include <gp_QuaternionSLerp.hxx>
#include <gp_Trsf.hxx>

namespace geometry::section
{
    namespace
    {
        gp_Trsf toTrsf(const Placement& placement)
        {
            const auto& [x, y, z] = placement.rotation.rows;
            const auto& move      = placement.move;
            gp_Trsf     trsf;
            trsf.SetValues(x.x, x.y, x.z, move.x, y.x, y.y, y.z, move.y, z.x, z.y, z.z, move.z);
            return trsf;
        }

        Placement fromTrsf(const gp_Trsf& trsf)
        {
            Placement result;
            for (std::size_t i = 0; i < 3; ++i)
            {
                const int row           = static_cast<int>(i) + 1;
                result.rotation.rows[i] = {trsf.Value(row, 1), trsf.Value(row, 2), trsf.Value(row, 3)};
            }
            result.move = {trsf.Value(1, 4), trsf.Value(2, 4), trsf.Value(3, 4)};
            return result;
        }
    } // namespace

    Placement Placement::after(const Placement& first) const noexcept
    {
        Placement result;
        for (std::size_t i = 0; i < 3; ++i)
        {
            const Vec3& row         = rotation.rows[i];
            result.rotation.rows[i] = first.rotation.rows[0] * row.x + first.rotation.rows[1] * row.y + first.rotation.rows[2] * row.z;
        }
        result.move = (*this)(first.move);
        return result;
    }

    Placement inverse(const Placement& placement) noexcept
    {
        const Rotation back = inverse(placement.rotation);
        return {back, back * -placement.move};
    }

    Placement between(const Placement& from, const Placement& to, double share)
    {
        if (share <= 0.0)
            return from;
        if (share >= 1.0)
            return to;
        gp_Quaternion turned;
        gp_QuaternionSLerp(toTrsf(from).GetRotation(), toTrsf(to).GetRotation()).Interpolate(share, turned);
        gp_Trsf trsf;
        trsf.SetRotation(turned);
        Placement result = fromTrsf(trsf);
        result.move      = from.move + (to.move - from.move) * share;
        return result;
    }

    occt::Transform toTransform(const Placement& placement)
    {
        return occt::fromTrsf(toTrsf(placement));
    }

    Placement fromTransform(const occt::Transform& transform)
    {
        return fromTrsf(occt::toTrsf(transform));
    }
} // namespace geometry::section
