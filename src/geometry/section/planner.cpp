#include "geometry/section/planner.hpp"

#include "geometry/section/error.hpp"
#include "geometry/section/numbered.hpp"
#include "geometry/section/parallel.hpp"
#include "geometry/section/raster.hpp"
#include "geometry/section/watcher.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <limits>
#include <map>
#include <numeric>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace geometry::section
{
    namespace
    {
        constexpr double       kInfinity    = std::numeric_limits<double>::infinity();
        constexpr std::size_t  kMostOffsets = 48;  // places tried along each axis
        constexpr double       kStep        = 2.0; // mm: no point in trying closer ones
        constexpr double       kScoreCell   = 0.5; // mm, and...
        constexpr std::int32_t kScoreCells  = 384; // ...cells at most: scoring needs less detail than placing joints
        constexpr double       kThinDepth   = 3.0; // mm: material thinner than this over or under a cut is weak
        constexpr double       kExtraParts  = 2.0; // cuts making that many parts more than the best one are not scored

        Plane planeAt(std::size_t axis, double offset)
        {
            return {axisVector(axis), offset};
        }

        // The triangles cuts are scored on: with as much detail as the grid they are drawn on can show.
        struct Outline
        {
            const Mesh*               mesh;
            occt::RawVector<Triangle> coarse; // empty: the mesh's own

            // `uses`: how many times each triangle is looked at, on average.
            Outline(const Mesh& of, const Box3& box, double uses, const Monitor& monitor)
                : mesh(&of)
            {
                constexpr std::size_t kDense = 200'000;
                constexpr double      kWorth = 0.5; // fewer uses take less time than this
                if (mesh->triangles.size() < kDense || uses < kWorth)
                    return;
                const Vec3 size = box.size();
                coarse          = coarser(*mesh, std::max(kScoreCell, std::max({size.x, size.y, size.z}) / static_cast<double>(kScoreCells)), monitor);
            }

            [[nodiscard]] std::size_t size() const
            {
                return coarse.empty() ? mesh->triangles.size() : coarse.size();
            }

            [[nodiscard]] std::array<Vec3, 3> corners(std::size_t index) const
            {
                return mesh->corners(coarse.empty() ? mesh->triangles[index] : coarse[index]);
            }
        };

        // A triangle seen from above a plane.
        struct Seen
        {
            std::array<Vec2, 3>   flat{};
            std::array<double, 3> heights{};

            Seen(const std::array<Vec3, 3>& corners, const Plane& plane, const Basis& basis)
            {
                for (std::size_t i = 0; i < 3; ++i)
                {
                    flat[i]    = to2d(basis, corners[i]);
                    heights[i] = plane.distance(corners[i]);
                }
            }
        };

        // What a plane crosses of a mesh.
        struct Crossed
        {
            std::vector<OutlineEdge> edges;
            Vec2                     min{kInfinity, kInfinity};
            Vec2                     max{-kInfinity, -kInfinity};

            void add(const Seen& n)
            {
                const std::array<bool, 3> above{n.heights[0] >= 0.0, n.heights[1] >= 0.0, n.heights[2] >= 0.0};
                if (above[0] == above[1] && above[1] == above[2])
                    return;
                const std::size_t a  = oddOne(above);
                const auto        on = [&](std::size_t b) {
                    return n.flat[a] + (n.flat[b] - n.flat[a]) * (n.heights[a] / (n.heights[a] - n.heights[b]));
                };
                const Vec2 p = on((a + 1) % 3);
                const Vec2 q = on((a + 2) % 3);
                edges.push_back(above[a] ? OutlineEdge{p, q} : OutlineEdge{q, p}); // as split() does
                min = {std::min({min.x, p.x, q.x}), std::min({min.y, p.y, q.y})};
                max = {std::max({max.x, p.x, q.x}), std::max({max.y, p.y, q.y})};
            }
        };

        // How high a triangle goes. Most are far smaller than the depths looked at: all in, or all out.
        struct Extent
        {
            double low  = 0.0;
            double high = 0.0;

            [[nodiscard]] bool isOut(double from, double to) const
            {
                return high < from || low > to;
            }

            [[nodiscard]] bool isIn(double from, double to) const
            {
                return low >= from && high <= to;
            }
        };

        // Marks the cells a triangle keeps a joint out of.
        void block(const Grid& grid, const Seen& n, const Extent& extent, const JointRoom& room, Marks& blocked)
        {
            if (extent.isOut(-room.depthRoot, room.depthOther))
                return;
            if (extent.isIn(-room.depthRoot, room.depthOther))
                markConvex(grid, n.flat, blocked);
            else
                markConvex(grid, sliceTriangle(n.flat, n.heights, -room.depthRoot, room.depthOther).polygon(), blocked);
        }

        // How much of a triangle lies just over or under the cut, seen from above.
        double thinAreaOf(const Seen& n, const Extent& extent)
        {
            if (extent.isIn(-kThinDepth, kThinDepth))
                return 0.5 * std::abs(cross(n.flat[1] - n.flat[0], n.flat[2] - n.flat[0]));
            return extent.isOut(-kThinDepth, kThinDepth) ? 0.0 : sliceTriangle(n.flat, n.heights, -kThinDepth, kThinDepth).area();
        }

        // The share of a section that has no room for the joints it should have, from the distance of each cell to what blocks them.
        double lackOfRoom(const Grid& grid, std::span<const std::int32_t> labels, std::span<const float> distances, double area, const PlanSettings& settings)
        {
            struct Group
            {
                double widest = 0.0;
                double area   = 0.0;
            };

            std::vector<Group> groups(static_cast<std::size_t>(std::max(std::ranges::max(labels), 0)));
            for (std::size_t i = 0; i < labels.size(); ++i)
                if (labels[i] > 0)
                {
                    Group& group = groups[static_cast<std::size_t>(labels[i] - 1)];
                    group.widest = std::max(group.widest, static_cast<double>(distances[i]));
                    group.area += grid.cell * grid.cell;
                }
            const double smallest = settings.joint->room(settings.joints.minSize, settings.joints).radius;
            double       sum      = 0.0;
            for (const Group& group : groups)
            {
                const double wanted = settings.joint->room(preferredJointSize(group.area, settings.joints), settings.joints).radius;
                double       lack   = 1.0;
                if (group.widest >= wanted)
                    lack = 0.0;
                else if (group.widest >= smallest)
                    lack = 0.5 * (wanted - group.widest) / (wanted - smallest);
                sum += lack * group.area / area;
            }
            return std::min(sum, 1.0);
        }

        // Scores one section from the triangles near it.
        CutScore scoreFrom(const Outline& mesh, std::span<const std::uint32_t> triangles, const Plane& plane, double averageArea, const PlanSettings& settings)
        {
            const Basis basis = plane.basis();
            Crossed     outline;
            for (const auto index : triangles)
                outline.add(Seen(mesh.corners(index), plane, basis));
            CutScore score;
            if (outline.edges.empty())
                return score; // between two parts that don't touch
            const Grid grid = Grid::covering(outline.min, outline.max, kScoreCell, kScoreCells);
            Marks      inside(grid.count(), 0);
            markInside(grid, outline.edges, inside);
            const double area = std::max(static_cast<double>(std::ranges::count(inside, std::uint8_t{1})), 1.0) * (grid.cell * grid.cell);

            // Walls close enough to matter to a joint, and surfaces lying just over or under the cut.
            const JointRoom room = settings.joint != nullptr ? settings.joint->room(preferredJointSize(area, settings.joints), settings.joints) : JointRoom{};
            Marks           blocked(grid.count(), 0);
            for (const auto& edge : outline.edges)
                markConvex(grid, std::array{edge.from, edge.to}, blocked);
            double thinArea = 0.0;
            for (const auto index : triangles)
            {
                const Seen n(mesh.corners(index), plane, basis);
                const auto [low, high] = std::ranges::minmax(n.heights);
                const Extent extent{low, high};
                if (settings.joint != nullptr)
                    block(grid, n, extent, room, blocked);
                thinArea += thinAreaOf(n, extent);
            }
            score.thin = std::min(thinArea / area, 1.0);
            score.neck = averageArea > 0.0 ? std::max(0.0, 1.0 - area / averageArea) : 0.0;

            std::vector<std::int32_t> labels;
            const auto                groups = labelGroups(grid, inside, labels);
            score.pieces                     = groups > 1 ? static_cast<double>(groups - 1) : 0.0;
            if (settings.joint == nullptr)
                return score;

            for (std::size_t i = 0; i < blocked.size(); ++i)
                if (inside[i] == 0)
                    blocked[i] = 1;
            score.noRoom = lackOfRoom(grid, labels, distanceToMarks(grid, blocked), area, settings);
            return score;
        }

        struct Candidate
        {
            std::size_t                              axis   = 0;
            double                                   offset = 0.0;
            CutScore                                 score;
            occt::UninitializedVector<std::uint32_t> nearby; // triangles a joint on it, or its strength, may depend on
        };

        // The places to try along one axis: evenly spread, and those that divide the part in equal lengths.
        std::vector<double> offsetsAlong(double low, double high, double minThickness, int divisions)
        {
            const double first = low + minThickness;
            const double last  = high - minThickness;
            if (first >= last)
                return {};
            const auto          count = static_cast<std::size_t>(std::clamp((last - first) / kStep, 1.0, static_cast<double>(kMostOffsets)));
            std::vector<double> offsets;
            offsets.reserve(count + static_cast<std::size_t>(std::max(divisions, 1)));
            for (std::size_t i = 0; i < count; ++i)
                offsets.push_back(first + (last - first) * (static_cast<double>(i) + 0.5) / static_cast<double>(count));
            for (int i = 1; i < divisions; ++i)
                if (const double at = low + (high - low) * static_cast<double>(i) / static_cast<double>(divisions); at > first && at < last)
                    offsets.push_back(at);
            std::ranges::sort(offsets);
            return offsets;
        }

        // 0 where a cut divides [low, high] in equal lengths, 1 halfway between two such places.
        double imbalance(double offset, double low, double high, int divisions)
        {
            const double unit     = (high - low) / static_cast<double>(std::max(divisions, 2));
            const double position = (offset - low) / unit;
            const double nearest  = std::clamp(std::round(position), 1.0, static_cast<double>(std::max(divisions, 2) - 1));
            return std::min(std::abs(position - nearest) * 2.0, 1.0);
        }

        // From how strained each place is to how much more than the least strained that leads to as many parts.
        void compareStrain(std::span<Candidate> all)
        {
            std::map<double, double> least; // for each number of extra parts
            for (const Candidate& c : all)
            {
                const auto known = least.try_emplace(c.score.extraParts, c.score.strain).first;
                known->second    = std::min(known->second, c.score.strain);
            }
            for (Candidate& c : all)
                c.score.strain = std::min(c.score.strain - least.at(c.score.extraParts), 1.0);
        }

        // Finds where to cut one part.
        class CutSearch
        {
          public:
            CutSearch(const PlannedPart& part, const PlanSettings& settings, double reach, const Monitor& monitor)
                : part_(&part)
                , mesh_(&part.mesh)
                , settings_(&settings)
                , reach_(reach)
                , monitor_(&monitor)
                , box_(part.box)
            { }

            // The candidates worth cutting for real, scored, best first.
            std::vector<Candidate> run()
            {
                std::vector<Candidate> all = candidates();
                if (all.empty())
                    return all;

                // Most would only make more parts: drop those before the costly part.
                const double fewest = std::ranges::min_element(all, {}, [](const Candidate& c) { return c.score.extraParts; })->score.extraParts;
                std::erase_if(all, [&](const Candidate& c) { return c.score.extraParts >= fewest + kExtraParts; });
                const double  uses = std::accumulate(all.begin(), all.end(), 0.0, [&](double sum, const Candidate& c) { return sum + 2.0 * nearDepth() / std::max(box_.size()[c.axis], 1e-9); });
                const Outline outline(*mesh_, box_, uses, *monitor_);
                gatherNearby(outline, all);
                const double solid = std::abs(volumeOf(*mesh_, *monitor_));
                monitor_->forEach(all.size(), [&](std::size_t i) {
                    Candidate&   c       = all[i];
                    const double average = solid / std::max(box_.size()[c.axis], 1e-9);
                    CutScore     score   = scoreFrom(outline, c.nearby, planeAt(c.axis, c.offset), average, *settings_);
                    score.extraParts     = c.score.extraParts;
                    score.unbalanced     = c.score.unbalanced;
                    score.standing       = c.score.standing;
                    if (settings_->strain)
                        score.strain = settings_->strain(c.axis, c.offset, box_);
                    c.score  = score;
                    c.nearby = {};
                });
                if (settings_->strain)
                    compareStrain(all);
                std::ranges::stable_sort(all, {}, [](const Candidate& c) { return c.score.cost(); });
                return all;
            }

          private:
            // Every place to cut at, with what one pass over the mesh tells: the size of both sides.
            [[nodiscard]] std::vector<Candidate> candidates() const
            {
                using Boxes = std::array<std::vector<Box3>, 3>; // by axis
                std::array<std::vector<double>, 3> offsets;
                Boxes                              between; // two successive offsets
                Boxes                              across;  // each offset
                for (std::size_t axis = 0; axis < 3; ++axis)
                {
                    offsets[axis] = offsetsAlong(box_.min[axis], box_.max[axis], settings_->minThickness, divisionsAlong(axis));
                    between[axis].resize(offsets[axis].size() + 1);
                    across[axis].resize(offsets[axis].size());
                }
                const auto addBoxes = [](Boxes& boxes, const Boxes& more) {
                    for (std::size_t axis = 0; axis < 3; ++axis)
                        for (std::size_t i = 0; i < boxes[axis].size(); ++i)
                            boxes[axis][i].add(more[axis][i]);
                };
                between = gather(
                    *monitor_, mesh_->vertices.size(), between,
                    [&](Boxes& boxes, std::size_t v) {
                        const Vec3& p = mesh_->vertices[v];
                        for (std::size_t axis = 0; axis < 3; ++axis)
                            boxes[axis][static_cast<std::size_t>(std::ranges::upper_bound(offsets[axis], p[axis]) - offsets[axis].begin())].add(p);
                    },
                    addBoxes);
                across = gather(
                    *monitor_, mesh_->triangles.size(), across,
                    [&](Boxes& boxes, std::size_t t) {
                        const auto corners = mesh_->corners(mesh_->triangles[t]);
                        for (std::size_t axis = 0; axis < 3; ++axis)
                        {
                            const auto [from, to] = std::minmax({corners[0][axis], corners[1][axis], corners[2][axis]});
                            const auto first      = std::ranges::upper_bound(offsets[axis], from) - offsets[axis].begin();
                            for (auto i = static_cast<std::size_t>(first); i < offsets[axis].size() && offsets[axis][i] <= to; ++i)
                                for (const auto& corner : corners) // slightly more than the section: simpler, and safe
                                    boxes[axis][i].add(corner);
                        }
                    },
                    addBoxes);

                std::vector<Candidate> all;
                for (std::size_t axis = 0; axis < 3; ++axis)
                    addCandidates(axis, offsets[axis], between[axis], across[axis], all);
                return all;
            }

            void addCandidates(std::size_t axis, const std::vector<double>& offsets, std::vector<Box3> below, const std::vector<Box3>& sections,
                               std::vector<Candidate>& kept) const
            {
                const int whole = piecesNeeded(settings_->volume, sizeWithJoints(box_, part_->plugs, reach_), reach_);
                // From the boxes between two offsets, those of everything on each side of one.
                std::vector<Box3> above = below;
                for (std::size_t i = 1; i < below.size(); ++i)
                    below[i].add(below[i - 1]);
                for (std::size_t i = above.size() - 1; i-- > 0;)
                    above[i].add(above[i + 1]);

                for (std::size_t i = 0; i < offsets.size(); ++i)
                {
                    Candidate c;
                    c.axis   = axis;
                    c.offset = offsets[i];

                    auto plugsBelow  = part_->plugs;
                    plugsBelow[axis] = true;
                    const Box3 under = joined(below[i], clampedAbove(sections[i], axis, offsets[i]));
                    const Box3 over  = joined(above[i + 1], clampedBelow(sections[i], axis, offsets[i]));
                    if (under.empty() || over.empty())
                        continue;
                    const Vec3 lower   = sizeWithJoints(under, plugsBelow, reach_);
                    const Vec3 upper   = sizeWithJoints(over, part_->plugs, reach_);
                    const int  lowers  = piecesNeeded(settings_->volume, lower, reach_);
                    const int  uppers  = piecesNeeded(settings_->volume, upper, reach_);
                    c.score.extraParts = static_cast<double>(lowers + uppers - whole);
                    c.score.unbalanced = imbalance(offsets[i], box_.min[axis], box_.max[axis], divisionsAlong(axis));
                    c.score.standing   = standing(lower, lowers) + standing(upper, uppers);
                    kept.push_back(std::move(c));
                }
            }

            // How flat a side of the cut is, if that many parts of it can't all lie down: from 0,
            // at least half as thick as it is wide, to 1. Thicker parts need no less support lying down.
            [[nodiscard]] double standing(const Vec3& size, int pieces) const
            {
                if (piecesLyingDown(settings_->volume, size, reach_) <= pieces)
                    return 0.0;
                std::array<double, 3> sides{size.x, size.y, size.z};
                std::ranges::sort(sides);
                return std::max(0.0, 1.0 - 2.0 * sides[0] / std::max(sides[1], 1e-9));
            }

            // Lists the triangles near each candidate, in order.
            void gatherNearby(const Outline& outline, std::vector<Candidate>& all) const
            {
                // Candidates by axis and offset, to find those near a triangle at once.
                std::array<std::vector<std::pair<double, std::size_t>>, 3> along;
                for (std::size_t i = 0; i < all.size(); ++i)
                    along[all[i].axis].emplace_back(all[i].offset, i);
                for (auto& offsets : along)
                    std::ranges::sort(offsets);

                const double depth     = nearDepth();
                const auto   forEachOf = [&](std::size_t t, const auto& body) {
                    const auto corners = outline.corners(t);
                    for (std::size_t axis = 0; axis < 3; ++axis)
                    {
                        const auto [from, to] = std::minmax({corners[0][axis], corners[1][axis], corners[2][axis]});
                        const auto& offsets   = along[axis];
                        for (auto it = std::ranges::lower_bound(offsets, from - depth, {}, &std::pair<double, std::size_t>::first);
                             it != offsets.end() && it->first <= to + depth; ++it)
                            body(it->second);
                    }
                };

                // Counted first, then written in place: how many each block of triangles gives each candidate, then where they go.
                const Blocks                          blocks(outline.size());
                std::vector<std::vector<std::size_t>> next(blocks.size(), std::vector<std::size_t>(all.size(), 0));
                blocks.forEach(*monitor_, [&](std::size_t block, std::size_t t) { forEachOf(t, [&](std::size_t i) { ++next[block][i]; }); });
                for (std::size_t i = 0; i < all.size(); ++i)
                {
                    std::size_t total = 0;
                    for (auto& counts : next)
                        total += std::exchange(counts[i], total);
                    all[i].nearby.resize(total);
                }
                blocks.forEach(*monitor_, [&](std::size_t block, std::size_t t) {
                    forEachOf(t, [&](std::size_t i) { all[i].nearby[next[block][i]++] = static_cast<std::uint32_t>(t); });
                });
            }

            // How many equal lengths this axis is to be cut in.
            [[nodiscard]] int divisionsAlong(std::size_t axis) const
            {
                // As if it had no other dimension.
                Vec3 line;
                component(line, axis) = box_.size()[axis];
                return std::max(piecesNeeded(settings_->volume, line, reach_), 2);
            }

            // How far from a cut the material matters.
            [[nodiscard]] double nearDepth() const
            {
                if (settings_->joint == nullptr)
                    return kThinDepth;
                const JointRoom room = settings_->joint->room(settings_->joints.maxSize, settings_->joints);
                return std::max({kThinDepth, room.depthRoot, room.depthOther});
            }

            static Box3 joined(Box3 a, const Box3& b)
            {
                a.add(b);
                return a;
            }

            static Box3 clampedAbove(Box3 box, std::size_t axis, double offset)
            {
                if (!box.empty())
                    component(box.max, axis) = std::min(component(box.max, axis), offset);
                return box;
            }

            static Box3 clampedBelow(Box3 box, std::size_t axis, double offset)
            {
                if (!box.empty())
                    component(box.min, axis) = std::max(component(box.min, axis), offset);
                return box;
            }

            static double& component(Vec3& p, std::size_t axis)
            {
                if (axis == 0)
                    return p.x;
                return axis == 1 ? p.y : p.z;
            }

            const PlannedPart*  part_;
            const Mesh*         mesh_;
            const PlanSettings* settings_;
            double              reach_;
            const Monitor*      monitor_;
            Box3                box_;
        };

        // How far a cut may move to be clear of vertices, if it goes right through some: it would leave flat triangles behind.
        using Distances = std::array<double, 5>;
        constexpr Distances kShifts{0.0, 0.011, -0.013, 0.023, -0.029};
        constexpr double    kClear = 1e-3;

        // How far the nearest vertex is from a cut moved by each of these.
        Distances nearestVertices(const Mesh& mesh, std::size_t axis, double offset, const Monitor& monitor)
        {
            Distances start{};
            start.fill(kInfinity);
            return gather(
                monitor, mesh.vertices.size(), start,
                [&](Distances& distances, std::size_t v) {
                    for (std::size_t i = 0; i < kShifts.size(); ++i)
                        distances[i] = std::min(distances[i], std::abs(mesh.vertices[v][axis] - offset - kShifts[i]));
                },
                [](Distances& distances, const Distances& more) {
                    for (std::size_t i = 0; i < kShifts.size(); ++i)
                        distances[i] = std::min(distances[i], more[i]);
                });
        }

        double awayFromVertices(const Mesh& mesh, std::size_t axis, double offset, const Monitor& monitor)
        {
            const Distances nearest = nearestVertices(mesh, axis, offset, monitor);
            if (nearest[0] > kClear)
                return offset;
            return offset + kShifts[static_cast<std::size_t>(std::ranges::max_element(nearest) - nearest.begin())];
        }

        // The area a cut goes through: what the edges it leaves go around.
        double areaAcross(const Mesh& mesh, std::size_t axis, double offset, const Monitor& monitor)
        {
            const Plane plane = planeAt(axis, offset);
            const Basis basis = plane.basis();
            const auto  add   = [](double& sum, double more) { sum += more; };
            return 0.5 * std::abs(gather(
                             monitor, mesh.triangles.size(), 0.0,
                             [&](double& sum, std::size_t t) {
                                 const auto          corners = mesh.corners(mesh.triangles[t]);
                                 std::array<Vec2, 2> ends{}; // where it goes down through the plane, and up
                                 int                 found = 0;
                                 for (std::size_t i = 0; i < 3; ++i)
                                 {
                                     const Vec3&  a     = corners[i];
                                     const Vec3&  b     = corners[(i + 1) % 3];
                                     const double above = plane.distance(a);
                                     const double other = plane.distance(b);
                                     if ((above > 0.0) == (other > 0.0))
                                         continue;
                                     ends[above > 0.0 ? 0 : 1] = to2d(basis, a + (b - a) * (above / (above - other)));
                                     ++found;
                                 }
                                 if (found == 2)
                                     sum += cross(ends[0], ends[1]);
                             },
                             add));
        }

        // Beside a face a cut goes along, one side of it leaves a skin as wide
        // as the face, and the other nothing worth telling: the side it cuts less.
        double besideFaces(const Mesh& mesh, std::size_t axis, double offset, const Monitor& monitor)
        {
            const Distances nearest = nearestVertices(mesh, axis, offset, monitor);
            if (nearest[0] > kClear)
                return offset;
            const auto best = [&](std::size_t one, std::size_t other) { return offset + kShifts[nearest[one] >= nearest[other] ? one : other]; };
            const auto over = best(1, 3);
            const auto down = best(2, 4);
            return areaAcross(mesh, axis, over, monitor) <= areaAcross(mesh, axis, down, monitor) ? over : down;
        }

        // What a cut along a face leaves of it on the other side: nothing to print.
        bool isFlake(const Mesh& solid, const Box3& box, const Monitor& monitor)
        {
            const Vec3   size    = box.size();
            const double biggest = std::max({size.x, size.y, size.z});
            return biggest < 1e-3 || std::abs(volumeOf(solid, monitor)) < 1e-6 * biggest * biggest * biggest;
        }

        // One cut made for real.
        struct Made
        {
            std::vector<PlannedPart> below;
            std::vector<PlannedPart> above;
            Plane                    plane;
            double                   cost   = kInfinity;
            bool                     closed = true;
        };

        class Planner
        {
          public:
            Planner(const PlanSettings& settings, const Monitor& monitor)
                : settings_(&settings)
                , monitor_(&monitor)
                , reach_(settings.joint != nullptr ? settings.joint->reach(settings.joints) : 0.0)
            { }

            Plan run(Mesh mesh)
            {
                refuseIfHopeless(mesh);
                std::vector<Node>         roots = solidsOf(std::move(mesh));
                std::vector<std::int32_t> number(cutAll(roots), 0);

                // Neighbours get numbers that follow, and a cut comes before those of what it made.
                Plan plan;
                collect(roots, number, plan);
                for (PlannedPart& part : plan.parts)
                    forEachItem(*monitor_, part.mesh.triangles.size(), [&](std::size_t i) {
                        if (auto& t = part.mesh.triangles[i]; t.cut >= 0)
                            t.cut = number[static_cast<std::size_t>(t.cut)];
                    });
                return plan;
            }

          private:
            // A part and, if it was too large, how it was cut.
            struct Node
            {
                PlannedPart       part;
                std::int32_t      cut = -1; // in the order they were made
                Plane             plane{};
                bool              closed = true;
                std::vector<Node> made; // those below first

                explicit Node(PlannedPart whole)
                    : part(std::move(whole))
                { }
            };

            [[noreturn]] void throwTooMany() const
            {
                throw SectionError(Failure::TooManyParts, "The model would be cut into more than " + std::to_string(settings_->maxParts) + " parts");
            }

            // No part holds more material than the build volume: tells at once what hundreds of cuts would.
            // Twice as much is allowed for, since solids that overlap count twice.
            void refuseIfHopeless(const Mesh& mesh) const
            {
                const Vec3   size     = bounds(mesh, *monitor_).size();
                const double box      = size.x * size.y * size.z;
                const double most     = settings_->volume.width * settings_->volume.depth * settings_->volume.height;
                const double hopeless = 2.0 * most * static_cast<double>(settings_->maxParts);
                if (box > hopeless && std::abs(volumeOf(mesh, *monitor_)) > hopeless)
                    throwTooMany();
            }

            // The model as it is if it fits, even if it is several solids, else each of them.
            [[nodiscard]] std::vector<Node> solidsOf(Mesh mesh) const
            {
                std::vector<Node> solids;
                labelShells(mesh, *monitor_);
                if (const Box3 box = bounds(mesh, *monitor_); fits(settings_->volume, box.size()))
                {
                    solids.emplace_back(PlannedPart{std::move(mesh), {}, box});
                    return solids;
                }
                for (auto& solid : separate(std::move(mesh), *monitor_))
                {
                    const Box3 around = bounds(solid, *monitor_);
                    solids.emplace_back(PlannedPart{std::move(solid), {}, around});
                }
                return solids;
            }

            // Cuts until every part fits, and tells how many cuts it took. Parts have nothing to do with each
            // other: all those too large are cut at the same time, then what that made, and so on.
            std::size_t cutAll(std::vector<Node>& roots) const
            {
                std::vector<Node*> tooLarge;
                std::size_t        done = 0;
                const auto         sort = [&](std::vector<Node>& nodes) {
                    for (Node& node : nodes)
                        if (fits(settings_->volume, sizeOf(node.part)))
                            ++done;
                        else
                            tooLarge.push_back(&node);
                };
                sort(roots);
                std::int32_t cuts     = 0;
                double       furthest = 0.0;
                while (!tooLarge.empty())
                {
                    if (done + tooLarge.size() > settings_->maxParts)
                        throwTooMany();
                    const double left = std::accumulate(tooLarge.begin(), tooLarge.end(), 0.0, [&](double sum, const Node* node) {
                        return sum + static_cast<double>(piecesNeeded(settings_->volume, sizeOf(node->part), reach_));
                    });
                    furthest          = std::max(furthest, static_cast<double>(done) / (static_cast<double>(done) + left));
                    monitor_->report(furthest);

                    const std::vector<Node*> cutting = std::exchange(tooLarge, {});
                    for (Node* node : cutting)
                        node->cut = cuts++;
                    monitor_->forEach(cutting.size(), [&](std::size_t i) { cut(*cutting[i]); });
                    for (Node* node : cutting)
                        sort(node->made);
                }
                if (done > settings_->maxParts)
                    throwTooMany();
                return static_cast<std::size_t>(cuts);
            }

            // Lists the cuts and parts under these nodes, depth first.
            static void collect(std::vector<Node>& roots, std::vector<std::int32_t>& number, Plan& plan)
            {
                std::vector<Node*> next; // the last one first
                const auto         add = [&](std::vector<Node>& nodes) {
                    std::ranges::transform(std::views::reverse(nodes), std::back_inserter(next), [](Node& node) { return &node; });
                };
                add(roots);
                while (!next.empty())
                {
                    Node& node = *next.back();
                    next.pop_back();
                    if (node.cut < 0)
                    {
                        plan.parts.push_back(std::move(node.part));
                        continue;
                    }
                    number[static_cast<std::size_t>(node.cut)] = static_cast<std::int32_t>(plan.cuts.size());
                    plan.cuts.push_back(node.plane);
                    plan.closed = plan.closed && node.closed;
                    add(node.made);
                }
            }

            [[nodiscard]] Vec3 sizeOf(const PlannedPart& part) const
            {
                return sizeWithJoints(part.box, part.plugs, reach_);
            }

            // Cuts at the best place. Scores don't tell what falls apart:
            // only cutting does, so the best few are, until none left can
            // be better than the best one made.
            void cut(Node& node) const
            {
                constexpr std::size_t kMostTried = 6;
                const auto            candidates = CutSearch(node.part, *settings_, reach_, *monitor_).run();
                if (candidates.empty())
                    throw SectionError(Failure::VolumeTooSmall, "The build volume is too small to cut the model for it");
                Made best;
                for (std::size_t i = 0; i < std::min(candidates.size(), kMostTried) && candidates[i].score.cost() < best.cost; ++i)
                {
                    monitor_->check();
                    if (Made made = make(node, candidates[i]); made.cost < best.cost)
                        best = std::move(made);
                }
                if (best.below.empty() || best.above.empty())
                    throw SectionError(Failure::VolumeTooSmall, "The model could not be cut");
                if (monitor_->watcher != nullptr)
                    monitor_->watcher->cut(outlineOf(best.above.front().mesh, node.cut));
                node.part.mesh = {}; // the parts replace it
                node.plane     = best.plane;
                node.closed    = best.closed;
                for (auto* side : {&best.below, &best.above})
                    for (PlannedPart& part : *side)
                        node.made.emplace_back(std::move(part));
            }

            [[nodiscard]] Made make(const Node& node, const Candidate& candidate) const
            {
                const PlannedPart& part = node.part;
                Made               made;
                made.plane  = planeAt(candidate.axis, awayFromVertices(part.mesh, candidate.axis, candidate.offset, *monitor_));
                Halves both = split(part.mesh, made.plane, node.cut, *monitor_);
                made.closed = both.closed;

                const double smallest = settings_->minThickness * 1.5;
                CutScore     score    = candidate.score;
                double       pieces   = 0.0;
                const auto   take     = [&](Mesh half, bool isBelow) {
                    std::vector<PlannedPart> solids;
                    for (auto& solid : separate(std::move(half), *monitor_))
                    {
                        const Box3 box  = bounds(solid, *monitor_);
                        const Vec3 size = box.size();
                        if (isFlake(solid, box, *monitor_))
                            continue;
                        if (std::max({size.x, size.y, size.z}) < smallest)
                            score.fragments += 1.0;
                        PlannedPart next{std::move(solid), part.plugs, box};
                        if (isBelow)
                            next.plugs[candidate.axis] = true;
                        pieces += static_cast<double>(piecesNeeded(settings_->volume, sizeOf(next), reach_));
                        solids.push_back(std::move(next));
                    }
                    return solids;
                };
                made.below       = take(std::move(both.below), true);
                made.above       = take(std::move(both.above), false);
                score.extraParts = pieces - static_cast<double>(piecesNeeded(settings_->volume, sizeOf(part), reach_));
                made.cost        = made.below.empty() || made.above.empty() ? kInfinity : score.cost();
                return made;
            }

            const PlanSettings* settings_;
            const Monitor*      monitor_;
            double              reach_;
        };

        using Matrix = std::array<std::array<double, 3>, 3>;

        // How the surface of a mesh is spread around its centre; none without a surface.
        std::optional<Matrix> covarianceOf(const Mesh& mesh, const Monitor& monitor)
        {
            struct Weighted
            {
                Vec3   sum;
                double area = 0.0;
            };

            const Weighted surface = gather(
                monitor, mesh.triangles.size(), Weighted{},
                [&](Weighted& w, std::size_t t) {
                    const auto   c = mesh.corners(mesh.triangles[t]);
                    const double a = length(cross(c[1] - c[0], c[2] - c[0]));
                    w.sum          = w.sum + (c[0] + c[1] + c[2]) * (a / 3.0);
                    w.area += a;
                },
                [](Weighted& w, const Weighted& more) {
                    w.sum = w.sum + more.sum;
                    w.area += more.area;
                });
            if (surface.area <= 0.0)
                return std::nullopt;
            const Vec3 center = surface.sum * (1.0 / surface.area);
            return gather(
                monitor, mesh.triangles.size(), Matrix{},
                [&](Matrix& m, std::size_t t) {
                    const auto   c = mesh.corners(mesh.triangles[t]);
                    const double a = length(cross(c[1] - c[0], c[2] - c[0]));
                    const Vec3   d = (c[0] + c[1] + c[2]) * (1.0 / 3.0) - center;
                    for (std::size_t i = 0; i < 3; ++i)
                        for (std::size_t j = 0; j < 3; ++j)
                            m[i][j] += a * d[i] * d[j] / surface.area;
                },
                [](Matrix& m, const Matrix& more) {
                    for (std::size_t i = 0; i < 3; ++i)
                        for (std::size_t j = 0; j < 3; ++j)
                            m[i][j] += more[i][j];
                });
        }

        // The principal axes of what is spread that way: its eigenvectors, by Jacobi rotations.
        std::array<Vec3, 3> axesOf(Matrix covariance)
        {
            std::array<Vec3, 3> axes{axisVector(0), axisVector(1), axisVector(2)};
            for (int sweep = 0; sweep < 30; ++sweep)
                for (const auto& [i, j] : {std::pair<std::size_t, std::size_t>{0, 1}, {0, 2}, {1, 2}})
                {
                    const double angle = 0.5 * std::atan2(2.0 * covariance[i][j], covariance[i][i] - covariance[j][j]);
                    const double c     = std::cos(angle);
                    const double s     = std::sin(angle);
                    const Vec3   u     = axes[i] * c + axes[j] * s;
                    const Vec3   v     = axes[j] * c - axes[i] * s;
                    axes[i]            = u;
                    axes[j]            = v;
                    for (std::size_t k = 0; k < 3; ++k)
                    {
                        const double a   = covariance[k][i];
                        const double b   = covariance[k][j];
                        covariance[k][i] = a * c + b * s;
                        covariance[k][j] = b * c - a * s;
                    }
                    for (std::size_t k = 0; k < 3; ++k)
                    {
                        const double a   = covariance[i][k];
                        const double b   = covariance[j][k];
                        covariance[i][k] = a * c + b * s;
                        covariance[j][k] = b * c - a * s;
                    }
                }
            axes[2] = cross(axes[0], axes[1]);
            return axes;
        }
    } // namespace

    double CutScore::cost() const noexcept
    {
        // One part more is worth it only to avoid a cut without joints.
        return extraParts + 1.5 * noRoom + 0.8 * thin + 0.6 * neck + 0.15 * unbalanced + 0.1 * std::min(pieces, 5.0) + 0.5 * fragments + 0.4 * standing + strain;
    }

    Vec3 sizeWithJoints(const Box3& box, const std::array<bool, 3>& plugs, double reach)
    {
        const Vec3 size = box.size();
        return {size.x + (plugs[0] ? reach : 0.0), size.y + (plugs[1] ? reach : 0.0), size.z + (plugs[2] ? reach : 0.0)};
    }

    CutScore scoreSection(const Mesh& mesh, std::size_t axis, double offset, const PlanSettings& settings)
    {
        const Outline outline(mesh, bounds(mesh), 1.0, {});
        return scoreFrom(outline, numbered<std::uint32_t>(outline.size()), planeAt(axis, offset), std::abs(volumeOf(mesh)) / std::max(bounds(mesh).size()[axis], 1e-9), settings);
    }

    Plan planCuts(Mesh mesh, const PlanSettings& settings, const Monitor& monitor)
    {
        return Planner(settings, monitor).run(std::move(mesh));
    }

    Plan cutAcross(Mesh mesh, std::size_t axis, double offset, const Monitor& monitor)
    {
        labelShells(mesh, monitor);
        Plan plan;
        plan.cuts.push_back(planeAt(axis, besideFaces(mesh, axis, offset, monitor)));
        Halves both = split(mesh, plan.cuts.front(), 0, monitor);
        plan.closed = both.closed;
        mesh        = {};
        if (monitor.watcher != nullptr)
            monitor.watcher->cut(outlineOf(both.above, 0));
        for (Mesh* half : {&both.below, &both.above})
        {
            constexpr double  kPaper = 0.05; // thinner than any printer's layers, and thicker than what moving the cut can leave of a face
            const std::size_t before = plan.parts.size();
            for (Mesh& solid : separate(std::move(*half), monitor))
                if (const Box3 box = bounds(solid, monitor); box.size()[axis] > kPaper && !isFlake(solid, box, monitor))
                {
                    std::array<bool, 3> plugs{};
                    plugs[axis] = half == &both.below;
                    plan.parts.push_back({std::move(solid), plugs, box});
                }
            if (plan.parts.size() == before)
                throw SectionError(Failure::CutMisses, "The plane leaves the model in one piece");
        }
        return plan;
    }

    Rotation planningFrame(const Mesh& mesh, const PlanSettings& settings, const Monitor& monitor)
    {
        const double reach  = settings.joint != nullptr ? settings.joint->reach(settings.joints) : 0.0;
        const auto   pieces = [&](const Rotation& rotation) {
            const Box3 box = gather(
                monitor, mesh.vertices.size(), Box3{}, [&](Box3& all, std::size_t v) { all.add(rotation * mesh.vertices[v]); },
                [](Box3& all, const Box3& more) { all.add(more); });
            return piecesNeeded(settings.volume, box.size(), reach);
        };
        const int asIs = pieces({});
        if (asIs == 1)
            return {};

        auto covariance = covarianceOf(mesh, monitor);
        if (!covariance)
            return {};
        const Rotation aligned{axesOf(*covariance)};
        return pieces(aligned) < asIs ? aligned : Rotation{};
    }
} // namespace geometry::section
