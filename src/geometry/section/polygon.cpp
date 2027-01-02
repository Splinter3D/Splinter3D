#include "geometry/section/polygon.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numeric>
#include <optional>
#include <utility>

namespace geometry::section
{
    namespace
    {
        struct Point
        {
            std::int64_t x = 0;
            std::int64_t y = 0;

            friend bool operator==(const Point&, const Point&) = default;
        };

        // Twice the area of abc, exactly: coordinates stay within +-2^29, so
        // differences fit 2^30 and their products 2^60.
        std::int64_t orient(const Point& a, const Point& b, const Point& c) noexcept
        {
            return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
        }

        /**
         * Triangulates one region by clipping ears off a circular list of
         * its points. Holes are first joined to the outline by a bridge
         * (two coincident edges), which makes the region a single outline.
         */
        class EarClipper
        {
          public:
            EarClipper(std::span<const Vec2> points, const Region& region)
            {
                nodes_.reserve(std::accumulate(region.holes.begin(), region.holes.end(), region.outer.size() + 2 * region.holes.size(),
                                               [](std::size_t count, const auto& hole) { return count + hole.size(); }));
                prepareScale(points, region);
                addLoop(points, region.outer); // from the first node on
                for (const auto& hole : region.holes)
                    if (!hole.empty())
                        holes_.push_back(leftmost(addLoop(points, hole)));
            }

            std::vector<std::array<std::uint32_t, 3>> run()
            {
                if (nodes_.empty())
                    return {};
                joinHoles();
                buildGrid();
                clip();
                return std::move(triangles_);
            }

          private:
            struct Node
            {
                Point         p;
                std::uint32_t id   = 0; // the caller's index
                std::uint32_t prev = 0;
                std::uint32_t next = 0;
                bool          gone = false;
            };

            // How strict the search for the next ear is; relaxed only when no ear passes.
            enum class Pass : std::uint8_t
            {
                Clean,      // a real triangle with no other point in it or on its edges
                Flat,       // three points in line, or two that coincide: covers nothing
                Overlap,    // a real triangle, whatever is in it (the outline crosses itself)
                Degenerate, // anything, so that the clipping always ends
            };

            void prepareScale(std::span<const Vec2> points, const Region& region)
            {
                Vec2 min{std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity()};
                Vec2 max{-min.x, -min.y};
                for (const auto i : region.outer)
                {
                    min = {std::min(min.x, points[i].x), std::min(min.y, points[i].y)};
                    max = {std::max(max.x, points[i].x), std::max(max.y, points[i].y)};
                }
                const double size = std::max({max.x - min.x, max.y - min.y, 1e-9});
                center_           = (min + max) * 0.5;
                scale_            = static_cast<double>(std::int64_t{1} << 29U) / size;
            }

            [[nodiscard]] Point toPoint(const Vec2& p) const
            {
                // Clamped: a hole of a broken mesh may lie outside its outline.
                constexpr auto kLimit = static_cast<double>(std::int64_t{1} << 29U);
                return {static_cast<std::int64_t>(std::llround(std::clamp((p.x - center_.x) * scale_, -kLimit, kLimit))),
                        static_cast<std::int64_t>(std::llround(std::clamp((p.y - center_.y) * scale_, -kLimit, kLimit)))};
            }

            // Appends a loop as a circular list; returns its first node.
            std::uint32_t addLoop(std::span<const Vec2> points, const Loop& loop)
            {
                const auto start = static_cast<std::uint32_t>(nodes_.size());
                const auto size  = static_cast<std::uint32_t>(loop.size());
                for (std::uint32_t i = 0; i < size; ++i)
                    nodes_.push_back({toPoint(points[loop[i]]), loop[i], start + (i + size - 1) % size, start + (i + 1) % size, false});
                return start;
            }

            [[nodiscard]] std::uint32_t leftmost(std::uint32_t start) const
            {
                std::uint32_t best = start;
                for (std::uint32_t n = nodes_[start].next; n != start; n = nodes_[n].next)
                    if (nodes_[n].p.x < nodes_[best].p.x || (nodes_[n].p.x == nodes_[best].p.x && nodes_[n].p.y < nodes_[best].p.y))
                        best = n;
                return best;
            }

            // visit(n) for each node of the outline, once around.
            template <typename Visit>
            void forEachNode(const Visit& visit) const
            {
                visit(first_);
                for (std::uint32_t n = nodes_[first_].next; n != first_; n = nodes_[n].next)
                    visit(n);
            }

            void joinHoles()
            {
                // Left to right: a hole can then be joined to the outline or to a hole already joined.
                std::ranges::stable_sort(holes_, [this](std::uint32_t a, std::uint32_t b) { return nodes_[a].p.x < nodes_[b].p.x; });
                for (const auto hole : holes_)
                    bridge(findBridge(hole), hole);
            }

            // Where a segment from the hole's leftmost point can reach the outline without crossing it.
            [[nodiscard]] std::uint32_t findBridge(std::uint32_t hole) const
            {
                const Point& h = nodes_[hole].p;
                // The outline's edge first met going left from h.
                double                       bestX = -std::numeric_limits<double>::infinity();
                std::optional<std::uint32_t> found;
                forEachNode([&](std::uint32_t n) {
                    const Point& a = nodes_[n].p;
                    const Point& b = nodes_[nodes_[n].next].p;
                    // The inside is on the left of a downward edge: only those face h.
                    if (a.y >= h.y && b.y <= h.y && a.y != b.y)
                    {
                        const double x = static_cast<double>(a.x) + static_cast<double>(h.y - a.y) * static_cast<double>(b.x - a.x) /
                                                                        static_cast<double>(b.y - a.y);
                        if (x <= static_cast<double>(h.x) && x > bestX)
                        {
                            bestX = x;
                            found = a.x < b.x ? n : nodes_[n].next;
                        }
                    }
                });
                if (!found)
                    return nearest(h);
                return visibleFrom(h, bestX, *found);
            }

            // The end of the edge met may be hidden by a corner of the outline
            // inside the triangle (h, the point met, that end): then the
            // corner seen at the smallest angle is visible.
            [[nodiscard]] std::uint32_t visibleFrom(const Point& h, double metX, std::uint32_t end) const
            {
                const Point   met{static_cast<std::int64_t>(std::floor(metX)), h.y};
                const Point   corner      = nodes_[end].p;
                std::uint32_t best        = end;
                double        bestTangent = std::numeric_limits<double>::infinity();
                forEachNode([&](std::uint32_t n) {
                    const Point& p = nodes_[n].p;
                    if (p.x < h.x && p.x >= std::min(corner.x, met.x) && inTriangle(h, met, corner, p) && locallyInside(n, h))
                    {
                        const double tangent = std::abs(static_cast<double>(h.y - p.y)) / static_cast<double>(h.x - p.x);
                        if (tangent < bestTangent || (tangent == bestTangent && p.x > nodes_[best].p.x))
                        {
                            best        = n;
                            bestTangent = tangent;
                        }
                    }
                });
                return best;
            }

            // Whether the segment from node n to p starts inside the outline.
            [[nodiscard]] bool locallyInside(std::uint32_t n, const Point& p) const
            {
                const Point& a    = nodes_[n].p;
                const Point& prev = nodes_[nodes_[n].prev].p;
                const Point& next = nodes_[nodes_[n].next].p;
                if (orient(prev, a, next) >= 0)
                    return orient(a, p, prev) >= 0 && orient(a, next, p) >= 0;
                return orient(a, p, prev) > 0 || orient(a, next, p) > 0;
            }

            // Closed triangle, whichever way it turns.
            [[nodiscard]] static bool inTriangle(const Point& a, const Point& b, const Point& c, const Point& p)
            {
                const auto o1 = orient(a, b, p);
                const auto o2 = orient(b, c, p);
                const auto o3 = orient(c, a, p);
                return (o1 >= 0 && o2 >= 0 && o3 >= 0) || (o1 <= 0 && o2 <= 0 && o3 <= 0);
            }

            [[nodiscard]] std::uint32_t nearest(const Point& h) const
            {
                std::uint32_t best         = first_;
                double        bestDistance = std::numeric_limits<double>::infinity();
                forEachNode([&](std::uint32_t n) {
                    const double d = std::hypot(static_cast<double>(nodes_[n].p.x - h.x), static_cast<double>(nodes_[n].p.y - h.y));
                    if (d < bestDistance)
                    {
                        best         = n;
                        bestDistance = d;
                    }
                });
                return best;
            }

            // Joins the loop through `hole` to the outline at `at`: at -> hole ... hole' -> at' -> what followed at.
            void bridge(std::uint32_t at, std::uint32_t hole)
            {
                const auto at2   = static_cast<std::uint32_t>(nodes_.size());
                const auto hole2 = at2 + 1;
                nodes_.push_back(nodes_[at]);
                nodes_.push_back(nodes_[hole]);
                const std::uint32_t after = nodes_[at].next;
                const std::uint32_t last  = nodes_[hole].prev;

                nodes_[at].next    = hole;
                nodes_[hole].prev  = at;
                nodes_[last].next  = hole2;
                nodes_[hole2].prev = last;
                nodes_[hole2].next = at2;
                nodes_[at2].prev   = hole2;
                nodes_[at2].next   = after;
                nodes_[after].prev = at2;
                if (last == hole) // a hole of a single point
                {
                    nodes_[hole].next  = hole2;
                    nodes_[hole2].prev = hole;
                }
            }

            // Points that could stop an ear: those that are not convex
            // corners, in a grid so that a triangle only looks around itself.
            void buildGrid()
            {
                std::vector<std::uint32_t> blockers;
                for (std::uint32_t n = 0; n < nodes_.size(); ++n)
                    if (!convex(n))
                        blockers.push_back(n);
                side_ = std::clamp<std::int64_t>(static_cast<std::int64_t>(std::sqrt(static_cast<double>(blockers.size()))), 1, 256);
                cells_.assign(static_cast<std::size_t>(side_ * side_), {});
                for (const auto n : blockers)
                    cells_[static_cast<std::size_t>(cellOf(nodes_[n].p.y) * side_ + cellOf(nodes_[n].p.x))].push_back(n);
            }

            [[nodiscard]] std::int64_t cellOf(std::int64_t coordinate) const
            {
                constexpr std::int64_t kLimit = std::int64_t{1} << 29U;
                return std::clamp<std::int64_t>((coordinate + kLimit) * side_ / (2 * kLimit), 0, side_ - 1);
            }

            [[nodiscard]] bool convex(std::uint32_t n) const
            {
                return orient(nodes_[nodes_[n].prev].p, nodes_[n].p, nodes_[nodes_[n].next].p) > 0;
            }

            // Whether another point is in the triangle of the corner n, or on its edges.
            [[nodiscard]] bool blocked(std::uint32_t n) const
            {
                const Point& a    = nodes_[nodes_[n].prev].p;
                const Point& b    = nodes_[n].p;
                const Point& c    = nodes_[nodes_[n].next].p;
                const auto   x0   = cellOf(std::min({a.x, b.x, c.x}));
                const auto   x1   = cellOf(std::max({a.x, b.x, c.x}));
                const auto   y0   = cellOf(std::min({a.y, b.y, c.y}));
                const auto   y1   = cellOf(std::max({a.y, b.y, c.y}));
                const auto   stop = [&](std::uint32_t m) {
                    const Point& p = nodes_[m].p;
                    // The corners themselves, and their twins on a bridge, don't count.
                    if (nodes_[m].gone || p == a || p == b || p == c)
                        return false;
                    return orient(a, b, p) >= 0 && orient(b, c, p) >= 0 && orient(c, a, p) >= 0;
                };
                for (auto y = y0; y <= y1; ++y)
                    for (auto x = x0; x <= x1; ++x)
                        if (std::ranges::any_of(cells_[static_cast<std::size_t>(y * side_ + x)], stop))
                            return true;
                return false;
            }

            [[nodiscard]] bool isEar(std::uint32_t n, Pass pass) const
            {
                switch (pass)
                {
                    case Pass::Clean:
                        return convex(n) && !blocked(n);
                    case Pass::Flat:
                        return orient(nodes_[nodes_[n].prev].p, nodes_[n].p, nodes_[nodes_[n].next].p) == 0;
                    case Pass::Overlap:
                        return convex(n);
                    case Pass::Degenerate:
                    default:
                        return true;
                }
            }

            void clip()
            {
                std::size_t left = 0;
                for (std::uint32_t n = first_, started = 0; n != first_ || started == 0; n = nodes_[n].next, started = 1)
                    ++left;
                if (left < 3)
                    return;
                triangles_.reserve(left - 2);

                std::uint32_t n       = first_;
                std::size_t   refused = 0; // corners in a row that were no ears
                Pass          pass    = Pass::Clean;
                while (left > 3)
                {
                    if (isEar(n, pass))
                    {
                        emit(n);
                        nodes_[n].gone              = true;
                        nodes_[nodes_[n].prev].next = nodes_[n].next;
                        nodes_[nodes_[n].next].prev = nodes_[n].prev;
                        // On to the corner after next: fans of slivers around one point otherwise.
                        n       = nodes_[nodes_[n].next].next;
                        refused = 0;
                        pass    = Pass::Clean;
                        --left;
                        continue;
                    }
                    n = nodes_[n].next;
                    if (++refused < left)
                        continue;
                    refused = 0;
                    pass    = static_cast<Pass>(std::to_underlying(pass) + 1); // Degenerate refuses nothing: never past it
                }
                emit(n);
            }

            void emit(std::uint32_t n)
            {
                triangles_.push_back({nodes_[nodes_[n].prev].id, nodes_[n].id, nodes_[nodes_[n].next].id});
            }

            std::vector<Node>                         nodes_;
            std::vector<std::uint32_t>                holes_; // leftmost node of each
            std::vector<std::vector<std::uint32_t>>   cells_;
            std::int64_t                              side_  = 1;
            std::uint32_t                             first_ = 0;
            Vec2                                      center_;
            double                                    scale_ = 1.0;
            std::vector<std::array<std::uint32_t, 3>> triangles_;
        };
    } // namespace

    double signedArea(std::span<const Vec2> points, std::span<const std::uint32_t> loop)
    {
        if (loop.size() < 3)
            return 0.0;
        const Vec2 origin = points[loop[0]];
        double     sum    = 0.0;
        for (std::size_t i = 1; i + 1 < loop.size(); ++i)
            sum += cross(points[loop[i]] - origin, points[loop[i + 1]] - origin);
        return sum * 0.5;
    }

    int windingNumber(std::span<const Vec2> points, std::span<const std::uint32_t> loop, const Vec2& p)
    {
        int winding = 0;
        for (std::size_t i = 0; i < loop.size(); ++i)
        {
            const Vec2& a = points[loop[i]];
            const Vec2& b = points[loop[(i + 1) % loop.size()]];
            if (a.y <= p.y && b.y > p.y && cross(b - a, p - a) > 0.0)
                ++winding;
            else if (a.y > p.y && b.y <= p.y && cross(b - a, p - a) < 0.0)
                --winding;
        }
        return winding;
    }

    std::vector<Region> groupLoops(std::span<const Vec2> points, std::vector<Loop> loops)
    {
        std::vector<Region> regions;
        std::vector<Loop>   holes;
        for (auto& loop : loops)
        {
            const double area = signedArea(points, loop);
            if (area >= 0.0)
                regions.push_back({std::move(loop), {}, area});
            else
                holes.push_back(std::move(loop));
        }
        const std::size_t outlines = regions.size();
        for (auto& hole : holes)
        {
            // Three points vote: one may lie right on another outline.
            const auto inside = [&](const Region& region) {
                int votes = 0;
                for (const std::size_t at : {std::size_t{0}, hole.size() / 3, 2 * hole.size() / 3})
                    votes += windingNumber(points, region.outer, points[hole[at]]) != 0 ? 1 : 0;
                return votes >= 2;
            };
            Region*      parent = nullptr;
            const double area   = signedArea(points, hole);
            for (std::size_t i = 0; i < outlines; ++i)
            {
                const double outline = signedArea(points, regions[i].outer);
                if (outline > -area && (parent == nullptr || outline < signedArea(points, parent->outer)) && inside(regions[i]))
                    parent = &regions[i];
            }
            if (parent != nullptr)
            {
                parent->area += area;
                parent->holes.push_back(std::move(hole));
            }
            else
                regions.push_back({std::move(hole), {}, area});
        }
        return regions;
    }

    std::vector<std::array<std::uint32_t, 3>> triangulate(std::span<const Vec2> points, const Region& region)
    {
        if (region.area >= 0.0 || !region.holes.empty())
            return EarClipper(points, region).run();

        // A clockwise outline: the triangles of the same one turned around, turned back.
        Region turned = region;
        std::ranges::reverse(turned.outer);
        auto triangles = EarClipper(points, turned).run();
        for (auto& t : triangles)
            std::swap(t[1], t[2]);
        return triangles;
    }
} // namespace geometry::section
