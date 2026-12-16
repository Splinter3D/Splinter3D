#include <array>
#include <cstddef>
#include <geometry/occt/principal_axes.hpp>
#include <math_Jacobi.hxx>
#include <math_Matrix.hxx>
#include <math_Vector.hxx>
#include <stdexcept>

namespace geometry::occt
{
    PrincipalAxes principalAxesOf(const std::vector<gp_Pnt>& points)
    {
        if (points.empty())
            throw std::invalid_argument("principalAxesOf: points is empty");

        gp_XYZ mean(0.0, 0.0, 0.0);
        for (const gp_Pnt& point : points)
            mean += point.XYZ();
        mean /= static_cast<double>(points.size());

        // Unnormalized (not divided by the point count): eigenvectors are
        // unaffected by a uniform positive scale of the whole matrix, only
        // the eigenvalues would be, and nothing here reads those.
        math_Matrix covariance(1, 3, 1, 3, 0.0);
        for (const gp_Pnt& point : points)
        {
            const gp_XYZ                d = point.XYZ() - mean;
            const std::array<double, 3> coords{d.X(), d.Y(), d.Z()};
            for (int row = 0; row < 3; ++row)
                for (int col = 0; col < 3; ++col)
                    covariance(row + 1, col + 1) += coords[static_cast<std::size_t>(row)] * coords[static_cast<std::size_t>(col)];
        }

        const math_Jacobi eigen(covariance);
        if (!eigen.IsDone())
            throw std::runtime_error("principalAxesOf: eigen-decomposition of the covariance matrix did not converge");

        math_Vector v1(1, 3);
        math_Vector v2(1, 3);
        math_Vector v3(1, 3);
        eigen.Vector(1, v1);
        eigen.Vector(2, v2);
        eigen.Vector(3, v3);

        return PrincipalAxes{gp_Dir(v1(1), v1(2), v1(3)), gp_Dir(v2(1), v2(2), v2(3)), gp_Dir(v3(1), v3(2), v3(3))};
    }
} // namespace geometry::occt
