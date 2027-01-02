#include "geometry/section/cube_element.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <numeric>

namespace geometry::section
{
    namespace
    {
        constexpr float  kVoid     = 1e-3F; // how stiff what is empty is taken to be, for the equations to have an answer
        constexpr double kOfAThird = 1.0 / static_cast<double>(CubeElement::kThirds);

        // The way from the middle of a cube to a corner: that far along each axis.
        Vec3 towards(std::size_t corner, double distance)
        {
            const auto c = cornerOf(corner);
            return {c[0] != 0 ? distance : -distance, c[1] != 0 ? distance : -distance, c[2] != 0 ? distance : -distance};
        }

        // What m has to be multiplied by to give these rows, by Gauss-Jordan; no need to look for pivots.
        template <typename Rows>
        void solveFor(Rows& rows, Elasticity m)
        {
            const auto takeAway = [](auto& from, const auto& row, double factor) { std::ranges::transform(from, row, from.begin(), [factor](double value, double other) { return value - factor * other; }); };
            for (std::size_t i = 0; i < m.size(); ++i)
            {
                const double pivot = 1.0 / m[i][i];
                std::ranges::transform(m[i], m[i].begin(), [pivot](double value) { return value * pivot; });
                std::ranges::transform(rows[i], rows[i].begin(), [pivot](double value) { return value * pivot; });
                for (std::size_t row = 0; row < m.size(); ++row)
                    if (const double factor = m[row][i]; row != i && factor != 0.0)
                    {
                        takeAway(m[row], m[i], factor);
                        takeAway(rows[row], rows[i], factor);
                    }
            }
        }

        // How much each corner of a cube twice as wide counts for each corner of the small one in that corner of it.
        std::array<std::array<double, 8>, 8> sharesOfLarge(std::size_t corner)
        {
            const auto                           place = cornerOf(corner);
            std::array<std::array<double, 8>, 8> shares{};
            for (std::size_t a = 0; a < 8; ++a)
            {
                const auto at = cornerOf(a);
                shares[a]     = CubeElement::sharesAt(Vec3{static_cast<double>(place[0] + at[0]), static_cast<double>(place[1] + at[1]), static_cast<double>(place[2] + at[2])} * 0.5);
            }
            return shares;
        }

        using Block = std::array<double, 9>;

        // The forces on a corner when another moves, held or not.
        Block blockBetween(const CubeElement::Matrix& matrix, const CubeElement::Springs* springs, std::size_t a, std::size_t b)
        {
            Block block{};
            for (std::size_t i = 0; i < block.size(); ++i)
                block[i] = static_cast<double>(a <= b ? matrix[CubeElement::blockOf(a, b) + i] : matrix[CubeElement::blockOf(b, a) + i % 3 * 3 + i / 3]);
            for (std::size_t i = 0; i < 3 && springs != nullptr; ++i)
                block[4 * i] += (*springs)[a][b];
            return block;
        }

        void addTimes(Block& sum, const Block& block, double share)
        {
            std::ranges::transform(sum, block, sum.begin(), [share](double value, double other) { return value + share * other; });
        }
    } // namespace

    double vonMises(const Tensor& s)
    {
        const double a = s[0] - s[1];
        const double b = s[1] - s[2];
        const double c = s[2] - s[0];
        return std::sqrt(0.5 * (a * a + b * b + c * c) + 3.0 * (s[3] * s[3] + s[4] * s[4] + s[5] * s[5]));
    }

    double LayeredStiffness::share(double poisson) const noexcept
    {
        return (2.0 * aside + up) / (3.0 * even(1.0, poisson).aside);
    }

    double LayeredStiffness::pulledUp() const noexcept
    {
        const double sideways = aside + across;
        return sideways > 0.0 ? std::max(up - 2.0 * between * between / sideways, 0.0) : 0.0;
    }

    double LayeredStiffness::pulledAside() const noexcept
    {
        const double free = aside * up - between * between; // across, one way and the other
        return free > 0.0 ? std::max((aside - across) * ((aside + across) * up - 2.0 * between * between) / free, 0.0) : 0.0;
    }

    Elasticity LayeredStiffness::elasticity(const Vec3& way) const
    {
        // What does not depend on the axes: how much it is stretched, and how much of that is the way it goes up.
        const double aroundIt = 0.5 * (aside - across);
        const double apart    = between - across;
        const double sliding  = 2.0 * (slide - aroundIt);
        const double upOnly   = up - across - 2.0 * aroundIt - 2.0 * apart - 2.0 * sliding;

        constexpr std::array<std::array<std::size_t, 2>, 6> kAxes{{{0, 0}, {1, 1}, {2, 2}, {0, 1}, {1, 2}, {2, 0}}};
        Elasticity                                          elastic{};
        for (std::size_t column = 0; column < 6; ++column)
        {
            const std::size_t   p     = kAxes.at(column)[0];
            const std::size_t   q     = kAxes.at(column)[1];
            const double        all   = p == q ? 1.0 : 0.0;
            const double        along = way[p] * way[q];
            std::array<Vec3, 3> strain{}; // for a stretch, or a change of angle, of 1
            strain.at(p) = strain.at(p) + axisVector(q) * 0.5;
            strain.at(q) = strain.at(q) + axisVector(p) * 0.5;
            for (std::size_t row = 0; row < 6; ++row)
            {
                const std::size_t i    = kAxes.at(row)[0];
                const std::size_t j    = kAxes.at(row)[1];
                const double      same = i == j ? 1.0 : 0.0;
                elastic[row][column]   = across * all * same + 2.0 * aroundIt * strain.at(i)[j] + apart * (along * same + all * way[i] * way[j]) + upOnly * along * way[i] * way[j] +
                                         sliding * (way[i] * dot(strain.at(j), way) + dot(strain.at(i), way) * way[j]);
            }
        }
        return elastic;
    }

    CubeElement::CubeElement(double poisson, const std::optional<Elasticity>& core)
        : poisson_(poisson)
        , plastic_(partOf(LayeredStiffness::even(1.0, poisson).elasticity({0.0, 0.0, 1.0})))
        , middles_(kThirds)
    {
        if (core)
            core_ = partOf(*core);
        for (std::size_t third = 0; third < kThirds; ++third)
            middles_[third] = strainsAt(middleOf(third) * 2.0 - Vec3{1.0, 1.0, 1.0});
    }

    CubeElement::Part CubeElement::partOf(const Elasticity& elastic)
    {
        Part       part{.elastic = elastic, .thirds = std::vector<Part::Piece>(kThirds), .eighths = std::vector<Part::Piece>(8 * kThirds)};
        const auto fill = [&](Part::Piece& piece, const Vec3& middle, double half) {
            System  system{};
            Strains pulls{};
            for (std::size_t point = 0; point < 8; ++point)
            {
                const auto   strains  = strainsAt(middle + towards(point, std::numbers::inv_sqrt3 * half));
                const auto   stresses = stressesFor(elastic, strains);
                const double weight   = half * half * half / 8.0;
                for (std::size_t k = 0; k < kTensor; ++k)
                    for (std::size_t i = 0; i < kAll; ++i)
                    {
                        pulls[k][i] += stresses[k][i] * weight;
                        for (std::size_t j = 0; j < kAll; ++j)
                            system[i][j] += strains[k][i] * stresses[k][j] * weight;
                    }
            }
            std::size_t at = 0;
            for (std::size_t i = 0; i < kAll; ++i)
                for (std::size_t j = i; j < kAll; ++j)
                    piece.system[at++] = static_cast<float>(system[i][j]);
            for (std::size_t k = 0; k < kTensor; ++k)
                std::ranges::transform(pulls[k], piece.stresses[k].begin(), [](double value) { return static_cast<float>(value); });
        };
        for (std::size_t third = 0; third < kThirds; ++third)
        {
            const Vec3 middle = middleOf(third) * 2.0 - Vec3{1.0, 1.0, 1.0};
            fill(part.thirds[third], middle, 1.0 / 3.0);
            for (std::size_t corner = 0; corner < 8; ++corner)
                fill(part.eighths[8 * third + corner], middle + towards(corner, 1.0 / 6.0), 1.0 / 6.0);
        }
        return part;
    }

    Vec3 CubeElement::middleOf(std::size_t third)
    {
        const auto at = [](std::size_t i) { return (static_cast<double>(i) + 0.5) / 3.0; };
        return {at(third % 3), at(third / 3 % 3), at(third / 9)};
    }

    // At a point of the cube, from -1 to 1 along each axis.
    CubeElement::Strains CubeElement::strainsAt(const Vec3& p)
    {
        Strains    strains{};
        const auto fill = [&](std::size_t column, const Vec3& slope) {
            strains[0][column]     = slope.x;
            strains[1][column + 1] = slope.y;
            strains[2][column + 2] = slope.z;
            strains[3][column]     = slope.y;
            strains[3][column + 1] = slope.x;
            strains[4][column + 1] = slope.z;
            strains[4][column + 2] = slope.y;
            strains[5][column]     = slope.z;
            strains[5][column + 2] = slope.x;
        };
        for (std::size_t corner = 0; corner < 8; ++corner)
        {
            const Vec3 s = towards(corner, 1.0);
            const Vec3 f{1.0 + s.x * p.x, 1.0 + s.y * p.y, 1.0 + s.z * p.z};
            fill(3 * corner, Vec3{s.x * f.y * f.z, s.y * f.z * f.x, s.z * f.x * f.y} * 0.25); // over 8, times 2: the cube is 2 wide here
        }
        for (std::size_t axis = 0; axis < 3; ++axis)
            fill(kMoves + 3 * axis, axisVector(axis) * (-4.0 * p[axis]));
        return strains;
    }

    CubeElement::Strains CubeElement::stressesFor(const Elasticity& elastic, const Strains& strains)
    {
        Strains stresses{};
        for (std::size_t i = 0; i < kTensor; ++i)
            for (std::size_t k = 0; k < kTensor; ++k)
                if (elastic[i][k] != 0.0)
                    for (std::size_t j = 0; j < kAll; ++j)
                        stresses[i][j] += elastic[i][k] * strains[k][j];
        return stresses;
    }

    // What pieces of a cube add up to.
    struct CubeElement::Sums
    {
        Half                                         system{};
        std::array<std::array<float, kAll>, kTensor> pulls{};
        Elasticity                                   elastic{};

        void add(const Part::Piece& piece, float share)
        {
            for (std::size_t i = 0; i < system.size(); ++i)
                system[i] += share * piece.system[i];
            for (std::size_t k = 0; k < kTensor; ++k)
                for (std::size_t j = 0; j < kAll; ++j)
                    pulls[k][j] += share * piece.stresses[k][j];
        }
    };

    void CubeElement::add(Sums& sums, const Part& part, std::size_t third, const Eighths& shares)
    {
        const double all = std::accumulate(shares.begin(), shares.end(), 0.0) / 8.0;
        if (!(all > 0.0))
            return;
        if (std::ranges::all_of(shares, [&](float share) { return share == shares[0]; }))
            sums.add(part.thirds[third], shares[0]);
        else
            for (std::size_t corner = 0; corner < 8; ++corner)
                if (shares[corner] > 0.0F)
                    sums.add(part.eighths[8 * third + corner], shares[corner]);
        for (std::size_t k = 0; k < kTensor; ++k)
            for (std::size_t l = 0; l < kTensor; ++l)
                sums.elastic[k][l] += all * kOfAThird * part.elastic[k][l];
    }

    CubeElement::Settled CubeElement::settle(const Content& content) const
    {
        Sums sums;
        for (std::size_t third = 0; third < kThirds; ++third)
        {
            Eighths plastic{};
            std::ranges::transform(content.plastic[third], plastic.begin(), [](float share) { return std::max(share, kVoid); });
            add(sums, plastic_, third, plastic);
            if (core_)
                add(sums, *core_, third, content.core[third]);
        }
        Settled     settled{};
        std::size_t at = 0;
        for (std::size_t i = 0; i < kAll; ++i)
            for (std::size_t j = i; j < kAll; ++j)
            {
                settled.system[i][j] = static_cast<double>(sums.system[at++]);
                settled.system[j][i] = settled.system[i][j];
            }
        Strains pulls{};
        for (std::size_t k = 0; k < kTensor; ++k)
            std::ranges::transform(sums.pulls[k], pulls[k].begin(), [](float value) { return static_cast<double>(value); });
        takePullsOut(settled, pulls, sums.elastic);
        leaveNoForceOnModes(settled.system);
        return settled;
    }

    void CubeElement::takePullsOut(Settled& settled, const Strains& pulls, const Elasticity& elastic)
    {
        // The even strain that pulls as much as each mode does.
        for (std::size_t k = 0; k < kTensor; ++k)
            std::copy(pulls[k].begin() + kMoves, pulls[k].end(), settled.mean[k].begin() + kMoves);
        solveFor(settled.mean, elastic);
        // What it does to the corners, and to the other modes, goes.
        for (std::size_t mode = kMoves; mode < kAll; ++mode)
            for (std::size_t j = 0; j < kAll; ++j)
            {
                double less = 0.0;
                for (std::size_t k = 0; k < kTensor; ++k)
                    less += settled.mean[k][mode] * pulls[k][j];
                settled.system[mode][j] -= less;
                if (j < kMoves)
                    settled.system[j][mode] -= less;
            }
    }

    void CubeElement::leaveNoForceOnModes(System& all)
    {
        // Gauss-Jordan.
        for (std::size_t m = kMoves; m < kAll; ++m)
        {
            const double pivot = 1.0 / all[m][m];
            std::ranges::transform(all[m], all[m].begin(), [&](double value) { return value * pivot; });
            for (std::size_t i = 0; i < kAll; ++i)
                if (const double factor = i == m ? 0.0 : all[i][m]; factor != 0.0)
                    for (std::size_t j = 0; j < kAll; ++j)
                        all[i][j] -= factor * all[m][j];
        }
    }

    CubeElement::Matrix CubeElement::matrixOf(const Content& content) const
    {
        const Settled settled = settle(content);
        Matrix        matrix{};
        for (std::size_t a = 0; a < 8; ++a)
            for (std::size_t b = a; b < 8; ++b)
                for (std::size_t i = 0; i < 3; ++i)
                    for (std::size_t j = 0; j < 3; ++j)
                        matrix[blockOf(a, b) + 3 * i + j] = static_cast<float>(0.5 * (settled.system[3 * a + i][3 * b + j] + settled.system[3 * b + j][3 * a + i]));
        return matrix;
    }

    std::array<double, 8> CubeElement::sharesAt(const Vec3& p)
    {
        std::array<double, 8> shares{};
        for (std::size_t corner = 0; corner < 8; ++corner)
        {
            const auto at  = cornerOf(corner);
            shares[corner] = (at[0] != 0 ? p.x : 1.0 - p.x) * (at[1] != 0 ? p.y : 1.0 - p.y) * (at[2] != 0 ? p.z : 1.0 - p.z);
        }
        return shares;
    }

    CubeElement::Springs CubeElement::hold(const Fill& thirds, double stiffness)
    {
        Springs springs{};
        for (std::size_t third = 0; third < kThirds; ++third)
            for (std::size_t point = 0; point < 8; ++point) // not its middle only: held by one point, a model would swing around it
            {
                const auto   shares = sharesAt(middleOf(third) + towards(point, std::numbers::inv_sqrt3 / 6.0));
                const double spring = stiffness * kOfAThird / 8.0 * static_cast<double>(thirds[third]);
                for (std::size_t a = 0; a < 8; ++a)
                    for (std::size_t b = 0; b < 8; ++b)
                        springs[a][b] += spring * shares[a] * shares[b];
            }
        return springs;
    }

    void CubeElement::holdEnd(Springs& springs, std::size_t third, float full, const Vec3& way, double stiffness)
    {
        // By eight points of a plate, which the way it is turned hardly matters for.
        const Vec3 end = middleOf(third) + way * ((static_cast<double>(full) - 0.5) / 3.0);
        for (std::size_t point = 0; point < 8; ++point)
        {
            const Vec3   off    = towards(point, std::numbers::inv_sqrt3 / 6.0);
            const auto   shares = sharesAt(end + off - way * dot(off, way));
            const double spring = stiffness * kOfAThird / 8.0;
            for (std::size_t a = 0; a < 8; ++a)
                for (std::size_t b = 0; b < 8; ++b)
                    springs[a][b] += spring * shares[a] * shares[b];
        }
    }

    Tensor CubeElement::stressAt(std::size_t third, const Settled& settled, const Moves& moves, const std::array<double, kModes>& bent) const
    {
        Tensor strain{};
        for (std::size_t k = 0; k < kTensor; ++k)
        {
            for (std::size_t j = 0; j < kMoves; ++j)
                strain[k] += middles_[third][k][j] * moves[j];
            for (std::size_t m = 0; m < kModes; ++m)
                strain[k] += (middles_[third][k][kMoves + m] - settled.mean[k][kMoves + m]) * bent[m];
        }
        Tensor stress{};
        for (std::size_t i = 0; i < kTensor; ++i)
            for (std::size_t k = 0; k < kTensor; ++k)
                stress[i] += plastic_.elastic[i][k] * strain[k];
        return stress;
    }

    std::array<Tensor, CubeElement::kThirds> CubeElement::stressesIn(const Content& content, const Moves& moves) const
    {
        const Settled              settled = settle(content);
        std::array<double, kModes> bent{}; // the modes follow the corners
        for (std::size_t m = 0; m < kModes; ++m)
            for (std::size_t j = 0; j < kMoves; ++j)
                bent[m] -= settled.system[kMoves + m][j] * moves[j];
        std::array<Tensor, kThirds> stresses{};
        for (std::size_t third = 0; third < kThirds; ++third)
            if (const auto isThere = [](float share) { return share > 0.0F; }; std::ranges::any_of(content.plastic[third], isThere) || std::ranges::any_of(content.core[third], isThere))
                stresses[third] = stressAt(third, settled, moves, bent);
        return stresses;
    }

    double CubeElement::effortOfCore(const Tensor& stress, double plastic) const
    {
        const double even = poisson_ * (stress[0] + stress[1] + stress[2]);
        Tensor       strain{};
        for (std::size_t i = 0; i < 3; ++i)
        {
            strain[i]     = (1.0 + poisson_) * stress[i] - even;
            strain[i + 3] = 2.0 * (1.0 + poisson_) * stress[i + 3];
        }
        double solid = 0.0;
        double core  = 0.0;
        for (std::size_t i = 0; i < kTensor; ++i)
        {
            solid += strain[i] * stress[i];
            for (std::size_t k = 0; k < kTensor && core_; ++k)
                core += strain[i] * core_->elastic[i][k] * strain[k];
        }
        return solid > 0.0 && plastic > 0.0 ? std::sqrt(std::min(core / (plastic * solid), 1.0)) : 0.0;
    }

    CubeElement::Moves CubeElement::forcesFor(const Matrix& matrix, const Moves& moves)
    {
        // Less how it moves and turns on the whole; then less what would move and turn it, which is only rounding.
        const auto withoutRigid = [](const Moves& values) {
            Vec3 mean;
            Vec3 turn;
            for (std::size_t corner = 0; corner < 8; ++corner)
            {
                const Vec3 v{values[3 * corner], values[3 * corner + 1], values[3 * corner + 2]};
                mean = mean + v * 0.125;
                turn = turn + cross(towards(corner, 0.5), v) * 0.25;
            }
            Moves rest{};
            for (std::size_t corner = 0; corner < 8; ++corner)
            {
                const Vec3 less = mean + cross(turn, towards(corner, 0.5));
                for (std::size_t axis = 0; axis < 3; ++axis)
                    rest[3 * corner + axis] = values[3 * corner + axis] - less[axis];
            }
            return rest;
        };
        const Moves x = withoutRigid(moves);
        Moves       forces{};
        for (std::size_t a = 0; a < 8; ++a)
            for (std::size_t b = a; b < 8; ++b)
            {
                const float* const block = matrix.data() + blockOf(a, b);
                for (std::size_t i = 0; i < 3; ++i)
                    for (std::size_t j = 0; j < 3; ++j)
                    {
                        const auto value = static_cast<double>(block[3 * i + j]);
                        forces[3 * a + i] += value * x[3 * b + j];
                        if (a != b)
                            forces[3 * b + j] += value * x[3 * a + i];
                    }
            }
        return withoutRigid(forces);
    }

    void CubeElement::addForces(const Matrix& matrix, const std::array<float, kMoves>& moves, std::array<float, kMoves>& forces)
    {
        const float* m = matrix.data();
        for (std::size_t a = 0; a < 8; ++a)
        {
            const float* const x = moves.data() + 3 * a;
            float              f = m[0] * x[0] + m[1] * x[1] + m[2] * x[2];
            float              g = m[3] * x[0] + m[4] * x[1] + m[5] * x[2];
            float              h = m[6] * x[0] + m[7] * x[1] + m[8] * x[2];
            m += 9;
            for (std::size_t b = a + 1; b < 8; ++b, m += 9)
            {
                const float* const y = moves.data() + 3 * b;
                float* const       r = forces.data() + 3 * b;
                f += m[0] * y[0] + m[1] * y[1] + m[2] * y[2];
                g += m[3] * y[0] + m[4] * y[1] + m[5] * y[2];
                h += m[6] * y[0] + m[7] * y[1] + m[8] * y[2];
                r[0] += m[0] * x[0] + m[3] * x[1] + m[6] * x[2];
                r[1] += m[1] * x[0] + m[4] * x[1] + m[7] * x[2];
                r[2] += m[2] * x[0] + m[5] * x[1] + m[8] * x[2];
            }
            forces[3 * a] += f;
            forces[3 * a + 1] += g;
            forces[3 * a + 2] += h;
        }
    }

    void CubeElement::addAsPart(Matrix& whole, const Matrix& part, const Springs* springs, std::size_t corner)
    {
        const auto shares = sharesOfLarge(corner);
        for (std::size_t a = 0; a < 8; ++a)
        {
            std::array<Block, 8> along{}; // the forces on corner a when corners of the large one move
            for (std::size_t b = 0; b < 8; ++b)
            {
                const Block block = blockBetween(part, springs, a, b);
                for (std::size_t large = 0; large < 8; ++large)
                    addTimes(along[large], block, shares[b][large]);
            }
            for (std::size_t first = 0; first < 8; ++first)
                for (std::size_t second = first; second < 8; ++second)
                    for (std::size_t i = 0; i < 9; ++i)
                        whole[blockOf(first, second) + i] += static_cast<float>(shares[a][first] * along[second][i]);
        }
    }
} // namespace geometry::section
