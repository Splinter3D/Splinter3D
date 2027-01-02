#include "geometry/section/stress.hpp"

#include "geometry/section/multigrid.hpp"
#include "geometry/section/numbered.hpp"
#include "geometry/section/parallel.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <numbers>
#include <numeric>
#include <ranges>
#include <unordered_map>
#include <utility>

namespace geometry::section
{
    namespace
    {
        constexpr float       kLeastFull   = 0.02F;    // cubes with less are left out: dust, to a printer as well
        constexpr double      kLongest     = 320.0;    // cubes along the model at most
        constexpr double      kMostGrid    = 2e7;      // cubes in the box around it at most
        constexpr double      kGrains      = 40'000.0; // in the solid (see grain_)
        constexpr double      kPatch       = 1.5;      // grains: how far around a point a load is spread
        constexpr double      kSpread      = 3.0;      // grains: how far past that the way it is spread matters
        constexpr double      kUneven      = 0.005;    // of its height: how far up from its lowest point the base of a model can be
        constexpr double      kHeld        = 300.0;    // how much stiffer than the solid what holds it is
        constexpr float       kSolid       = 0.5F;     // thirds of a cube that are that full are solid
        constexpr float       kFull        = 0.999F;
        constexpr std::size_t kMostSteps   = 1000;
        constexpr double      kPrecision   = 1e-6; // of the loads
        constexpr double      kSure        = 1e-3; // of the loads left unbalanced at most, for the result to mean something
        constexpr double      kMostMoved   = 0.1;  // of the model's size: past that, it would bend in ways that are not worked out here
        constexpr std::size_t kNodesAtOnce = 1024; // for a thread

        using Cell  = Voxels::Cell;
        using Moves = CubeElement::Moves;
        using Fill  = CubeElement::Fill;

        Cell operator+(const Cell& a, const Cell& b)
        {
            return {a[0] + b[0], a[1] + b[1], a[2] + b[2]};
        }

        Cell operator-(const Cell& a, const Cell& b)
        {
            return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
        }

        Tensor operator+(const Tensor& a, const Tensor& b)
        {
            Tensor sum{};
            std::ranges::transform(a, b, sum.begin(), std::plus{});
            return sum;
        }

        Tensor operator*(const Tensor& a, double by)
        {
            Tensor product{};
            std::ranges::transform(a, product.begin(), [&](double value) { return value * by; });
            return product;
        }

        // Whether a third of a cube is taken as solid: if the cube has nothing but less, the fullest are.
        bool isSolid(const Fill& fill, std::size_t third)
        {
            return fill.at(third) > 0.0F && fill.at(third) >= std::min(kSolid, std::ranges::max(fill));
        }

        // How full the thirds of a cube are, and those around it: so many along each axis.
        constexpr std::size_t kSide = 5;
        using Nearby                = std::array<float, kSide * kSide * kSide>;

        // Which way there is more around one of them: the nearer, the more it counts (Youngs' method).
        Vec3 fullerWay(const Nearby& nearby, std::size_t middle)
        {
            constexpr auto kRow = static_cast<std::ptrdiff_t>(kSide);
            Vec3           way;
            for (std::int32_t i = 0; i < 27; ++i)
            {
                const Cell   off{i % 3 - 1, i / 3 % 3 - 1, i / 9 - 1};
                const auto   other  = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(middle) + off[0] + off[1] * kRow + off[2] * kRow * kRow);
                const double weight = (off[0] == 0 ? 2.0 : 1.0) * (off[1] == 0 ? 2.0 : 1.0) * (off[2] == 0 ? 2.0 : 1.0);
                way                 = way + Vec3{static_cast<double>(off[0]), static_cast<double>(off[1]), static_cast<double>(off[2])} * (weight * static_cast<double>(nearby.at(other)));
            }
            return way;
        }

        // The eighths of a third that is partly full, for it to end at a plane across that way.
        CubeElement::Eighths fullestThatWay(float share, const Vec3& way)
        {
            CubeElement::Eighths shares{};
            shares.fill(share);
            const double size = std::abs(way.x) + std::abs(way.y) + std::abs(way.z);
            if (size < 1e-3)
                return shares;
            const auto fullOf = [&](std::size_t corner, double plane) {
                const Cell   c    = cornerOf(corner);
                const double away = ((c[0] - 0.5) * way.x + (c[1] - 0.5) * way.y + (c[2] - 0.5) * way.z) / size; // from -0.5 to 0.5
                return std::clamp(0.5 + away - plane, 0.0, 1.0);
            };
            double low  = -1.0;
            double high = 1.0;
            for (int i = 0; i < 14; ++i)
            {
                const double plane = 0.5 * (low + high);
                double       sum   = 0.0;
                for (std::size_t corner = 0; corner < 8; ++corner)
                    sum += fullOf(corner, plane);
                (sum > 8.0 * static_cast<double>(share) ? low : high) = plane;
            }
            for (std::size_t corner = 0; corner < 8; ++corner)
                shares[corner] = static_cast<float>(fullOf(corner, low));
            return shares;
        }

        Moves gathered(const std::vector<Vec3>& values, const std::array<std::uint32_t, 8>& nodes)
        {
            Moves element{};
            for (std::size_t corner = 0; corner < 8; ++corner)
            {
                const Vec3& v           = values[nodes[corner]];
                element[3 * corner]     = v.x;
                element[3 * corner + 1] = v.y;
                element[3 * corner + 2] = v.z;
            }
            return element;
        }

        // body(first, last) over [0, count), for a few nodes at a time: each is hundreds of operations.
        template <typename Body>
        void forNodes(const Monitor& monitor, std::size_t count, const Body& body)
        {
            const std::size_t runs = (count + kNodesAtOnce - 1) / kNodesAtOnce;
            const auto        run  = [&](std::size_t i) { body(i * kNodesAtOnce, std::min(count, (i + 1) * kNodesAtOnce)); };
            if (runs == 1)
                run(0);
            else
                monitor.forEach(runs, run);
        }

        // The same sum whatever the number of threads.
        double dotOf(const Monitor& monitor, const std::vector<Vec3>& a, const std::vector<Vec3>& b)
        {
            std::vector<double> sums((a.size() + kNodesAtOnce - 1) / kNodesAtOnce, 0.0);
            forNodes(monitor, a.size(), [&](std::size_t first, std::size_t last) {
                double sum = 0.0;
                for (std::size_t i = first; i < last; ++i)
                    sum += dot(a[i], b[i]);
                sums[first / kNodesAtOnce] = sum;
            });
            return std::accumulate(sums.begin(), sums.end(), 0.0);
        }

        // Forces on nodes that add up to one, turning around its point as it would.
        std::vector<Vec3> spread(const Vec3& force, const Vec3& at, std::span<const Vec3> nodes)
        {
            const double share  = 1.0 / static_cast<double>(nodes.size());
            const Vec3   middle = std::accumulate(nodes.begin(), nodes.end(), Vec3{}, [&](const Vec3& sum, const Vec3& p) { return sum + p * share; });
            // Each gets its share, and a turn around the middle: f = F / n + w x r, where the sum of r x (w x r) is the moment missing.
            const Vec3                           moment = cross(at - middle, force);
            std::array<std::array<double, 4>, 3> m{};
            double                               size = 0.0;
            for (const Vec3& p : nodes)
            {
                const Vec3 r = p - middle;
                for (std::size_t i = 0; i < 3; ++i)
                    for (std::size_t j = 0; j < 3; ++j)
                        m[i][j] += (i == j ? dot(r, r) : 0.0) - r[i] * r[j];
                size += dot(r, r);
            }
            for (std::size_t i = 0; i < 3; ++i)
                m[i][3] = moment[i];
            Vec3 turn;
            bool solved = size > 0.0;
            for (std::size_t i = 0; i < 3 && solved; ++i) // symmetric and positive: no need to look for pivots
            {
                solved = m[i][i] > 1e-6 * size; // else in line: they can't be turned around it
                if (solved)
                    for (std::size_t row = 0; row < 3; ++row)
                        if (const double factor = row == i ? 0.0 : m[row][i] / m[i][i]; factor != 0.0)
                            for (std::size_t column = 0; column < 4; ++column)
                                m[row][column] -= factor * m[i][column];
            }
            if (solved)
                turn = {m[0][3] / m[0][0], m[1][3] / m[1][1], m[2][3] / m[2][2]};
            std::vector<Vec3> forces;
            forces.reserve(nodes.size());
            std::ranges::transform(nodes, std::back_inserter(forces), [&](const Vec3& p) { return force * share + cross(turn, p - middle); });
            return forces;
        }

        // What stresses are around a point, from those of pieces of solid: the plane closest to them, by least squares.
        class Fit
        {
          public:
            void add(const Tensor& stress, const Vec3& p, double weight)
            {
                weight_ += weight;
                place_  = place_ + p * weight;
                stress_ = stress_ + stress * weight;
                for (std::size_t i = 0; i < 3; ++i)
                {
                    slope_[i] = slope_[i] + stress * (weight * p[i]);
                    for (std::size_t j = 0; j < 3; ++j)
                        spread_[i][j] += weight * p[i] * p[j];
                }
            }

            // At the point itself.
            [[nodiscard]] Tensor atPoint() const
            {
                if (!(weight_ > 0.0))
                    return {};
                constexpr double kLeastSpread = 1e-3; // so that what is as thin as a sheet does not tell how stresses change across it
                const double     share        = 1.0 / weight_;
                const Vec3       middle       = place_ * share;
                Rows             m{};
                for (std::size_t i = 0; i < 3; ++i)
                    for (std::size_t j = 0; j < 3; ++j)
                        m[i][j] = spread_[i][j] * share - middle[i] * middle[j] + (i == j ? kLeastSpread : 0.0);
                const Vec3 way    = solved(m, middle);
                Tensor     result = stress_ * share;
                for (std::size_t i = 0; i < 3; ++i)
                    result = result + (slope_[i] * share + stress_ * (-share * middle[i])) * -way[i];
                return result;
            }

          private:
            using Rows = std::array<std::array<double, 3>, 3>;

            // m x = b, for a symmetric and positive m: by Cramer's rule.
            [[nodiscard]] static Vec3 solved(const Rows& m, const Vec3& b)
            {
                const Vec3   u{m[0][0], m[1][0], m[2][0]};
                const Vec3   v{m[0][1], m[1][1], m[2][1]};
                const Vec3   w{m[0][2], m[1][2], m[2][2]};
                const double volume = dot(u, cross(v, w));
                return Vec3{dot(b, cross(v, w)), dot(u, cross(b, w)), dot(u, cross(v, b))} * (1.0 / volume);
            }

            double                weight_ = 0.0;
            Vec3                  place_;    // sums, times the weight: of points,
            Tensor                stress_{}; // stresses,
            std::array<Tensor, 3> slope_{};  // stresses times points, along each axis,
            Rows                  spread_{}; // and points times points
        };

        // Adds the stresses in a cube to what is fitted at a corner of it, the stiffer and the closer the more.
        void addAround(Fit& fit, std::size_t corner, const std::array<Tensor, CubeElement::kThirds>& stresses, const std::array<double, CubeElement::kThirds>& stiff)
        {
            const Cell at = cornerOf(corner);
            const Vec3 place{static_cast<double>(at[0]), static_cast<double>(at[1]), static_cast<double>(at[2])};
            for (std::size_t third = 0; third < CubeElement::kThirds; ++third)
                if (stiff.at(third) > 0.0)
                {
                    const Vec3 away = CubeElement::middleOf(third) - place;
                    fit.add(stresses.at(third), away, stiff.at(third) * (1.0 - std::abs(away.x)) * (1.0 - std::abs(away.y)) * (1.0 - std::abs(away.z)));
                }
        }
    } // namespace

    StressField::StressField(const Mesh& mesh, const Loads& loads, const Material& material, const Monitor& monitor, std::size_t cells)
        : element_(material.poisson, material.core.isSolid() ? std::nullopt : std::optional(material.core.stiffness.elasticity(loads.down)))
    {
        const Box3 box = bounds(mesh, monitor);
        if (box.empty() || mesh.triangles.empty())
            return;
        const Vec3   size    = box.size();
        const double longest = std::max({size.x, size.y, size.z});
        const double solid   = std::abs(volumeOf(mesh, monitor));
        const double least   = std::max(longest / kLongest, std::cbrt(size.x * size.y * size.z / kMostGrid));
        double       cell    = std::max(std::cbrt(solid / static_cast<double>(cells)), least);
        grain_               = std::cbrt(solid / kGrains);
        for (int attempt = 0;; ++attempt)
        {
            monitor.check();
            voxels_ = Voxels::covering(box, cell);
            voxels_.add(mesh, monitor);
            // Thin walls go through more cubes than their volume tells.
            const auto count = static_cast<std::size_t>(std::ranges::count_if(voxels_.filled, [](float full) { return full >= kLeastFull; }));
            if (count <= cells + cells / 2 || attempt == 3)
                break;
            cell *= std::cbrt(static_cast<double>(count) / static_cast<double>(cells));
        }
        grain_ = std::max(grain_, cell);
        build(mesh, loads, material.core, monitor);
        if (grid_.cubes.empty())
            return;
        solve(loads, material, monitor);
        recover(material, monitor);
        sure_ = sure_ && !movesTooFar(length(size), material);
    }

    Vec3 StressField::positionOf(std::size_t node) const
    {
        const Cell& c = grid_.nodes[node];
        return voxels_.origin + Vec3{static_cast<double>(c[0]), static_cast<double>(c[1]), static_cast<double>(c[2])} * voxels_.cell;
    }

    Vec3 StressField::positionOf(const Piece& piece) const
    {
        return positionOf(grid_.corners[piece.cube][0]) + CubeElement::middleOf(piece.third) * voxels_.cell;
    }

    StressField::Piece StressField::nearestPiece(const Vec3& p) const
    {
        Piece  best;
        double distance = std::numeric_limits<double>::infinity();
        for (std::uint32_t cube = 0; cube < grid_.cubes.size(); ++cube)
            for (std::size_t third = 0; third < CubeElement::kThirds; ++third)
                if (isSolid(thirds_[cube], third))
                    if (const Vec3 away = positionOf(Piece{cube, third}) - p; dot(away, away) < distance)
                    {
                        distance = dot(away, away);
                        best     = {cube, third};
                    }
        return best;
    }

    std::vector<StressField::Piece> StressField::patchAround(const Vec3& p) const
    {
        const Piece        closest = nearestPiece(p);
        const Vec3         middle  = positionOf(closest);
        const Cell         home    = grid_.cubes[closest.cube];
        const double       radius  = kPatch * grain_;
        const auto         reach   = static_cast<std::int32_t>(std::ceil(radius / voxels_.cell));
        std::vector<Piece> found;
        for (std::int32_t z = -reach; z <= reach; ++z)
            for (std::int32_t y = -reach; y <= reach; ++y)
                for (std::int32_t x = -reach; x <= reach; ++x)
                {
                    const auto cube = grid_.cubeAt(home + Cell{x, y, z});
                    for (std::size_t third = 0; third < CubeElement::kThirds && cube != kNone; ++third)
                        if (const Vec3 away = positionOf(Piece{cube, third}) - middle; isSolid(thirds_[cube], third) && dot(away, away) <= radius * radius)
                            found.push_back({cube, third});
                }
        return found;
    }

    std::vector<StressField::Piece> StressField::base(const Vec3& down) const
    {
        // What has nothing under it, and ends close to the lowest there is.
        struct End
        {
            Piece  piece;
            double depth = 0.0; // down to where the solid ends there
        };

        const double     side    = voxels_.cell / 3.0;
        double           lowest  = -std::numeric_limits<double>::infinity();
        double           highest = std::numeric_limits<double>::infinity();
        std::vector<End> ends;
        for (std::uint32_t cube = 0; cube < grid_.cubes.size(); ++cube)
            for (std::size_t third = 0; third < CubeElement::kThirds; ++third)
            {
                if (!isSolid(thirds_[cube], third))
                    continue;
                const Vec3   p     = positionOf(Piece{cube, third});
                const double depth = dot(p, down);
                highest            = std::min(highest, depth);
                const float under  = fullAt(p + down * side);
                if (under >= kSolid)
                    continue;
                ends.push_back({.piece = {cube, third}, .depth = depth + (static_cast<double>(thirds_[cube].at(third) + under) - 0.5) * side});
                lowest = std::max(lowest, ends.back().depth);
            }
        const double layer = std::max(0.5 * side * (std::abs(down.x) + std::abs(down.y) + std::abs(down.z)), kUneven * (lowest - highest));
        std::erase_if(ends, [&](const End& end) { return end.depth < lowest - layer; });
        std::vector<Piece> found(ends.size());
        std::ranges::transform(ends, found.begin(), &End::piece);
        return found;
    }

    void StressField::hold(const Loads& loads)
    {
        springOf_.assign(grid_.cubes.size(), kNone);
        springs_.clear();
        if (grid_.cubes.empty())
            return;
        std::map<std::uint32_t, Fill> held; // of each cube, the thirds that are
        for (const Vec3& p : loads.held)
            for (const Piece& piece : patchAround(p))
                held[piece.cube].at(piece.third) = thirds_[piece.cube].at(piece.third);
        for (const auto& [cube, thirds] : held)
        {
            springOf_[cube] = static_cast<std::uint32_t>(springs_.size());
            springs_.push_back(CubeElement::hold(thirds, kHeld));
        }
        if (!loads.held.empty())
            return;
        for (const auto& [cube, third] : base(loads.down))
        {
            if (springOf_[cube] == kNone)
            {
                springOf_[cube] = static_cast<std::uint32_t>(springs_.size());
                springs_.emplace_back();
            }
            CubeElement::holdEnd(springs_[springOf_[cube]], third, thirds_[cube].at(third), loads.down, kHeld);
        }
    }

    std::vector<char> StressField::reachedFromHeld() const
    {
        // Through whole faces: cubes that share an edge would hinge on it.
        std::vector<char>          reached(grid_.cubes.size(), 0);
        std::vector<std::uint32_t> next;
        for (std::uint32_t cube = 0; cube < reached.size(); ++cube)
            if (springOf_[cube] != kNone)
            {
                reached[cube] = 1;
                next.push_back(cube);
            }
        while (!next.empty())
        {
            const Cell c = grid_.cubes[next.back()];
            next.pop_back();
            for (std::size_t axis = 0; axis < 3; ++axis)
                for (const std::int32_t way : {-1, 1})
                {
                    Cell other = c;
                    other[axis] += way;
                    if (const auto cube = grid_.cubeAt(other); cube != kNone && reached[cube] == 0)
                    {
                        reached[cube] = 1;
                        next.push_back(cube);
                    }
                }
        }
        return reached;
    }

    template <typename Full>
    std::array<CubeElement::Eighths, CubeElement::kThirds> StressField::eighthsOf(std::size_t cube, const Full& full) const
    {
        // The thirds of the cube, and those around it.
        Nearby                        nearby{};
        const Cell&                   home = grid_.cubes[cube];
        std::array<std::uint32_t, 27> cubes{};
        for (std::int32_t i = 0; i < 27; ++i)
            cubes.at(static_cast<std::size_t>(i)) = grid_.cubeAt(home + Cell{i % 3 - 1, i / 3 % 3 - 1, i / 9 - 1});
        for (std::size_t i = 0; i < nearby.size(); ++i)
        {
            const std::size_t x = i % kSide + 2;
            const std::size_t y = i / kSide % kSide + 2;
            const std::size_t z = i / kSide / kSide + 2;
            if (const auto other = cubes.at(x / 3 + y / 3 * 3 + z / 3 * 9); other != kNone)
                nearby.at(i) = full(other, x % 3 + y % 3 * 3 + z % 3 * 9);
        }

        std::array<CubeElement::Eighths, CubeElement::kThirds> eighths{};
        for (std::size_t third = 0; third < CubeElement::kThirds; ++third)
        {
            const std::size_t middle = (third % 3 + 1) + (third / 3 % 3 + 1) * kSide + (third / 9 + 1) * kSide * kSide;
            const float       share  = nearby.at(middle);
            auto&             shares = eighths.at(third);
            if (share <= 0.0F || share >= kFull)
                shares.fill(share);
            else
                shares = fullestThatWay(share, fullerWay(nearby, middle));
        }
        return eighths;
    }

    CubeElement::Content StressField::contentOf(std::size_t cube) const
    {
        CubeElement::Content content;
        content.plastic = eighthsOf(cube, [&](std::uint32_t other, std::size_t third) { return thirds_[other][third]; });
        if (solid_[cube] == thirds_[cube])
            return content;
        content.core = eighthsOf(cube, [&](std::uint32_t other, std::size_t third) { return std::max(thirds_[other][third] - solid_[other][third], 0.0F); });
        for (std::size_t third = 0; third < CubeElement::kThirds; ++third)
            for (std::size_t i = 0; i < 8; ++i)
            {
                float& plastic = content.plastic[third][i]; // all there is, so far
                float& core    = content.core[third][i];
                core           = std::min(core, plastic);
                plastic -= core;
            }
        return content;
    }

    void StressField::cutCubes(const Monitor& monitor)
    {
        // Walls along the grid are cut the same way all along, and most of the inside is the same: once is enough.
        constexpr float            kLevels = 1023.0F;
        std::vector<std::uint64_t> marks(grid_.cubes.size());
        forNodes(monitor, marks.size(), [&](std::size_t first, std::size_t last) {
            for (std::size_t cube = first; cube < last; ++cube)
            {
                std::uint64_t mark = 14695981039346656037ULL; // FNV-1a
                for (Fill* fill : {&thirds_[cube], &solid_[cube]})
                    for (float& share : *fill)
                    {
                        const float level = std::round(share * kLevels);
                        share             = level / kLevels;
                        mark              = (mark ^ static_cast<std::uint64_t>(level)) * 1099511628211ULL;
                    }
                marks[cube] = mark;
            }
        });
        std::unordered_map<std::uint64_t, std::uint32_t> known; // the first cube of each
        std::vector<std::uint32_t>                       unlike;
        matrixOf_.resize(grid_.cubes.size());
        known.reserve(grid_.cubes.size());
        for (std::uint32_t cube = 0; cube < grid_.cubes.size(); ++cube)
        {
            const auto first = known.emplace(marks[cube], cube).first->second;
            if (first != cube && thirds_[first] == thirds_[cube] && solid_[first] == solid_[cube])
            {
                matrixOf_[cube] = matrixOf_[first];
                continue;
            }
            matrixOf_[cube] = static_cast<std::uint32_t>(unlike.size());
            unlike.push_back(cube);
        }
        matrices_.resize(unlike.size());
        forNodes(monitor, unlike.size(), [&](std::size_t first, std::size_t last) {
            for (std::size_t i = first; i < last; ++i)
                matrices_[i] = element_.matrixOf(contentOf(unlike[i]));
        });
    }

    float StressField::fullAt(const Vec3& place) const
    {
        const Vec3 p = (place - voxels_.origin) * (1.0 / voxels_.cell);
        const Cell c{static_cast<std::int32_t>(std::floor(p.x)), static_cast<std::int32_t>(std::floor(p.y)), static_cast<std::int32_t>(std::floor(p.z))};
        const auto cube = grid_.cubeAt(c);
        const auto part = [](double whole, std::int32_t cell) { return static_cast<std::size_t>(std::clamp((whole - cell) * 3.0, 0.0, 2.0)); };
        return cube == kNone ? 0.0F : thirds_[cube].at(part(p.x, c[0]) + 3 * part(p.y, c[1]) + 9 * part(p.z, c[2]));
    }

    double StressField::shareWithin(double thickness, const Vec3& third, const Vec3& way, double full) const
    {
        const double side  = voxels_.cell / 3.0;
        double       depth = 0.0; // of solid between this third and the outside
        for (double step = 1.0; depth < thickness; ++step)
        {
            const auto next = static_cast<double>(fullAt(third + way * (step * side)));
            depth += next * side;
            if (next < static_cast<double>(kFull))
                break;
        }
        return std::clamp((thickness - depth) / (full * side), 0.0, 1.0);
    }

    void StressField::hollow(const Core& core, const Vec3& down, const Monitor& monitor)
    {
        solid_   = thirds_;
        plastic_ = std::min(core.plastic, 1.0);
        if (core.isSolid())
            return;
        // Around the model as it stands, eight ways: as far as the nearest wall, within a tenth.
        constexpr std::size_t   kWays = 8;
        const Vec3              aside = cross(down, std::abs(down.z) < 0.9 ? Vec3{0.0, 0.0, 1.0} : Vec3{1.0, 0.0, 0.0});
        const Vec3              x     = aside * (1.0 / length(aside));
        const Vec3              y     = cross(down, x);
        std::array<Vec3, kWays> ways;
        for (std::size_t i = 0; i < kWays; ++i)
        {
            const double angle = 2.0 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(kWays);
            ways.at(i)         = x * std::cos(angle) + y * std::sin(angle);
        }
        const auto solidAt = [&](const Vec3& p, double full) {
            const double caps = std::max(shareWithin(core.caps, p, down, full), shareWithin(core.caps, p, down * -1.0, full));
            double       wall = 0.0;
            for (std::size_t i = 0; i < kWays && wall < 1.0 && caps < 1.0; ++i)
                wall = std::max(wall, shareWithin(core.walls, p, ways.at(i), full));
            return 1.0 - (1.0 - caps) * (1.0 - wall);
        };
        forNodes(monitor, grid_.cubes.size(), [&](std::size_t first, std::size_t last) {
            for (std::size_t cube = first; cube < last; ++cube)
                for (std::size_t third = 0; third < CubeElement::kThirds; ++third)
                    if (const float full = thirds_[cube].at(third); full > 0.0F)
                        solid_[cube].at(third) = full * static_cast<float>(solidAt(positionOf(Piece{static_cast<std::uint32_t>(cube), third}), static_cast<double>(full)));
        });
        if (core.plastic <= 0.0) // there is nothing to be strained
            thirds_ = solid_;
    }

    void StressField::build(const Mesh& mesh, const Loads& loads, const Core& core, const Monitor& monitor)
    {
        std::vector<char> isKept(voxels_.count());
        std::ranges::transform(voxels_.filled, isKept.begin(), [](float full) { return full >= kLeastFull ? 1 : 0; });
        grid_   = CubeGrid::of(voxels_.size, isKept);
        thirds_ = voxels_.thirdsOf(mesh, grid_.cubeIn, grid_.cubes.size(), monitor);
        hold(loads);
        monitor.check();

        const std::vector<char> reached = reachedFromHeld();
        double                  left    = 0.0;
        double                  all     = 0.0;
        for (std::size_t cube = 0; cube < reached.size(); ++cube)
        {
            const std::size_t place = voxels_.index(grid_.cubes[cube]);
            isKept[place]           = reached[cube];
            all += static_cast<double>(voxels_.filled[place]);
            left += reached[cube] != 0 ? 0.0 : static_cast<double>(voxels_.filled[place]);
        }
        loose_ = left > 0.01 * all;
        if (left > 0.0)
        {
            const CubeGrid before = std::exchange(grid_, CubeGrid::of(voxels_.size, isKept));
            const auto     known  = std::exchange(thirds_, std::vector<Fill>(grid_.cubes.size()));
            std::ranges::transform(grid_.cubes, thirds_.begin(), [&](const Cell& c) { return known[before.cubeAt(c)]; });
            hold(loads);
        }
        hollow(core, loads.down, monitor);
        if (core.plastic <= 0.0)
            hold(loads); // by what there is
        cutCubes(monitor);

        around_.resize(grid_.nodes.size());
        forNodes(monitor, around_.size(), [&](std::size_t first, std::size_t last) {
            for (std::size_t n = first; n < last; ++n)
                for (std::size_t corner = 0; corner < 8; ++corner)
                    around_[n][corner] = grid_.cubeAt(grid_.nodes[n] - cornerOf(corner));
        });
    }

    std::vector<Vec3> StressField::forcesOf(const Loads& loads, const Material& material)
    {
        std::vector<Vec3> force(grid_.nodes.size());
        std::vector<char> isTouched(grid_.cubes.size());
        std::ranges::transform(springOf_, isTouched.begin(), [](std::uint32_t spring) { return spring != kNone ? 1 : 0; });
        const auto push = [&](const Piece& piece, const Vec3& newtons) {
            const auto shares = CubeElement::sharesAt(CubeElement::middleOf(piece.third));
            for (std::size_t corner = 0; corner < 8; ++corner)
            {
                Vec3& there = force[grid_.corners[piece.cube][corner]];
                there       = there + newtons * shares[corner];
            }
        };
        for (const Force& f : loads.forces)
        {
            const auto        pieces = patchAround(f.at);
            std::vector<Vec3> places;
            places.reserve(pieces.size());
            std::ranges::transform(pieces, std::back_inserter(places), [&](const Piece& piece) { return positionOf(piece); });
            const auto shares = spread(f.newtons, f.at, places);
            for (std::size_t i = 0; i < pieces.size(); ++i)
            {
                push(pieces[i], shares[i]);
                isTouched[pieces[i].cube] = 1;
            }
        }
        touched_.assign(grid_.nodes.size(), 0);
        for (std::size_t cube = 0; cube < grid_.cubes.size(); ++cube)
            if (isTouched[cube] != 0)
                for (const auto node : grid_.corners[cube])
                    touched_[node] = 1;
        if (loads.weight)
        {
            const Vec3 perPiece = loads.down * (material.density * kGravity * voxels_.cell * voxels_.cell * voxels_.cell / static_cast<double>(CubeElement::kThirds));
            for (std::uint32_t cube = 0; cube < grid_.cubes.size(); ++cube)
                for (std::size_t third = 0; third < CubeElement::kThirds; ++third)
                    push({cube, third}, perPiece * (static_cast<double>(solid_[cube].at(third)) + plastic_ * static_cast<double>(thirds_[cube].at(third) - solid_[cube].at(third))));
        }
        return force;
    }

    void StressField::solve(const Loads& loads, const Material& material, const Monitor& monitor)
    {
        // Conjugate gradients, for a stiffness of 1.
        stiffness_                = material.stiffness * voxels_.cell;
        const std::size_t count   = grid_.nodes.size();
        std::vector<Vec3> left    = forcesOf(loads, material); // to be balanced
        const double      all     = dotOf(monitor, left, left);
        const double      allowed = kPrecision * kPrecision * all;
        const Multigrid   grids(grid_, {.matrices = matrices_, .matrixOf = matrixOf_, .springs = springs_, .springOf = springOf_}, monitor);
        std::vector<Vec3> better(count);
        std::vector<Vec3> pushed(count);
        moved_.assign(count, {});
        grids.guess(left, better);
        std::vector<Vec3> way   = better;
        double            along = dotOf(monitor, left, better);
        double            rest  = all;
        for (steps_ = 0; steps_ < kMostSteps && along > 0.0 && rest > allowed; ++steps_)
        {
            monitor.check();
            grids.apply(way, pushed);
            const double bend = dotOf(monitor, way, pushed);
            if (!(bend > 0.0))
                break;
            const double step = along / bend;
            forNodes(monitor, count, [&](std::size_t first, std::size_t last) {
                for (std::size_t n = first; n < last; ++n)
                {
                    moved_[n] = moved_[n] + way[n] * step;
                    left[n]   = left[n] - pushed[n] * step;
                }
            });
            grids.guess(left, better);
            const double after = dotOf(monitor, left, better);
            const double turn  = after / along;
            along              = after;
            rest               = dotOf(monitor, left, left);
            forNodes(monitor, count, [&](std::size_t first, std::size_t last) {
                for (std::size_t n = first; n < last; ++n)
                    way[n] = better[n] + way[n] * turn;
            });
        }
        std::ranges::transform(moved_, moved_.begin(), [&](const Vec3& move) { return move * (1.0 / stiffness_); });
        sure_ = rest <= kSure * kSure * all;
    }

    bool StressField::movesTooFar(double size, const Material& material) const
    {
        // Under these loads, or those that would break it if they are more: what is sturdy does not move far before that.
        const double share = worst_ > material.betweenLayers ? material.betweenLayers / worst_ : 1.0;
        return std::ranges::any_of(grid_.corners, [&](const auto& nodes) { // cubes as a whole: corners out of the solid say little
            const Vec3 sum = std::accumulate(nodes.begin(), nodes.end(), Vec3{}, [&](const Vec3& all, std::uint32_t node) { return all + moved_[node]; });
            return !(share * length(sum) / 8.0 <= kMostMoved * size);
        });
    }

    void StressField::recover(const Material& material, const Monitor& monitor)
    {
        // Stresses are best known inside of cubes, and wander where little of one is solid. At each node, those of the solid around it
        // are fitted, the stiffer and the closer the more (Zienkiewicz and Zhu's patches): sides come out as they are, whatever way the grid cuts them.
        constexpr float   kWalls = 0.05F; // of a third: there are some
        const double      scale  = material.stiffness / voxels_.cell;
        const double      soft   = material.core.isSolid() ? 1.0 : material.core.stiffness.share(material.poisson);
        std::vector<Fit>  fits(grid_.nodes.size());
        std::vector<char> isInside(grid_.nodes.size(), 1);
        grid_.forSlabs(monitor, [&](std::size_t first, std::size_t last) {
            for (std::size_t c = first; c < last; ++c)
            {
                const auto                               stresses = element_.stressesIn(contentOf(c), gathered(moved_, grid_.corners[c]));
                const bool                               hasWalls = std::ranges::any_of(solid_[c], [](float share) { return share >= kWalls; });
                std::array<double, CubeElement::kThirds> stiff{};
                std::ranges::transform(solid_[c], thirds_[c], stiff.begin(), [soft](float solid, float all) { return static_cast<double>(solid) + soft * static_cast<double>(all - solid); });
                for (std::size_t corner = 0; corner < 8; ++corner)
                {
                    const auto node = grid_.corners[c][corner];
                    if (hasWalls)
                        isInside[node] = 0;
                    addAround(fits[node], corner, stresses, stiff);
                }
            }
        });
        stress_.assign(grid_.nodes.size(), {});
        forNodes(monitor, stress_.size(), [&](std::size_t first, std::size_t last) {
            for (std::size_t n = first; n < last; ++n)
            {
                stress_[n] = fits[n].atPoint() * scale;
                if (isInside[n] != 0)
                    stress_[n] = stress_[n] * element_.effortOfCore(stress_[n], plastic_);
            }
        });
        smoothTouched();
        findHighest(monitor);
    }

    void StressField::forNeighbours(std::size_t node, const std::function<void(std::uint32_t)>& body) const
    {
        for (const Cell& step : {Cell{1, 0, 0}, Cell{-1, 0, 0}, Cell{0, 1, 0}, Cell{0, -1, 0}, Cell{0, 0, 1}, Cell{0, 0, -1}})
            if (const auto other = grid_.nodeAt(grid_.nodes[node] + step); other != kNone)
                body(other);
    }

    std::vector<std::uint32_t> StressField::widenTouched(int rings)
    {
        std::vector<std::uint32_t> ring;
        std::vector<std::uint32_t> all;
        std::ranges::copy_if(numbered<std::uint32_t>(touched_.size()), std::back_inserter(ring), [&](std::uint32_t n) { return touched_[n] != 0; });
        for (int step = 0; step < rings; ++step)
        {
            all.insert(all.end(), ring.begin(), ring.end());
            std::vector<std::uint32_t> next;
            for (const auto n : ring)
                forNeighbours(n, [&](std::uint32_t other) {
                    if (touched_[other] == 0)
                    {
                        touched_[other] = 1;
                        next.push_back(other);
                    }
                });
            ring = std::move(next);
        }
        all.insert(all.end(), ring.begin(), ring.end());
        return all;
    }

    std::optional<Tensor> StressField::stressAround(std::uint32_t node, const std::vector<char>& known) const
    {
        Tensor sum{};
        int    count = 0;
        forNeighbours(node, [&](std::uint32_t other) {
            if (known[other] != 0)
            {
                sum = sum + stress_[other];
                ++count;
            }
        });
        return count > 0 ? std::optional(sum * (1.0 / count)) : std::nullopt;
    }

    void StressField::smoothTouched()
    {
        // How a load is spread only matters near it (Saint-Venant): what is found there depends on a guess.
        auto all = widenTouched(static_cast<int>(std::lround(kSpread * grain_ / voxels_.cell)));

        // From the outside in, each takes after those around it that are known.
        std::vector<char> known(touched_.size(), 0);
        for (std::size_t n = 0; n < known.size(); ++n)
            known[n] = touched_[n] == 0 ? 1 : 0;
        while (!all.empty())
        {
            std::vector<std::pair<std::uint32_t, Tensor>> found;
            std::vector<std::uint32_t>                    left;
            for (const auto n : all)
            {
                if (const auto stress = stressAround(n, known))
                    found.emplace_back(n, *stress);
                else
                    left.push_back(n);
            }
            if (found.empty())
                return; // loads everywhere: what was worked out will have to do
            for (const auto& [n, stress] : found)
            {
                stress_[n] = stress;
                known[n]   = 1;
            }
            all = std::move(left);
        }
    }

    template <typename Body>
    void StressField::forSolidPoints(std::size_t cube, const Body& body) const
    {
        const Vec3 origin = positionOf(grid_.corners[cube][0]);
        for (std::size_t third = 0; third < CubeElement::kThirds; ++third)
        {
            const float full   = thirds_[cube].at(third);
            const Vec3  middle = CubeElement::middleOf(third);
            if (full >= kFull) // all of it is, up to its corners
                for (std::size_t corner = 0; corner < 8; ++corner)
                {
                    const Cell off = cornerOf(corner);
                    body(origin + (middle + Vec3{off[0] - 0.5, off[1] - 0.5, off[2] - 0.5} * (1.0 / 3.0)) * voxels_.cell);
                }
            else if (isSolid(thirds_[cube], third))
                body(origin + middle * voxels_.cell);
        }
    }

    void StressField::findHighest(const Monitor& monitor)
    {
        most_.assign(grid_.cubes.size(), 0.0);
        where_.assign(grid_.cubes.size(), {});
        forNodes(monitor, most_.size(), [&](std::size_t first, std::size_t last) {
            for (std::size_t c = first; c < last; ++c)
                forSolidPoints(c, [&](const Vec3& p) {
                    if (const double stress = at(p); stress > most_[c])
                    {
                        most_[c]  = stress;
                        where_[c] = p;
                    }
                });
        });
        for (std::size_t c = 0; c < most_.size(); ++c)
            if (most_[c] > worst_ && std::ranges::none_of(grid_.corners[c], [&](std::uint32_t node) { return touched_[node] != 0; }))
            {
                worst_   = most_[c];
                worstAt_ = where_[c];
            }
    }

    template <typename Value>
    std::optional<Value> StressField::meanAround(const std::vector<Value>& values, const Cell& cube, const Vec3& share, std::int32_t reach) const
    {
        Value  sum{};
        double weights = 0.0;
        for (std::int32_t z = -reach; z <= 1 + reach; ++z)
            for (std::int32_t y = -reach; y <= 1 + reach; ++y)
                for (std::int32_t x = -reach; x <= 1 + reach; ++x)
                    if (const auto node = grid_.nodeAt(cube + Cell{x, y, z}); node != kNone)
                    {
                        const Vec3   away{static_cast<double>(x) - share.x, static_cast<double>(y) - share.y, static_cast<double>(z) - share.z};
                        const double weight = reach == 0 ? (1.0 - std::abs(away.x)) * (1.0 - std::abs(away.y)) * (1.0 - std::abs(away.z)) + 1e-9
                                                         : 1.0 / (dot(away, away) + 1e-3);
                        sum                 = sum + values[node] * weight;
                        weights += weight;
                    }
        return weights > 0.0 ? std::optional<Value>(sum * (1.0 / weights)) : std::nullopt;
    }

    template <typename Value>
    Value StressField::interpolated(const std::vector<Value>& values, const Vec3& p) const
    {
        if (values.empty())
            return {};
        const Vec3 in = (p - voxels_.origin) * (1.0 / voxels_.cell);
        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            constexpr double kAround = 3.0; // cubes: further, there is nothing
            const bool       isNear  = in[axis] > -kAround && in[axis] < static_cast<double>(voxels_.size[axis]) + kAround;
            if (!isNear)
                return {};
        }
        const Vec3 low{std::floor(in.x), std::floor(in.y), std::floor(in.z)};
        const Cell cube{static_cast<std::int32_t>(low.x), static_cast<std::int32_t>(low.y), static_cast<std::int32_t>(low.z)};
        // The nodes there are, by how close they are. A surface is often in a cube too empty to be kept: then those around.
        for (const std::int32_t reach : {0, 1, 2})
            if (const auto mean = meanAround(values, cube, in - low, reach))
                return *mean;
        return {};
    }

    double StressField::at(const Vec3& p) const
    {
        return vonMises(interpolated(stress_, p));
    }

    double StressField::around(const Vec3& p) const
    {
        // The highest in each cube around counts the less the further it is: cubes would show else.
        constexpr double       kFar    = 1.5; // cubes
        constexpr std::int32_t kReach  = 2;
        double                 highest = at(p);
        const Vec3             in      = (p - voxels_.origin) * (1.0 / voxels_.cell);
        const Cell             home{static_cast<std::int32_t>(std::floor(in.x)), static_cast<std::int32_t>(std::floor(in.y)), static_cast<std::int32_t>(std::floor(in.z))};
        for (std::int32_t z = -kReach; z <= kReach; ++z)
            for (std::int32_t y = -kReach; y <= kReach; ++y)
                for (std::int32_t x = -kReach; x <= kReach; ++x)
                    if (const auto cube = grid_.cubeAt(home + Cell{x, y, z}); cube != kNone && most_[cube] > highest)
                    {
                        const Vec3 away = (where_[cube] - p) * (1.0 / (kFar * voxels_.cell));
                        highest         = std::max(highest, most_[cube] * (1.0 - dot(away, away)));
                    }
        return highest;
    }

    Vec3 StressField::displacementAt(const Vec3& p) const
    {
        return interpolated(moved_, p);
    }

    double StressField::worstAcross(std::size_t axis, double offset, const Box3& within) const
    {
        if (stress_.empty())
            return 0.0;
        const auto   layer = static_cast<std::int32_t>(std::clamp(std::floor((offset - voxels_.origin[axis]) / voxels_.cell), 0.0, static_cast<double>(voxels_.size[axis] - 1)));
        const double half  = voxels_.cell / 6.0; // of a third
        double       most  = 0.0;
        const auto   look  = [&](std::size_t cube) {
            forSolidPoints(cube, [&](Vec3 p) {
                p             = p + axisVector(axis) * (offset - p[axis]);
                bool isWithin = true;
                for (std::size_t other = 0; other < 3; ++other)
                    isWithin = isWithin && (other == axis || (p[other] >= within.min[other] - half && p[other] <= within.max[other] + half));
                if (isWithin)
                    most = std::max(most, at(p));
            });
        };
        const std::size_t u = (axis + 1) % 3;
        const std::size_t v = (axis + 2) % 3;
        Cell              c{};
        c[axis] = layer;
        for (c[u] = 0; c[u] < voxels_.size[u]; ++c[u])
            for (c[v] = 0; c[v] < voxels_.size[v]; ++c[v])
                if (const auto cube = grid_.cubeAt(c); cube != kNone)
                    look(cube);
        return most;
    }

    // What parts do to each other at the nodes they share: there, the forces of each one's cubes are what the others do to it. Between
    // more than two, they go through the faces they share, like currents through wires.
    class StressField::Border
    {
      public:
        using PairLoads = std::map<std::pair<std::size_t, std::size_t>, PartLoad>;

        Border(const StressField& field, std::span<const Mesh> parts, const Monitor& monitor)
            : field_(&field)
            , owner_(field.grid_.cubes.size(), kNone)
        {
            struct Shares
            {
                Voxels voxels;
                Cell   first{};
            };

            std::vector<Shares> shares(parts.size());
            monitor.forEach(parts.size(), [&](std::size_t p) {
                shares[p].voxels = field_->voxels_.over(bounds(parts[p], monitor), shares[p].first);
                shares[p].voxels.add(parts[p], monitor);
            });
            std::vector<float> most(field.grid_.cubes.size(), 0.0F);
            for (std::size_t p = 0; p < parts.size(); ++p)
                for (std::size_t i = 0; i < shares[p].voxels.count(); ++i)
                    if (const float full = shares[p].voxels.filled[i]; full > 0.0F)
                        if (const auto c = field_->grid_.cubeAt(shares[p].first + shares[p].voxels.cellAt(i)); c != kNone && full > most[c])
                        {
                            most[c]   = full;
                            owner_[c] = static_cast<std::uint32_t>(p);
                        }
            shareOut();
        }

        void add(std::size_t n, PairLoads& loads) const
        {
            const Meeting meeting = meetingAt(n);
            if (meeting.count < 2)
                return;
            std::array<Vec3, 8> force{}; // on each
            Vec3                total;
            for (std::size_t corner = 0; corner < 8; ++corner)
                if (meeting.whose[corner] < 8)
                {
                    const auto c                 = field_->around_[n][corner];
                    const auto forces            = CubeElement::forcesFor(field_->matrices_[field_->matrixOf_[c]], gathered(field_->moved_, field_->grid_.corners[c]));
                    const Vec3 f                 = Vec3{forces.at(3 * corner), forces.at(3 * corner + 1), forces.at(3 * corner + 2)} * field_->stiffness_;
                    force[meeting.whose[corner]] = force[meeting.whose[corner]] + f;
                    total                        = total + f;
                }
            const Table wires = wiresOf(meeting);
            const auto  level = levelsOf(force, total, wires, meeting.count);
            for (std::size_t i = 0; i < meeting.count; ++i)
                for (std::size_t j = 0; j < meeting.count; ++j)
                    if (meeting.parts[i] < meeting.parts[j])
                    {
                        auto& load = loads[{meeting.parts[i], meeting.parts[j]}];
                        load.part  = meeting.parts[i];
                        load.other = meeting.parts[j];
                        load.on.push_back({field_->positionOf(n), (level[i] - level[j]) * (wires[i][j] + kLeastWire)});
                    }
        }

      private:
        // Gives what no part fills to those around. Parts with their joints leave gaps, and the holes of dowels and magnets: what goes
        // through there has to be counted. Whose a cube is does not change what goes from one part to another, since each is in balance.
        void shareOut()
        {
            std::vector<std::uint32_t> reached;
            std::ranges::copy_if(std::views::iota(std::uint32_t{0}, static_cast<std::uint32_t>(owner_.size())), std::back_inserter(reached), [this](std::uint32_t c) { return owner_[c] != kNone; });
            if (reached.size() == owner_.size())
                return;
            for (std::size_t i = 0; i < reached.size(); ++i) // it grows meanwhile: the nearest first
                for (std::size_t axis = 0; axis < 3; ++axis)
                    for (const std::int32_t way : {-1, 1})
                    {
                        Cell beside = field_->grid_.cubes[reached[i]];
                        beside.at(axis) += way;
                        if (const auto c = field_->grid_.cubeAt(beside); c != kNone && owner_[c] == kNone)
                        {
                            owner_[c] = owner_[reached[i]];
                            reached.push_back(c);
                        }
                    }
        }

        using Table = std::array<std::array<double, 8>, 8>;

        static constexpr double kLeastWire = 1e-3; // so that everything is connected

        // The parts whose cubes share a node.
        struct Meeting
        {
            std::array<std::uint32_t, 8> parts{};
            std::array<std::size_t, 8>   whose{}; // the cube each corner is in: which of these, or 8
            std::size_t                  count = 0;
        };

        [[nodiscard]] Meeting meetingAt(std::size_t n) const
        {
            Meeting meeting;
            for (std::size_t corner = 0; corner < 8; ++corner)
            {
                const auto c          = field_->around_[n][corner];
                meeting.whose[corner] = 8;
                if (c == kNone || owner_[c] == kNone)
                    continue;
                const auto last       = meeting.parts.begin() + static_cast<std::ptrdiff_t>(meeting.count);
                meeting.whose[corner] = static_cast<std::size_t>(std::find(meeting.parts.begin(), last, owner_[c]) - meeting.parts.begin());
                if (meeting.whose[corner] == meeting.count)
                    meeting.parts[meeting.count++] = owner_[c];
            }
            return meeting;
        }

        // How many faces they share, two by two.
        [[nodiscard]] static Table wiresOf(const Meeting& meeting)
        {
            Table wires{};
            for (std::size_t corner = 0; corner < 8; ++corner)
                for (std::size_t axis = 0; axis < 3; ++axis)
                    if (const std::size_t other = corner ^ (std::size_t{1} << axis); corner < other && meeting.whose[corner] < 8 && meeting.whose[other] < 8 && meeting.whose[corner] != meeting.whose[other])
                    {
                        wires[meeting.whose[corner]][meeting.whose[other]] += 1.0;
                        wires[meeting.whose[other]][meeting.whose[corner]] += 1.0;
                    }
            return wires;
        }

        // The potential of each, the last one's being 0, from what is done to them and to all: Gauss-Jordan again.
        [[nodiscard]] static std::array<Vec3, 8> levelsOf(const std::array<Vec3, 8>& force, const Vec3& total, const Table& wires, std::size_t count)
        {
            const std::size_t   unknown = count - 1;
            Table               m{};
            std::array<Vec3, 8> level{};
            for (std::size_t i = 0; i < unknown; ++i)
            {
                level[i] = force[i] - total * (1.0 / static_cast<double>(count)); // what is applied there, shared out
                for (std::size_t j = 0; j < count; ++j)
                    if (j != i)
                    {
                        const double wire = wires[i][j] + kLeastWire;
                        m[i][i] += wire;
                        if (j < unknown)
                            m[i][j] -= wire;
                    }
            }
            eliminate(m, level, unknown);
            return level;
        }

        static void eliminate(Table& m, std::array<Vec3, 8>& level, std::size_t unknown)
        {
            for (std::size_t i = 0; i < unknown; ++i)
            {
                const double pivot = 1.0 / m[i][i];
                for (std::size_t j = 0; j < unknown; ++j)
                    m[i][j] *= pivot;
                level[i] = level[i] * pivot;
                for (std::size_t row = 0; row < unknown; ++row)
                    if (const double factor = row == i ? 0.0 : m[row][i]; factor != 0.0)
                    {
                        for (std::size_t j = 0; j < unknown; ++j)
                            m[row][j] -= factor * m[i][j];
                        level[row] = level[row] - level[i] * factor;
                    }
            }
        }

        const StressField*         field_;
        std::vector<std::uint32_t> owner_; // per cube, the part that fills it most
    };

    std::vector<PartLoad> StressField::between(std::span<const Mesh> parts, const Monitor& monitor) const
    {
        if (grid_.cubes.empty())
            return {};
        const Border      border(*this, parts, monitor);
        Border::PairLoads loads;
        for (std::size_t n = 0; n < grid_.nodes.size(); ++n)
            border.add(n, loads);
        std::vector<PartLoad> result;
        result.reserve(loads.size());
        for (auto& [pair, load] : loads)
            result.push_back(std::move(load));
        return result;
    }
} // namespace geometry::section
