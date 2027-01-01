#include "geometry/section/cut.hpp"

#include "geometry/section/numbered.hpp"
#include "geometry/section/parallel.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <iterator>
#include <limits>
#include <map>
#include <stdexcept>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace geometry::section
{
    namespace
    {
        constexpr std::uint32_t kNone = std::numeric_limits<std::uint32_t>::max();

        // One piece of an outline: from point to point, the material on its left seen from above the plane.
        struct Segment
        {
            std::uint32_t from  = 0;
            std::uint32_t to    = 0;
            std::int32_t  shell = 0;
        };

        // An outline that does not come back to its start (the mesh has a gap there).
        struct Chain
        {
            Loop points;
        };

        double distanceBetween(std::span<const Vec2> points, std::uint32_t a, std::uint32_t b)
        {
            return length(points[a] - points[b]);
        }

        // Joins open chains end to start, nearest first, until each is a loop.
        // The chain that starts the nearest to the end of this one; none (past the last) if its own start is nearer.
        std::size_t nearestTo(std::span<const Vec2> points, const std::vector<Chain>& chains, const Chain& chain)
        {
            const std::uint32_t end  = chain.points.back();
            double              best = distanceBetween(points, end, chain.points.front());
            std::size_t         next = chains.size();
            for (std::size_t i = 0; i < chains.size(); ++i)
            {
                const double d = distanceBetween(points, end, chains[i].points.front());
                if (d < best)
                {
                    best = d;
                    next = i;
                }
            }
            return next;
        }

        void closeChains(std::span<const Vec2> points, std::vector<Chain> chains, std::vector<Loop>& loops)
        {
            while (!chains.empty())
            {
                Chain chain = std::move(chains.back());
                chains.pop_back();
                while (true)
                {
                    const std::size_t next = nearestTo(points, chains, chain);
                    if (next == chains.size())
                        break;
                    chain.points.insert(chain.points.end(), chains[next].points.begin(), chains[next].points.end());
                    chains.erase(chains.begin() + static_cast<std::ptrdiff_t>(next));
                }
                if (chain.points.size() >= 3)
                    loops.push_back(std::move(chain.points));
            }
        }

        // Follows segments from end to start into loops.
        class SegmentJoiner
        {
          public:
            SegmentJoiner(std::span<const Segment> segments, std::span<const Vec2> points)
                : segments_(segments)
                , points_(points)
                , first_(points.size(), kNone)
                , next_(segments.size(), kNone)
            {
            }

            // `closed` becomes false if some had to be closed by a straight line.
            std::vector<Loop> run(bool& closed)
            {
                std::vector<int> arriving(points_.size(), 0);
                for (std::uint32_t i = 0; i < segments_.size(); ++i)
                {
                    next_[i]                  = first_[segments_[i].from];
                    first_[segments_[i].from] = i;
                    ++arriving[segments_[i].to];
                }
                // Open chains first, from their very start; what is left is made of loops only.
                for (std::uint32_t p = 0; p < points_.size(); ++p)
                    for (int extra = leaving(p) - arriving[p]; extra > 0; --extra)
                        follow(p);
                for (std::uint32_t p = 0; p < points_.size(); ++p)
                    while (first_[p] != kNone)
                        follow(p);

                closed = closed && chains_.empty();
                closeChains(points_, std::move(chains_), loops_);
                return std::move(loops_);
            }

          private:
            std::uint32_t take(std::uint32_t point)
            {
                const std::uint32_t s = first_[point];
                if (s != kNone)
                    first_[point] = next_[s];
                return s;
            }

            [[nodiscard]] int leaving(std::uint32_t point) const
            {
                int count = 0;
                for (std::uint32_t s = first_[point]; s != kNone; s = next_[s])
                    ++count;
                return count;
            }

            void follow(std::uint32_t start)
            {
                Loop          loop;
                std::uint32_t at = start;
                for (std::uint32_t s = take(at); s != kNone; s = take(at))
                {
                    loop.push_back(at);
                    at = segments_[s].to;
                    if (at == start)
                        break;
                }
                if (loop.empty())
                    return;
                if (at == start)
                {
                    if (loop.size() >= 3)
                        loops_.push_back(std::move(loop));
                    return;
                }
                loop.push_back(at);
                chains_.push_back({std::move(loop)});
            }

            std::span<const Segment>   segments_;
            std::span<const Vec2>      points_;
            std::vector<std::uint32_t> first_; // segments by starting point...
            std::vector<std::uint32_t> next_;  // ...and for each, another with the same (where outlines touch)
            std::vector<Loop>          loops_;
            std::vector<Chain>         chains_;
        };

        // Turns outlines into the areas they enclose, one shell at a time: overlapping shells each keep their own.
        std::vector<std::pair<Region, std::int32_t>> regionsOf(std::vector<Segment> segments, std::span<const Vec2> points, bool& closed)
        {
            std::ranges::stable_sort(segments, {}, &Segment::shell);
            std::vector<std::pair<Region, std::int32_t>> regions;
            for (std::size_t begin = 0; begin < segments.size();)
            {
                std::size_t end = begin;
                while (end < segments.size() && segments[end].shell == segments[begin].shell)
                    ++end;
                auto loops = SegmentJoiner(std::span(segments).subspan(begin, end - begin), points).run(closed);
                std::ranges::transform(groupLoops(points, std::move(loops)), std::back_inserter(regions),
                                       [shell = segments[begin].shell](Region& region) { return std::pair{std::move(region), shell}; });
                begin = end;
            }
            return regions;
        }

        bool lexicographicallyLess(const Vec3& a, const Vec3& b)
        {
            return std::tie(a.x, a.y, a.z) < std::tie(b.x, b.y, b.z);
        }

        // The points where a plane crosses the edges of a mesh, one per edge.
        class Crossings
        {
          public:
            Crossings(const Mesh& mesh, const Plane& plane)
                : mesh_(&mesh)
                , plane_(plane)
            { }

            // The point on the edge between two vertices, one on each side.
            std::uint32_t on(std::uint32_t a, std::uint32_t b)
            {
                const std::uint64_t key = (std::uint64_t{std::min(a, b)} << 32U) | std::max(a, b);
                const auto [it, isNew]  = byEdge_.try_emplace(key, static_cast<std::uint32_t>(points.size()));
                if (isNew)
                {
                    const bool          aIsLow = plane_.distance(mesh_->vertices[a]) < 0.0;
                    const std::uint32_t low    = aIsLow ? a : b;
                    const std::uint32_t high   = aIsLow ? b : a;
                    // Always computed from below to above: the same bits whichever triangle asks first.
                    const Vec3&  from  = mesh_->vertices[low];
                    const Vec3&  to    = mesh_->vertices[high];
                    const double under = plane_.distance(from);
                    const double t     = under / (under - plane_.distance(to));
                    const Vec3   p     = from + (to - from) * t;
                    points.push_back(p - plane_.normal * plane_.distance(p));
                }
                return it->second;
            }

            std::vector<Vec3> points;

          private:
            const Mesh*                                      mesh_;
            Plane                                            plane_;
            std::unordered_map<std::uint64_t, std::uint32_t> byEdge_;
        };

        // The face of a part on one cut: its outlines, from the triangles that make it up.
        struct Face
        {
            std::vector<std::uint32_t>                   vertices; // of the part, one per point
            std::vector<Vec2>                            points;
            std::vector<std::pair<Region, std::int32_t>> regions;
        };

        Face faceOf(const Mesh& part, std::span<const std::uint32_t> triangles, const Basis& basis, Side side)
        {
            Face                                                                            face;
            std::unordered_map<std::uint32_t, std::uint32_t>                                pointOf;
            std::map<std::pair<std::uint32_t, std::uint32_t>, std::pair<int, std::int32_t>> edges; // times used, shell
            const auto                                                                      point = [&](std::uint32_t v) {
                const auto [it, isNew] = pointOf.try_emplace(v, static_cast<std::uint32_t>(face.vertices.size()));
                if (isNew)
                {
                    face.vertices.push_back(v);
                    face.points.push_back(to2d(basis, part.vertices[v]));
                }
                return it->second;
            };
            for (const auto index : triangles)
            {
                const Triangle&              t = part.triangles[index];
                std::array<std::uint32_t, 3> p{point(t.v[0]), point(t.v[1]), point(t.v[2])};
                if (side == Side::Above) // its face looks down: turn it to be counter-clockwise from above
                    std::swap(p[1], p[2]);
                for (std::size_t i = 0; i < 3; ++i)
                {
                    const std::uint32_t a = p[i];
                    const std::uint32_t b = p[(i + 1) % 3];
                    if (const auto opposite = edges.find({b, a}); opposite != edges.end())
                    {
                        if (--opposite->second.first == 0)
                            edges.erase(opposite);
                    }
                    else
                    {
                        auto& [count, shell] = edges[{a, b}];
                        ++count;
                        shell = t.shell;
                    }
                }
            }
            std::vector<Segment> segments;
            for (const auto& [edge, use] : edges)
                for (int i = 0; i < use.first; ++i)
                    segments.push_back({edge.first, edge.second, use.second});
            bool closed  = true;
            face.regions = regionsOf(std::move(segments), face.points, closed);
            return face;
        }

        // Whether a solid's foot is within a region: none of its points out of it or in a hole.
        bool standsIn(const Region& region, std::span<const Vec2> points, std::span<const Vec2> foot)
        {
            return std::ranges::all_of(foot, [&](const Vec2& p) {
                return windingNumber(points, region.outer, p) != 0 &&
                       std::ranges::none_of(region.holes, [&](const Loop& hole) { return windingNumber(points, hole, p) != 0; });
            });
        }

        // Whether a solid is taken out of the part on that side of its cut, rather than added to it.
        bool isCarved(const Loft& loft, Side side)
        {
            return (loft.back().height > 0.0) == (side == Side::Above);
        }

        // Adds the walls and the end of a solid to a part; `foot` are the vertices of its first ring.
        void addWalls(Mesh& part, const Plane& plane, const Loft& loft, std::vector<std::uint32_t> foot, std::int32_t shell, Side side)
        {
            const Basis basis   = plane.basis();
            const bool  flip    = side == Side::Above;
            const auto  surface = isCarved(loft, side) ? kSocketSurface : kPlugSurface;
            const auto  add     = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c) {
                if (flip)
                    std::swap(b, c);
                part.triangles.push_back({{a, b, c}, surface, shell});
            };
            const std::size_t count = foot.size();
            for (std::size_t r = 1; r < loft.size(); ++r)
            {
                std::vector<std::uint32_t> ring;
                ring.reserve(count);
                for (const auto& p : loft[r].outline)
                {
                    ring.push_back(static_cast<std::uint32_t>(part.vertices.size()));
                    part.vertices.push_back(to3d(basis, plane.offset, p, loft[r].height));
                }
                for (std::size_t i = 0; i < count; ++i)
                {
                    const std::size_t j = (i + 1) % count;
                    add(foot[i], foot[j], ring[j]);
                    add(foot[i], ring[j], ring[i]);
                }
                foot = std::move(ring);
            }
            Region end;
            end.outer = numbered<std::uint32_t>(count);
            for (const auto& t : triangulate(loft.back().outline, end))
                add(foot[t[0]], foot[t[1]], foot[t[2]]);
        }

        // Where a solid stands on a face.
        struct Foot
        {
            const Loft*   loft  = nullptr;
            std::uint32_t start = 0; // its first point
            std::int32_t  shell = 0;
        };

        // Makes each solid's foot a hole of the region it stands in.
        std::vector<Foot> digFeet(Face& face, std::span<const Loft> lofts, Side side)
        {
            std::vector<Foot> feet;
            for (const auto& loft : lofts)
            {
                if (loft.size() < 2 || loft.front().outline.size() < 3 ||
                    std::ranges::any_of(loft, [&](const Ring& r) { return r.outline.size() != loft.front().outline.size(); }))
                    throw std::invalid_argument("A solid needs two rings or more, with the same number of points");
                const auto& foot  = loft.front().outline;
                bool        found = false;
                for (auto& [region, shell] : face.regions)
                {
                    if (!standsIn(region, face.points, foot))
                        continue;
                    const auto start = static_cast<std::uint32_t>(face.points.size());
                    Loop       hole(foot.size());
                    for (std::size_t i = 0; i < hole.size(); ++i) // backwards: a hole is clockwise
                        hole[hole.size() - 1 - i] = start + static_cast<std::uint32_t>(i);
                    face.points.insert(face.points.end(), foot.begin(), foot.end());
                    region.holes.push_back(std::move(hole));
                    feet.push_back({&loft, start, shell});
                    found = true;
                    if (!isCarved(loft, side))
                        break; // added to one solid, it holds to all
                }
                if (!found)
                    throw std::invalid_argument("A joint does not stand within the cut face");
            }
            return feet;
        }

        constexpr std::size_t kBelow = 0;
        constexpr std::size_t kAbove = 1;

        // A triangle the plane crosses.
        struct Crossed
        {
            std::size_t                  triangle = 0;
            std::array<std::uint32_t, 3> v{};             // the vertex alone on its side first
            bool                         isUpper = false; // that vertex is above
            std::uint32_t                p       = 0;     // on v0-v1
            std::uint32_t                q       = 0;     // on v0-v2
        };

        // What the halves get of a block of triangles.
        struct Share
        {
            std::vector<Crossed>       crossed;
            std::array<std::size_t, 2> triangles{}; // of each half
        };

        // Cuts a mesh in two.
        class Splitter
        {
          public:
            Splitter(const Mesh& mesh, const Plane& plane, std::int32_t cut, const Monitor& monitor)
                : mesh_(&mesh)
                , plane_(plane)
                , cut_(cut)
                , monitor_(&monitor)
                , blocks_(mesh.triangles.size())
                , shares_(blocks_.size())
                , renumbered_(mesh.vertices.size())
            {
            }

            Halves run()
            {
                blocks_.forEach(*monitor_, [&](std::size_t block, std::size_t i) { sort(shares_[block], i); });
                close(outline());
                addVertices();

                std::array<std::size_t, 2> total{};
                for (Share& share : shares_)
                    for (const std::size_t side : {kBelow, kAbove})
                        total[side] += std::exchange(share.triangles[side], total[side]); // from here on, where the block's start
                for (const std::size_t side : {kBelow, kAbove})
                    half(side).triangles.resize(total[side] + caps_.size());
                monitor_->forEach(blocks_.size(), [&](std::size_t block) { addTriangles(block); });
                for (std::size_t i = 0; i < caps_.size(); ++i)
                {
                    const Triangle& cap                        = caps_[i];
                    const auto      on                         = [&](std::size_t side, std::size_t corner) { return firstPoint_[side] + cap.v[corner]; };
                    halves_.below.triangles[total[kBelow] + i] = {{on(kBelow, 0), on(kBelow, 1), on(kBelow, 2)}, cap.cut, cap.shell};
                    halves_.above.triangles[total[kAbove] + i] = {{on(kAbove, 0), on(kAbove, 2), on(kAbove, 1)}, cap.cut, cap.shell};
                }
                return std::move(halves_);
            }

          private:
            [[nodiscard]] bool isAbove(std::uint32_t v) const
            {
                return plane_.distance(mesh_->vertices[v]) >= 0.0;
            }

            [[nodiscard]] Mesh& half(std::size_t side)
            {
                return side == kAbove ? halves_.above : halves_.below;
            }

            // Whether the plane crosses a triangle, and what each half gets from it.
            void sort(Share& share, std::size_t i) const
            {
                const auto&               v = mesh_->triangles[i].v;
                const std::array<bool, 3> above{isAbove(v[0]), isAbove(v[1]), isAbove(v[2])};
                if (above[0] == above[1] && above[1] == above[2])
                {
                    ++share.triangles[above[0] ? kAbove : kBelow];
                    return;
                }
                const std::size_t alone = oddOne(above);
                share.crossed.push_back({i, {v[alone], v[(alone + 1) % 3], v[(alone + 2) % 3]}, above[alone], 0, 0});
                share.triangles[above[alone] ? kAbove : kBelow] += 1;
                share.triangles[above[alone] ? kBelow : kAbove] += 2;
            }

            // Finds the points the plane crosses edges at, and the outline they draw.
            std::vector<Segment> outline()
            {
                Crossings            crossings(*mesh_, plane_);
                std::vector<Segment> segments;
                for (Share& share : shares_)
                    for (Crossed& c : share.crossed)
                    {
                        const std::int32_t shell = mesh_->triangles[c.triangle].shell;
                        c.p                      = crossings.on(c.v[0], c.v[1]);
                        c.q                      = crossings.on(c.v[0], c.v[2]);
                        // The outline goes against the edge the triangle leaves on the half below.
                        segments.push_back(c.isUpper ? Segment{c.p, c.q, shell} : Segment{c.q, c.p, shell});
                    }
                points_ = std::move(crossings.points);
                return segments;
            }

            // Makes the faces that close both halves.
            void close(std::vector<Segment> segments)
            {
                const Basis       basis = plane_.basis();
                std::vector<Vec2> flat(points_.size());
                std::ranges::transform(points_, flat.begin(), [&](const Vec3& p) { return to2d(basis, p); });
                for (const auto& [region, shell] : regionsOf(std::move(segments), flat, halves_.closed))
                    std::ranges::transform(triangulate(flat, region), std::back_inserter(caps_),
                                           [cut = cut_, from = shell](const std::array<std::uint32_t, 3>& corners) { return Triangle{corners, cut, from}; });
            }

            // Those of the mesh on that side, then every crossing point, as both halves use them all.
            void addVertices()
            {
                distribute(
                    *monitor_, mesh_->vertices.size(), 2, [&](std::size_t v) { return isAbove(static_cast<std::uint32_t>(v)) ? 1U : 0U; },
                    [&](std::size_t side, std::size_t count) {
                        firstPoint_[side] = static_cast<std::uint32_t>(count);
                        half(side).vertices.resize(count + points_.size());
                        std::ranges::copy(points_, half(side).vertices.begin() + static_cast<std::ptrdiff_t>(count));
                    },
                    [&](std::size_t v, std::uint32_t side, std::uint32_t at) {
                        half(side).vertices[at] = mesh_->vertices[v];
                        renumbered_[v]          = at;
                    });
            }

            // Writes those of a block, in the order of the mesh.
            void addTriangles(std::size_t block)
            {
                const Share&               share = shares_[block];
                std::array<std::size_t, 2> next  = share.triangles;
                const auto                 add   = [&](std::size_t side, std::uint32_t a, std::uint32_t b, std::uint32_t c, const Triangle& like) {
                    half(side).triangles[next[side]++] = {{a, b, c}, like.cut, like.shell};
                };
                auto              crossed = share.crossed.begin();
                const std::size_t last    = blocks_.end(block);
                for (std::size_t i = blocks_.begin(block); i < last; ++i)
                {
                    const Triangle& t = mesh_->triangles[i];
                    if (crossed == share.crossed.end() || crossed->triangle != i)
                    {
                        add(isAbove(t.v[0]) ? kAbove : kBelow, renumbered_[t.v[0]], renumbered_[t.v[1]], renumbered_[t.v[2]], t);
                        continue;
                    }
                    const Crossed&    c        = *crossed++;
                    const std::size_t corner   = c.isUpper ? kAbove : kBelow;
                    const std::size_t opposite = c.isUpper ? kBelow : kAbove;
                    add(corner, renumbered_[c.v[0]], firstPoint_[corner] + c.p, firstPoint_[corner] + c.q, t);

                    // The rest is the quadrilateral p, v1, v2, q. Its diagonal depends on
                    // where the points are only, so that two coincident faces cut by the
                    // same plane still match.
                    const std::array<std::uint32_t, 4> quad{firstPoint_[opposite] + c.p, renumbered_[c.v[1]], renumbered_[c.v[2]], firstPoint_[opposite] + c.q};
                    const std::array<const Vec3*, 4>   at{&points_[c.p], &mesh_->vertices[c.v[1]], &mesh_->vertices[c.v[2]], &points_[c.q]};
                    const auto                         s = static_cast<std::size_t>(
                        std::ranges::min_element(at, [](const Vec3* a, const Vec3* b) { return lexicographicallyLess(*a, *b); }) - at.begin());
                    add(opposite, quad[s], quad[(s + 1) % 4], quad[(s + 2) % 4], t);
                    add(opposite, quad[s], quad[(s + 2) % 4], quad[(s + 3) % 4], t);
                }
            }

            const Mesh*                              mesh_;
            Plane                                    plane_;
            std::int32_t                             cut_;
            const Monitor*                           monitor_;
            Blocks                                   blocks_;
            std::vector<Share>                       shares_;
            std::vector<Vec3>                        points_; // where the plane crosses edges
            std::vector<Triangle>                    caps_;   // of the half below, on points
            std::array<std::uint32_t, 2>             firstPoint_{};
            occt::UninitializedVector<std::uint32_t> renumbered_;
            Halves                                   halves_;
        };

        using ByCut = std::map<std::int32_t, std::vector<std::uint32_t>>;

        ByCut facesByCut(const Mesh& part, const Monitor& monitor)
        {
            return gather(
                monitor, part.triangles.size(), ByCut{},
                [&](ByCut& found, std::size_t i) {
                    if (const std::int32_t cut = part.triangles[i].cut; cut >= 0)
                        found[cut].push_back(static_cast<std::uint32_t>(i));
                },
                [](ByCut& all, const ByCut& more) {
                    for (const auto& [cut, triangles] : more)
                        all[cut].insert(all[cut].end(), triangles.begin(), triangles.end());
                });
        }
    } // namespace

    Halves split(const Mesh& mesh, const Plane& plane, std::int32_t cut, const Monitor& monitor)
    {
        return Splitter(mesh, plane, cut, monitor).run();
    }

    CutFaces::CutFaces(const Mesh& part, const Monitor& monitor)
        : byCut_(facesByCut(part, monitor))
    { }

    std::span<const std::uint32_t> CutFaces::on(std::int32_t cut) const
    {
        const auto found = byCut_.find(cut);
        return found == byCut_.end() ? std::span<const std::uint32_t>{} : std::span<const std::uint32_t>(found->second);
    }

    std::vector<std::int32_t> CutFaces::cuts() const
    {
        std::vector<std::int32_t> result;
        result.reserve(byCut_.size());
        for (const auto& [cut, triangles] : byCut_)
            result.push_back(cut);
        return result;
    }

    std::vector<bool> standWithinFace(const Mesh& part, std::span<const std::uint32_t> triangles, const Plane& plane, Side side,
                                      std::span<const Loft> lofts)
    {
        const Face        face = faceOf(part, triangles, plane.basis(), side);
        std::vector<bool> stands(lofts.size());
        std::ranges::transform(lofts, stands.begin(), [&](const Loft& loft) {
            return std::ranges::any_of(face.regions, [&](const auto& r) { return standsIn(r.first, face.points, loft.front().outline); });
        });
        return stands;
    }

    void addLofts(Mesh& part, const Plane& plane, std::int32_t cut, Side side, std::span<const Loft> lofts)
    {
        if (lofts.empty())
            return;
        const Basis basis = plane.basis();
        const bool  flip  = side == Side::Above;
        Face        face  = faceOf(part, CutFaces(part).on(cut), basis, side);
        if (face.regions.empty())
            throw std::invalid_argument("The part has no face on this cut");

        const std::size_t outlinePoints = face.points.size();
        const auto        feet          = digFeet(face, lofts, side);

        std::erase_if(part.triangles, [&](const Triangle& t) { return t.cut == cut; });
        for (std::size_t p = outlinePoints; p < face.points.size(); ++p)
        {
            face.vertices.push_back(static_cast<std::uint32_t>(part.vertices.size()));
            part.vertices.push_back(to3d(basis, plane.offset, face.points[p]));
        }
        for (const auto& [region, shell] : face.regions)
            for (const auto& t : triangulate(face.points, region))
            {
                std::array<std::uint32_t, 3> v{face.vertices[t[0]], face.vertices[t[1]], face.vertices[t[2]]};
                if (flip)
                    std::swap(v[1], v[2]);
                part.triangles.push_back({v, cut, shell});
            }
        for (const auto& [loft, start, shell] : feet)
        {
            const auto begin = face.vertices.begin() + static_cast<std::ptrdiff_t>(start);
            addWalls(part, plane, *loft, {begin, begin + static_cast<std::ptrdiff_t>(loft->front().outline.size())}, shell, side);
        }
    }
} // namespace geometry::section
