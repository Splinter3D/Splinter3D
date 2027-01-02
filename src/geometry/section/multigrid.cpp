#include "geometry/section/multigrid.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace geometry::section
{
    namespace
    {
        constexpr std::size_t   kFewNodes   = 250; // solved whole: at the cube of their number
        constexpr std::size_t   kMostLevels = 10;
        constexpr std::size_t   kAtOnce     = 2048; // nodes, for a thread
        constexpr int           kSmoothings = 3;
        constexpr float         kSmoothed   = 0.2F;  // what is that stiff, over the stiffest, is left to the coarser grid
        constexpr int           kLooks      = 12;    // at how stiff the stiffest is
        constexpr float         kMargin     = 1.15F; // these come close to it from below
        constexpr std::uint32_t kNone       = CubeGrid::kNone;

        // Cholesky's: the lower half becomes what gives it back when multiplied by itself turned over. Directions nothing is known about are left at 0.
        void decompose(std::vector<double>& m, std::size_t size)
        {
            double largest = 0.0;
            for (std::size_t i = 0; i < size; ++i)
                largest = std::max(largest, m[i * size + i]);
            for (std::size_t i = 0; i < size; ++i)
            {
                double* const row = m.data() + i * size;
                for (std::size_t j = 0; j <= i; ++j)
                {
                    const double* const other = m.data() + j * size;
                    const double        sum   = row[j] - std::inner_product(row, row + j, other, 0.0);
                    if (j == i)
                        row[i] = sum > 1e-9 * largest ? std::sqrt(sum) : 0.0;
                    else
                        row[j] = other[j] > 0.0 ? sum / other[j] : 0.0;
                }
            }
        }
    } // namespace

    Multigrid::Multigrid(const CubeGrid& grid, const CubeSystem& system, const Monitor& monitor)
        : monitor_(&monitor)
    {
        addLevels(grid, system);
        factorCoarsest();
    }

    void Multigrid::addLevels(const CubeGrid& grid, const CubeSystem& system)
    {
        levels_.reserve(kMostLevels); // they point to one another
        levels_.emplace_back();
        levels_.back().grid   = &grid;
        levels_.back().system = system;
        while (levels_.size() < kMostLevels && levels_.back().grid->nodes.size() > kFewNodes)
        {
            monitor_->check();
            Level& fine    = levels_.back();
            Level& coarse  = levels_.emplace_back();
            coarse.ownGrid = fine.grid->coarser();
            coarse.grid    = &coarse.ownGrid;
            connect(fine, coarse);
            coarsen(fine, coarse);
        }
        for (Level& level : levels_)
        {
            findOwn(level);
            level.stiffest = stiffestOf(level);
        }
        work_.resize(levels_.size());
        for (std::size_t i = 0; i < levels_.size(); ++i)
        {
            const std::size_t count = levels_[i].grid->nodes.size();
            for (Lights* values : {&work_[i].force, &work_[i].moved, &work_[i].left, &work_[i].step, &work_[i].pushed})
                values->resize(count);
        }
    }

    void Multigrid::connect(Level& fine, Level& coarse)
    {
        const auto& from = *fine.grid;
        const auto& to   = *coarse.grid;
        fine.parents.resize(from.nodes.size());
        for (std::size_t n = 0; n < from.nodes.size(); ++n)
            for (std::size_t corner = 0; corner < 8; ++corner)
            {
                const auto  off         = cornerOf(corner); // the same one twice where it is on a corner of theirs
                const auto& c           = from.nodes[n];
                fine.parents[n][corner] = to.nodeAt({(c[0] + off[0]) / 2, (c[1] + off[1]) / 2, (c[2] + off[2]) / 2});
            }
        coarse.children.resize(to.nodes.size());
        for (std::size_t n = 0; n < to.nodes.size(); ++n)
            for (std::int32_t i = 0; i < 27; ++i)
            {
                const auto& c                                   = to.nodes[n];
                coarse.children[n][static_cast<std::size_t>(i)] = from.nodeAt({2 * c[0] + i % 3 - 1, 2 * c[1] + i / 3 % 3 - 1, 2 * c[2] + i / 9 - 1});
            }
    }

    template <typename Body>
    void Multigrid::forNodes(std::size_t count, const Body& body) const
    {
        const std::size_t runs = (count + kAtOnce - 1) / kAtOnce;
        const auto        run  = [&](std::size_t i) { body(i * kAtOnce, std::min(count, (i + 1) * kAtOnce)); };
        if (runs == 1)
            run(0);
        else
            monitor_->forEach(runs, run);
    }

    void Multigrid::coarsen(const Level& fine, Level& coarse) const
    {
        // What a cube does when it moves as the coarser one around it does, added up for the eight in it (Galerkin's way).
        const auto& from = *fine.grid;
        const auto& to   = *coarse.grid;
        coarse.ownMatrices.resize(to.cubes.size());
        coarse.ownMatrixOf.resize(to.cubes.size());
        for (std::size_t i = 0; i < to.cubes.size(); ++i)
            coarse.ownMatrixOf[i] = static_cast<std::uint32_t>(i);
        forNodes(to.cubes.size(), [&](std::size_t first, std::size_t last) {
            for (std::size_t cube = first; cube < last; ++cube)
            {
                CubeElement::Matrix sum{};
                for (std::size_t part = 0; part < 8; ++part)
                {
                    const auto  off   = cornerOf(part);
                    const auto& c     = to.cubes[cube];
                    const auto  child = from.cubeAt({2 * c[0] + off[0], 2 * c[1] + off[1], 2 * c[2] + off[2]});
                    if (child == kNone)
                        continue;
                    const auto& system = fine.system;
                    const auto  spring = system.springOf.empty() ? kNone : system.springOf[child];
                    CubeElement::addAsPart(sum, system.matrices[system.matrixOf[child]], spring == kNone ? nullptr : &system.springs[spring], part);
                }
                coarse.ownMatrices[cube] = sum;
            }
        });
        coarse.system = {.matrices = coarse.ownMatrices, .matrixOf = coarse.ownMatrixOf, .springs = {}, .springOf = {}};
    }

    void Multigrid::findOwn(Level& level) const
    {
        const auto&                        grid = *level.grid;
        std::vector<std::array<double, 9>> sums(grid.nodes.size());
        grid.forSlabs(*monitor_, [&](std::size_t first, std::size_t last) {
            for (std::size_t cube = first; cube < last; ++cube)
            {
                const auto& system = level.system;
                const auto& matrix = system.matrices[system.matrixOf[cube]];
                const auto  spring = system.springOf.empty() ? kNone : system.springOf[cube];
                for (std::size_t corner = 0; corner < 8; ++corner)
                {
                    auto& sum = sums[grid.corners[cube][corner]];
                    for (std::size_t i = 0; i < 9; ++i)
                        sum[i] += static_cast<double>(matrix[CubeElement::blockOf(corner, corner) + i]);
                    if (spring != kNone)
                        for (const std::size_t i : {0U, 4U, 8U})
                            sum[i] += system.springs[spring][corner][corner];
                }
            }
        });
        level.own.resize(grid.nodes.size());
        forNodes(grid.nodes.size(), [&](std::size_t first, std::size_t last) {
            for (std::size_t n = first; n < last; ++n)
            {
                const auto&  m = sums[n];
                const Vec3   u{m[0], m[3], m[6]};
                const Vec3   v{m[1], m[4], m[7]};
                const Vec3   w{m[2], m[5], m[8]};
                const double volume = dot(u, cross(v, w));
                const Vec3   a      = cross(v, w) * (1.0 / volume);
                const Vec3   b      = cross(w, u) * (1.0 / volume);
                const Vec3   c      = cross(u, v) * (1.0 / volume);
                level.own[n]        = {static_cast<float>(a.x), static_cast<float>(a.y), static_cast<float>(a.z), static_cast<float>(b.x), static_cast<float>(b.y),
                                       static_cast<float>(b.z), static_cast<float>(c.x), static_cast<float>(c.y), static_cast<float>(c.z)};
            }
        });
    }

    float Multigrid::stiffestOf(const Level& level) const
    {
        // What repeated pushes end up as, from a start that has a bit of everything.
        const std::size_t count = level.grid->nodes.size();
        Lights            way(count);
        Lights            pushed(count);
        std::uint32_t     seed = 1;
        const auto        next = [&] {
            seed = seed * 1664525U + 1013904223U;
            return static_cast<float>(seed >> 8U) / 16777216.0F - 0.5F;
        };
        std::ranges::generate(way, [&] { return Light{next(), next(), next()}; });
        double highest = 1.0;
        for (int look = 0; look < kLooks; ++look)
        {
            applyLight(level, way, pushed);
            std::vector<double> sums((count + kAtOnce - 1) / kAtOnce, 0.0);
            forNodes(count, [&](std::size_t first, std::size_t last) {
                double sum = 0.0;
                for (std::size_t n = first; n < last; ++n)
                {
                    const Block& m = level.own[n];
                    const Light& f = pushed[n];
                    way[n]         = {m[0] * f.x + m[1] * f.y + m[2] * f.z, m[3] * f.x + m[4] * f.y + m[5] * f.z, m[6] * f.x + m[7] * f.y + m[8] * f.z};
                    sum += static_cast<double>(way[n].x * way[n].x + way[n].y * way[n].y + way[n].z * way[n].z);
                }
                sums[first / kAtOnce] = sum;
            });
            const double size = std::sqrt(std::accumulate(sums.begin(), sums.end(), 0.0));
            if (look > 0)
                highest = size;
            const auto by = static_cast<float>(1.0 / std::max(size, 1e-30));
            std::ranges::transform(way, way.begin(), [by](const Light& w) { return Light{w.x * by, w.y * by, w.z * by}; });
        }
        return static_cast<float>(highest) * kMargin;
    }

    void Multigrid::factorCoarsest()
    {
        const Level& last = levels_.back();
        size_             = 3 * last.grid->nodes.size();
        coarsest_.assign(size_ * size_, 0.0);
        for (std::size_t cube = 0; cube < last.grid->cubes.size(); ++cube)
        {
            const auto& nodes  = last.grid->corners[cube];
            const auto& matrix = last.system.matrices[last.system.matrixOf[cube]];
            const auto  spring = last.system.springOf.empty() ? kNone : last.system.springOf[cube];
            for (std::size_t a = 0; a < 8; ++a)
                for (std::size_t b = 0; b < 8; ++b)
                    for (std::size_t i = 0; i < 9; ++i)
                    {
                        const std::size_t at   = a <= b ? CubeElement::blockOf(a, b) + i : CubeElement::blockOf(b, a) + i % 3 * 3 + i / 3;
                        const double      held = spring != kNone && i % 4 == 0 ? last.system.springs[spring][a][b] : 0.0;
                        coarsest_[(3 * static_cast<std::size_t>(nodes[a]) + i / 3) * size_ + 3 * static_cast<std::size_t>(nodes[b]) + i % 3] += static_cast<double>(matrix[at]) + held;
                    }
        }
        decompose(coarsest_, size_);
    }

    void Multigrid::solveCoarsest(Work& work) const
    {
        std::vector<double> x(size_);
        for (std::size_t n = 0; n < work.force.size(); ++n)
        {
            x[3 * n]     = static_cast<double>(work.force[n].x);
            x[3 * n + 1] = static_cast<double>(work.force[n].y);
            x[3 * n + 2] = static_cast<double>(work.force[n].z);
        }
        for (std::size_t i = 0; i < size_; ++i)
        {
            const double* const row = coarsest_.data() + i * size_;
            double              sum = x[i];
            for (std::size_t k = 0; k < i; ++k)
                sum -= row[k] * x[k];
            x[i] = row[i] > 0.0 ? sum / row[i] : 0.0;
        }
        for (std::size_t i = size_; i-- > 0;)
        {
            const double* const row = coarsest_.data() + i * size_;
            x[i]                    = row[i] > 0.0 ? x[i] / row[i] : 0.0;
            for (std::size_t k = 0; k < i; ++k)
                x[k] -= row[k] * x[i];
        }
        for (std::size_t n = 0; n < work.moved.size(); ++n)
            work.moved[n] = {static_cast<float>(x[3 * n]), static_cast<float>(x[3 * n + 1]), static_cast<float>(x[3 * n + 2])};
    }

    void Multigrid::applyLight(const Level& level, const Lights& moved, Lights& forces) const
    {
        const auto& grid = *level.grid;
        std::ranges::fill(forces, Light{});
        grid.forSlabs(*monitor_, [&](std::size_t first, std::size_t last) {
            for (std::size_t cube = first; cube < last; ++cube)
            {
                const auto&           nodes = grid.corners[cube];
                std::array<float, 24> x{};
                std::array<float, 24> y{};
                for (std::size_t corner = 0; corner < 8; ++corner)
                {
                    const Light& v    = moved[nodes[corner]];
                    x[3 * corner]     = v.x;
                    x[3 * corner + 1] = v.y;
                    x[3 * corner + 2] = v.z;
                }
                CubeElement::addForces(level.system.matrices[level.system.matrixOf[cube]], x, y);
                if (const auto spring = level.system.springOf.empty() ? kNone : level.system.springOf[cube]; spring != kNone)
                    CubeElement::addSprings(level.system.springs[spring], x, y);
                for (std::size_t corner = 0; corner < 8; ++corner)
                {
                    Light& f = forces[nodes[corner]];
                    f.x += y[3 * corner];
                    f.y += y[3 * corner + 1];
                    f.z += y[3 * corner + 2];
                }
            }
        });
    }

    void Multigrid::apply(const std::vector<Vec3>& moved, std::vector<Vec3>& forces) const
    {
        const Level& level = levels_.front();
        const auto&  grid  = *level.grid;
        std::ranges::fill(forces, Vec3{});
        grid.forSlabs(*monitor_, [&](std::size_t first, std::size_t last) {
            for (std::size_t cube = first; cube < last; ++cube)
            {
                const auto&        nodes = grid.corners[cube];
                CubeElement::Moves x{};
                for (std::size_t corner = 0; corner < 8; ++corner)
                {
                    const Vec3& v     = moved[nodes[corner]];
                    x[3 * corner]     = v.x;
                    x[3 * corner + 1] = v.y;
                    x[3 * corner + 2] = v.z;
                }
                auto y = CubeElement::forcesFor(level.system.matrices[level.system.matrixOf[cube]], x);
                if (const auto spring = level.system.springOf[cube]; spring != kNone)
                    CubeElement::addSprings(level.system.springs[spring], x, y);
                for (std::size_t corner = 0; corner < 8; ++corner)
                {
                    Vec3& f = forces[nodes[corner]];
                    f       = f + Vec3{y[3 * corner], y[3 * corner + 1], y[3 * corner + 2]};
                }
            }
        });
    }

    void Multigrid::smooth(const Level& level, Work& work, bool isFirst) const
    {
        // Chebyshev's polynomials: as little as can be is left of all that is stiffer than some share of the stiffest.
        const std::size_t count  = work.force.size();
        const float       middle = 0.5F * (1.0F + kSmoothed) * level.stiffest;
        const float       reach  = 0.5F * (1.0F - kSmoothed) * level.stiffest;
        const float       ratio  = middle / reach;
        float             before = 1.0F / ratio;
        if (!isFirst)
            applyLight(level, work.moved, work.pushed);
        float ofStep = 0.0F;
        float ofLeft = 1.0F / middle;
        for (int i = 0; i < kSmoothings; ++i)
        {
            forNodes(count, [&](std::size_t first, std::size_t last) {
                for (std::size_t n = first; n < last; ++n)
                {
                    Light&       left   = work.left[n];
                    const Light& pushed = work.pushed[n];
                    if (i == 0)
                        left = isFirst ? work.force[n] : Light{work.force[n].x - pushed.x, work.force[n].y - pushed.y, work.force[n].z - pushed.z};
                    else
                        left = {left.x - pushed.x, left.y - pushed.y, left.z - pushed.z};
                    const Block& m    = level.own[n];
                    Light&       step = work.step[n];
                    step              = {ofStep * step.x + ofLeft * (m[0] * left.x + m[1] * left.y + m[2] * left.z),
                                         ofStep * step.y + ofLeft * (m[3] * left.x + m[4] * left.y + m[5] * left.z),
                                         ofStep * step.z + ofLeft * (m[6] * left.x + m[7] * left.y + m[8] * left.z)};
                    Light& moved      = work.moved[n];
                    moved             = i == 0 && isFirst ? step : Light{moved.x + step.x, moved.y + step.y, moved.z + step.z};
                }
            });
            const float after = 1.0F / (2.0F * ratio - before);
            ofStep            = after * before;
            ofLeft            = 2.0F * after / reach;
            before            = after;
            if (i + 1 < kSmoothings || isFirst)
                applyLight(level, work.step, work.pushed);
        }
        if (isFirst)
            takePushed(work);
    }

    void Multigrid::takePushed(Work& work) const
    {
        forNodes(work.left.size(), [&](std::size_t first, std::size_t last) {
            for (std::size_t n = first; n < last; ++n)
                work.left[n] = {work.left[n].x - work.pushed[n].x, work.left[n].y - work.pushed[n].y, work.left[n].z - work.pushed[n].z};
        });
    }

    void Multigrid::passDown(const Level& coarse, const Work& fine, Work& work) const
    {
        forNodes(work.force.size(), [&](std::size_t first, std::size_t last) {
            constexpr std::array<float, 3> kShares{0.5F, 1.0F, 0.5F};
            for (std::size_t n = first; n < last; ++n)
            {
                Light sum;
                for (std::size_t i = 0; i < 27; ++i)
                    if (const auto child = coarse.children[n][i]; child != kNone)
                    {
                        const float share = kShares.at(i % 3) * kShares.at(i / 3 % 3) * kShares.at(i / 9);
                        sum.x += share * fine.left[child].x;
                        sum.y += share * fine.left[child].y;
                        sum.z += share * fine.left[child].z;
                    }
                work.force[n] = sum;
            }
        });
    }

    void Multigrid::passUp(const Level& fine, const Work& coarse, Work& work) const
    {
        forNodes(work.moved.size(), [&](std::size_t first, std::size_t last) {
            for (std::size_t n = first; n < last; ++n)
            {
                Light sum;
                for (const auto parent : fine.parents[n])
                {
                    sum.x += coarse.moved[parent].x;
                    sum.y += coarse.moved[parent].y;
                    sum.z += coarse.moved[parent].z;
                }
                Light& moved = work.moved[n];
                moved        = {moved.x + 0.125F * sum.x, moved.y + 0.125F * sum.y, moved.z + 0.125F * sum.z};
            }
        });
    }

    void Multigrid::cycle() const
    {
        const std::size_t last = levels_.size() - 1;
        for (std::size_t at = 0; at < last; ++at)
        {
            smooth(levels_[at], work_[at], true);
            passDown(levels_[at + 1], work_[at], work_[at + 1]);
        }
        solveCoarsest(work_[last]);
        for (std::size_t at = last; at-- > 0;)
        {
            passUp(levels_[at], work_[at + 1], work_[at]);
            smooth(levels_[at], work_[at], false);
        }
    }

    void Multigrid::guess(const std::vector<Vec3>& forces, std::vector<Vec3>& moved) const
    {
        Work& work = work_.front();
        forNodes(forces.size(), [&](std::size_t first, std::size_t last) {
            for (std::size_t n = first; n < last; ++n)
                work.force[n] = {static_cast<float>(forces[n].x), static_cast<float>(forces[n].y), static_cast<float>(forces[n].z)};
        });
        cycle();
        forNodes(forces.size(), [&](std::size_t first, std::size_t last) {
            for (std::size_t n = first; n < last; ++n)
                moved[n] = {static_cast<double>(work.moved[n].x), static_cast<double>(work.moved[n].y), static_cast<double>(work.moved[n].z)};
        });
    }
} // namespace geometry::section
