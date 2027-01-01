#include "geometry/section/unite.hpp"

#include "geometry/section/cut.hpp"
#include "geometry/section/error.hpp"
#include "geometry/section/forest.hpp"
#include "geometry/section/numbered.hpp"
#include "geometry/section/parallel.hpp"
#include "geometry/section/polygon.hpp"
#include "geometry/section/triangle_pair.hpp"
#include "geometry/section/triangle_tree.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <iterator>
#include <limits>
#include <numeric>
#include <span>
#include <stdexcept>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace geometry::section
{
    namespace
    {
        constexpr double kInfinity = std::numeric_limits<double>::infinity();

        // Where an edge goes through a triangle of the other solid.
        struct Point
        {
            bool          isOfA = true; // the edge
            std::uint32_t from  = 0;    // its vertices, the lowest first
            std::uint32_t to    = 0;
            std::uint32_t face  = 0;
            int           sign  = 0; // how many more times the surface is kept after it than before
            Vec3          at;

            // Both triangles around the edge find it.
            [[nodiscard]] auto key() const noexcept
            {
                return std::tuple(!isOfA, from, to, face);
            }

            [[nodiscard]] auto edge() const noexcept
            {
                return std::tuple(!isOfA, from, to);
            }
        };

        // Where two triangles go through each other, as a side of A's: what is kept of it is on the left. Of B's, the other way.
        struct Seam
        {
            std::uint32_t a    = 0; // triangles
            std::uint32_t b    = 0;
            std::uint32_t from = 0; // points
            std::uint32_t to   = 0;
        };

        struct Found
        {
            std::vector<Point> points;
            std::vector<Seam>  seams;
        };

        // A side of what is kept of a triangle, which is on its left.
        struct Border
        {
            std::uint32_t from = 0;
            std::uint32_t to   = 0;
        };

        // How many times each surface is kept, from how many times it is inside the other solid: start + step x times. Less than 0: turned over.
        struct Counting
        {
            int ofA  = 1;
            int ofB  = 1;
            int step = -1;

            [[nodiscard]] static constexpr Counting of(Combination how)
            {
                return how == Combination::Without ? Counting{.ofA = 1, .ofB = 0, .step = -1} : Counting{.ofA = 0, .ofB = 0, .step = 1};
            }
        };

        // How many times the surface around each vertex is kept: once outside
        // the other solid, not at all inside. Where a surface goes through
        // itself, its inside counts more than once, and this can be anything.
        class Kept
        {
          public:
            // touched: which triangles have a seam, empty if none has. countOf(v): of one vertex. Those an edge joins without going through the other solid share theirs.
            template <typename IsCut, typename CountOf>
            Kept(const Mesh& mesh, std::vector<char> touched, const IsCut& isCut, const CountOf& countOf, const Monitor& monitor)
                : groups_(mesh.vertices.size(), monitor)
                , counts_(mesh.vertices.size(), 0)
                , touched_(std::move(touched))
            {
                forEachItem(monitor, mesh.triangles.size(), [&](std::size_t i) {
                    const Triangle& t = mesh.triangles[i];
                    if (!isTouched(i))
                    {
                        groups_.join(t.v[0], t.v[1]);
                        groups_.join(t.v[1], t.v[2]);
                        return;
                    }
                    for (std::size_t e = 0; e < 3; ++e)
                        if (const auto [from, to] = std::minmax(t.v[e], t.v[(e + 1) % 3]); !isCut(from, to))
                            groups_.join(from, to);
                });
                const auto roots = gather(
                    monitor, mesh.vertices.size(), std::vector<std::uint32_t>{},
                    [&](std::vector<std::uint32_t>& found, std::size_t v) {
                        if (groups_.root(static_cast<std::uint32_t>(v)) == v)
                            found.push_back(static_cast<std::uint32_t>(v));
                    },
                    [](std::vector<std::uint32_t>& all, const std::vector<std::uint32_t>& more) { all.insert(all.end(), more.begin(), more.end()); });
                forEachItem(monitor, roots.size(), [&](std::size_t i) { counts_[roots[i]] = countOf(roots[i]); });
            }

            [[nodiscard]] int operator()(std::uint32_t vertex)
            {
                return counts_[groups_.root(vertex)];
            }

            // Of a triangle as it is: those with seams are made again.
            [[nodiscard]] int ofWhole(std::size_t triangle, std::uint32_t corner)
            {
                return isTouched(triangle) ? 0 : (*this)(corner);
            }

          private:
            [[nodiscard]] bool isTouched(std::size_t triangle) const
            {
                return !touched_.empty() && touched_[triangle] != 0;
            }

            Forest            groups_;
            std::vector<int>  counts_;  // at the root of each group
            std::vector<char> touched_; // by triangle: whether it has a seam; empty if none has
        };

        class Union
        {
          public:
            // tolerance: points that close are as good as one.
            Union(const Mesh& a, const Mesh& b, double tolerance, const Monitor& monitor, const Counting& counting = {})
                : a_(&a)
                , b_(&b)
                , counting_(counting)
                , tolerance_(tolerance)
                , monitor_(&monitor)
            { }

            [[nodiscard]] Mesh run()
            {
                const Box3 boxA = bounds(*a_, *monitor_);
                const Box3 boxB = bounds(*b_, *monitor_);
                if (a_->triangles.empty() || b_->triangles.empty() || !boxA.overlaps(boxB))
                    return together();
                shared_ = {{std::max(boxA.min.x, boxB.min.x), std::max(boxA.min.y, boxB.min.y), std::max(boxA.min.z, boxB.min.z)},
                           {std::min(boxA.max.x, boxB.max.x), std::min(boxA.max.y, boxB.max.y), std::min(boxA.max.z, boxB.max.z)}};

                // What is over the corners of A there, and under those of B, tells which are inside the other.
                Box3 up    = shared_;
                up.max.z   = kInfinity;
                Box3 down  = shared_;
                down.min.z = -kInfinity;
                const TriangleTree treeB(*b_, up, *monitor_);
                const auto         around = trianglesIn(*a_, shared_, *monitor_);
                grow(around);
                monitor_->report(0.3);
                find(around, treeB);
                monitor_->report(0.6);

                Kept keptA(
                    *a_, touched(*a_, &Seam::a), [&](std::uint32_t from, std::uint32_t to) { return !pointsOn(true, from, to).empty(); },
                    [&](std::uint32_t v) { return counting_.ofA + counting_.step * insideB(v, boxB, treeB); }, *monitor_);
                const TriangleTree treeA(*a_, down, *monitor_);
                Kept               keptB(
                    *b_, touched(*b_, &Seam::b), [&](std::uint32_t from, std::uint32_t to) { return !pointsOn(false, from, to).empty(); },
                    [&](std::uint32_t v) { return counting_.ofB + counting_.step * insideA(v, boxA, treeA); }, *monitor_);
                monitor_->report(0.8);
                return put(keptA, keptB);
            }

          private:
            [[nodiscard]] Corner cornerOfA(std::uint32_t v) const
            {
                return {a_->vertices[v], out_[v]};
            }

            [[nodiscard]] std::array<Corner, 3> cornersOfA(const Triangle& t) const
            {
                return {cornerOfA(t.v[0]), cornerOfA(t.v[1]), cornerOfA(t.v[2])};
            }

            [[nodiscard]] bool isUnion() const
            {
                return counting_.ofB == 1;
            }

            // The two side by side, where they are clear of each other.
            [[nodiscard]] Mesh together() const
            {
                Mesh all = counting_.ofA == 1 ? *a_ : Mesh{};
                if (!isUnion())
                    return all;
                const auto first = static_cast<std::uint32_t>(all.vertices.size());
                all.vertices.insert(all.vertices.end(), b_->vertices.begin(), b_->vertices.end());
                std::ranges::transform(b_->triangles, std::back_inserter(all.triangles), [&](const Triangle& t) { return relabeled(t, [&](std::uint32_t v) { return v + first; }); });
                return all;
            }

            // Which way the corners of A go as it grows: away from the faces around them; into it as it shrinks, unless the two are united.
            // Only matters near B.
            void grow(const std::vector<std::uint32_t>& around)
            {
                out_.assign(a_->vertices.size(), {});
                for (const std::uint32_t i : around)
                {
                    const Triangle& t      = a_->triangles[i];
                    const auto      c      = a_->corners(t);
                    const Vec3      normal = cross(c[1] - c[0], c[2] - c[0]) * (isUnion() ? 1.0 : -1.0);
                    for (const auto v : t.v)
                        out_[v] = out_[v] + normal;
                }
            }

            void find(const std::vector<std::uint32_t>& around, const TriangleTree& treeB)
            {
                constexpr std::size_t kBlock = 2048; // triangles: some have many more near them than others
                const std::size_t     blocks = (around.size() + kBlock - 1) / kBlock;
                std::vector<Found>    found(blocks);
                monitor_->forEach(blocks, [&](std::size_t block) {
                    for (std::size_t i = block * kBlock; i < std::min((block + 1) * kBlock, around.size()); ++i)
                    {
                        const Triangle& t       = a_->triangles[around[i]];
                        const auto      corners = cornersOfA(t);
                        const auto      ways    = waysOf(t);
                        treeB.find(boxOf(*a_, around[i]), [&](std::uint32_t other) { meet(around[i], corners, ways, other, found[block]); });
                    }
                });

                // Number the points: both triangles around an edge found them.
                const std::size_t total = std::accumulate(found.begin(), found.end(), std::size_t{0}, [](std::size_t sum, const Found& f) { return sum + f.points.size(); });

                struct Ref
                {
                    std::uint32_t block = 0;
                    std::uint32_t at    = 0;
                };

                std::vector<Ref> refs;
                refs.reserve(total);
                std::vector<std::vector<std::uint32_t>> number(found.size());
                for (std::size_t block = 0; block < found.size(); ++block)
                {
                    number[block].resize(found[block].points.size());
                    for (std::size_t i = 0; i < found[block].points.size(); ++i)
                        refs.push_back({static_cast<std::uint32_t>(block), static_cast<std::uint32_t>(i)});
                }
                const auto pointAt = [&](const Ref& ref) -> const Point& { return found[ref.block].points[ref.at]; };
                std::ranges::sort(refs, {}, [&](const Ref& ref) { return pointAt(ref).key(); });
                for (const Ref& ref : refs)
                {
                    if (points_.empty() || points_.back().key() != pointAt(ref).key())
                        points_.push_back(pointAt(ref));
                    number[ref.block][ref.at] = static_cast<std::uint32_t>(points_.size() - 1);
                }
                for (std::size_t block = 0; block < found.size(); ++block)
                    for (Seam seam : found[block].seams)
                    {
                        seam.from = number[block][seam.from];
                        seam.to   = number[block][seam.to];
                        seams_.push_back(seam);
                    }
            }

            // Where two triangles go through each other, if they do.
            void meet(std::uint32_t faceA, const std::array<Corner, 3>& cornersA, const std::array<Way, 3>& waysA, std::uint32_t faceB, Found& found) const
            {
                const Triangle&    a     = a_->triangles[faceA];
                const Triangle&    b     = b_->triangles[faceB];
                const auto         waysB = waysOf(b);
                const TrianglePair pair(cornersA, waysA, b_->corners(b), waysB);
                if (!pair.any)
                    return;
                // A side of what is kept of a triangle that starts at a point needs another that ends there, and the other way round.
                std::array<std::vector<std::uint32_t>, 2> ends;
                auto& [from, to] = ends; // of the seam, as a side of A's
                const auto add   = [&](bool isOfA, const Triangle& t, const Way& way, std::uint32_t face, const Piercing& piercing) {
                    if (piercing.sign == 0)
                        return;
                    const int  sign = piercing.sign * -counting_.step; // found as for a union
                    const auto at   = static_cast<std::uint32_t>(found.points.size());
                    found.points.push_back({isOfA, t.v[way.from], t.v[way.to], face, sign, piercing.at});
                    const bool starts = (sign > 0) == way.isForward; // going around its triangle
                    auto&      end    = ends[starts == isOfA ? 1 : 0];
                    end.insert(end.end(), static_cast<std::size_t>(std::abs(piercing.sign)), at);
                };
                for (std::size_t e = 0; e < 3; ++e)
                {
                    add(true, a, waysA[e], faceB, pair.ofA[e]);
                    add(false, b, waysB[e], faceA, pair.ofB[e]);
                }
                if (from.size() != to.size())
                    throw std::logic_error("unite(): a seam has no end");
                if (from.size() > 1)
                {
                    const Vec3 along = cross(cross(cornersA[1].at - cornersA[0].at, cornersA[2].at - cornersA[0].at), normalOf(b));
                    const auto place = [&](std::uint32_t p) { return dot(along, found.points[p].at); };
                    std::ranges::sort(from, {}, place);
                    std::ranges::sort(to, {}, place);
                }
                for (std::size_t i = 0; i < from.size(); ++i)
                    found.seams.push_back({faceA, faceB, from[i], to[i]});
            }

            [[nodiscard]] Vec3 normalOf(const Triangle& ofB) const
            {
                const auto c = b_->corners(ofB);
                return cross(c[1] - c[0], c[2] - c[0]);
            }

            // Which triangles have a seam.
            [[nodiscard]] std::vector<char> touched(const Mesh& mesh, std::uint32_t Seam::* face) const
            {
                std::vector<char> is(seams_.empty() ? 0 : mesh.triangles.size(), 0);
                for (const Seam& seam : seams_)
                    is[seam.*face] = 1;
                return is;
            }

            // The points on an edge, its lowest vertex first.
            [[nodiscard]] std::span<const Point> pointsOn(bool isOfA, std::uint32_t from, std::uint32_t to) const
            {
                const auto range = std::ranges::equal_range(points_, std::tuple(!isOfA, from, to), {}, &Point::edge);
                return {range.begin(), range.end()};
            }

            // How many times over a corner of A is inside B.
            [[nodiscard]] int insideB(std::uint32_t v, const Box3& box, const TriangleTree& treeB) const
            {
                const Corner a  = cornerOfA(v);
                Box3         up = {a.at, a.at};
                if (!box.overlaps(up))
                    return 0;
                up.max.z  = kInfinity;
                int times = 0;
                treeB.find(up, [&](std::uint32_t t) { times += insideUnder(a, b_->corners(b_->triangles[t]), waysOf(b_->triangles[t])); });
                return times;
            }

            // How many times over a corner of B is inside A.
            [[nodiscard]] int insideA(std::uint32_t v, const Box3& box, const TriangleTree& treeA) const
            {
                const Vec3 b    = b_->vertices[v];
                Box3       down = {b, b};
                if (!box.overlaps(down))
                    return 0;
                down.min.z = -kInfinity;
                int times  = 0;
                treeA.find(down, [&](std::uint32_t t) { times += insideOver(b, cornersOfA(a_->triangles[t]), waysOf(a_->triangles[t])); });
                return times;
            }

            // Numbers in the result: vertices of A, of B, then points.
            [[nodiscard]] std::uint32_t numberOf(bool isOfA, std::uint32_t v) const
            {
                return isOfA ? v : v + static_cast<std::uint32_t>(a_->vertices.size());
            }

            [[nodiscard]] std::uint32_t numberOf(const Point& point) const
            {
                return static_cast<std::uint32_t>(a_->vertices.size() + b_->vertices.size() + static_cast<std::size_t>(&point - points_.data()));
            }

            // A triangle with the numbers its corners have in the result.
            [[nodiscard]] Triangle numberedFor(bool isOfA, Triangle t, const std::unordered_map<std::uint32_t, std::uint32_t>& become) const
            {
                for (auto& v : t.v)
                {
                    v = numberOf(isOfA, v);
                    if (!become.empty())
                        if (const auto other = become.find(v); other != become.end())
                            v = other->second;
                }
                return t;
            }

            [[nodiscard]] Vec3 positionOf(std::uint32_t number) const
            {
                if (number < a_->vertices.size())
                    return a_->vertices[number];
                const std::size_t ofB = number - a_->vertices.size();
                return ofB < b_->vertices.size() ? b_->vertices[ofB] : points_[ofB - b_->vertices.size()].at;
            }

            // What is kept of an edge, as pieces along it: from each place where the surface starts being kept, to one where it stops.
            void addPieces(bool isOfA, std::uint32_t from, std::uint32_t to, bool isForward, Kept& kept, std::vector<Border>& sides) const
            {
                struct End
                {
                    double        along  = 0.0;
                    std::uint32_t number = 0;
                };

                std::vector<End> starts;
                std::vector<End> stops;
                const auto       add = [&](int times, double along, std::uint32_t number) {
                    auto& ends = times > 0 ? starts : stops;
                    ends.insert(ends.end(), static_cast<std::size_t>(std::abs(times)), End{along, number});
                };
                const auto& mesh  = isOfA ? *a_ : *b_;
                const Vec3  start = mesh.vertices[from];
                const Vec3  way   = mesh.vertices[to] - start;
                add(kept(from), -kInfinity, numberOf(isOfA, from));
                for (const Point& point : pointsOn(isOfA, from, to))
                    add(point.sign, dot(point.at - start, way), numberOf(point));
                add(-kept(to), kInfinity, numberOf(isOfA, to));
                if (starts.size() != stops.size())
                    throw std::logic_error("unite(): an edge has no end");
                std::ranges::stable_sort(starts, {}, &End::along);
                std::ranges::stable_sort(stops, {}, &End::along);
                for (std::size_t i = 0; i < starts.size(); ++i)
                    sides.push_back(isForward ? Border{starts[i].number, stops[i].number} : Border{stops[i].number, starts[i].number});
            }

            // What is kept of a triangle with seams.
            struct Face
            {
                bool                isOfA = true;
                std::uint32_t       at    = 0;
                std::vector<Border> sides;
            };

            // The triangles with seams of one of the two, and the sides of what is kept of each.
            [[nodiscard]] std::vector<Face> cutFaces(bool isOfA, Kept& kept) const
            {
                const auto faceOf = isOfA ? &Seam::a : &Seam::b;
                auto       order  = numbered<std::uint32_t>(seams_.size());
                std::ranges::stable_sort(order, {}, [&](std::uint32_t s) { return seams_[s].*faceOf; });
                std::vector<Face> faces;
                for (const std::uint32_t s : order)
                {
                    const Seam& seam = seams_[s];
                    if (faces.empty() || faces.back().at != seam.*faceOf)
                        faces.push_back({isOfA, seam.*faceOf, {}});
                    const std::uint32_t from = numberOf(points_[seam.from]);
                    const std::uint32_t to   = numberOf(points_[seam.to]);
                    faces.back().sides.push_back(isOfA ? Border{from, to} : Border{to, from});
                }
                forEachFace(faces.size(), [&](std::size_t f) {
                    const Triangle& t = (isOfA ? *a_ : *b_).triangles[faces[f].at];
                    for (const Way& way : waysOf(t))
                        addPieces(isOfA, t.v[way.from], t.v[way.to], way.isForward, kept, faces[f].sides);
                });
                return faces;
            }

            // body(f) on several threads, a few hundred at a time.
            template <typename Body>
            void forEachFace(std::size_t count, const Body& body) const
            {
                constexpr std::size_t kBlock = 256;
                monitor_->forEach((count + kBlock - 1) / kBlock, [&](std::size_t block) {
                    for (std::size_t f = block * kBlock; f < std::min((block + 1) * kBlock, count); ++f)
                        body(f);
                });
            }

            // Follows the sides of a face, sorted, around it; by place in `numbers`, those of its corners. As many sides start at each
            // corner as end there: following them comes back to the start.
            [[nodiscard]] static std::vector<Loop> loopsOf(std::span<const Border> sides, std::span<const std::uint32_t> numbers)
            {
                const auto place = [&](std::uint32_t number) {
                    const auto found = std::ranges::lower_bound(numbers, number);
                    if (found == numbers.end() || *found != number)
                        throw std::logic_error("unite(): a face has no end");
                    return static_cast<std::uint32_t>(found - numbers.begin());
                };
                std::vector<std::size_t> next(numbers.size()); // the first side from each corner not followed yet
                for (std::size_t s = sides.size(); s > 0; --s)
                    next[place(sides[s - 1].from)] = s - 1;
                std::vector<char> used(sides.size(), 0);
                std::vector<Loop> loops;
                for (std::size_t first = 0; first < sides.size(); ++first)
                {
                    Loop loop;
                    for (std::size_t s = first; s < sides.size() && used[s] == 0;)
                    {
                        used[s] = 1;
                        loop.push_back(place(sides[s].from));
                        std::size_t& free = next[place(sides[s].to)];
                        while (free < sides.size() && sides[free].from == sides[s].to && used[free] != 0)
                            ++free;
                        s = free < sides.size() && sides[free].from == sides[s].to ? free : sides.size(); // or back to the start
                    }
                    if (!loop.empty())
                        loops.push_back(std::move(loop));
                }
                return loops;
            }

            // The area the sides of a face enclose, in triangles.
            [[nodiscard]] std::vector<Triangle> fill(const Face& face) const
            {
                std::vector<std::uint32_t> numbers; // of the corners
                for (const Border& side : face.sides)
                    if (numbers.empty() || numbers.back() != side.from)
                        numbers.push_back(side.from);
                std::vector<Loop> loops = loopsOf(face.sides, numbers);

                const Mesh&       mesh    = face.isOfA ? *a_ : *b_;
                const Triangle&   whole   = mesh.triangles[face.at];
                const auto        corners = mesh.corners(whole);
                const bool        isOver  = !face.isOfA && counting_.ofB == 0 && counting_.step < 0; // turned over: seen from behind
                const Basis       basis   = Basis::around(cross(corners[1] - corners[0], corners[2] - corners[0]) * (isOver ? -1.0 : 1.0));
                std::vector<Vec2> flat(numbers.size());
                std::ranges::transform(numbers, flat.begin(), [&](std::uint32_t number) { return to2d(basis, positionOf(number) - corners[0]); });
                std::vector<Triangle> made;
                for (const Region& region : groupLoops(flat, std::move(loops)))
                    std::ranges::transform(triangulate(flat, region), std::back_inserter(made), [&](const std::array<std::uint32_t, 3>& piece) {
                        return Triangle{{numbers[piece[0]], numbers[piece[1]], numbers[piece[2]]}, whole.cut, whole.shell};
                    });
                return made;
            }

            // Corners of these faces as good as at the same place become one:
            // where the two solids touch, the sides of what growing one of
            // them left in between then cancel each other. Returns what each
            // vertex becomes, for those that change.
            [[nodiscard]] std::unordered_map<std::uint32_t, std::uint32_t> merge(std::vector<Face>& faces) const
            {
                std::vector<std::uint32_t> numbers;
                for (const Face& face : faces)
                    std::ranges::transform(face.sides, std::back_inserter(numbers), &Border::from);
                std::ranges::sort(numbers);
                const auto repeated = std::ranges::unique(numbers);
                numbers.erase(repeated.begin(), repeated.end());
                std::vector<Vec3> places(numbers.size());
                std::ranges::transform(numbers, places.begin(), [&](std::uint32_t number) { return positionOf(number); });
                const auto                                       first = mergeNear(places, tolerance_);
                std::unordered_map<std::uint32_t, std::uint32_t> become;
                for (std::size_t i = 0; i < first.size(); ++i)
                    if (first[i] != i)
                        become.emplace(numbers[i], numbers[first[i]]);

                forEachFace(faces.size(), [&](std::size_t f) {
                    std::vector<Border>& sides = faces[f].sides;
                    for (Border& side : sides)
                        for (std::uint32_t* end : {&side.from, &side.to})
                            if (const auto other = become.find(*end); other != become.end())
                                *end = other->second;
                    // Without those there and back.
                    const auto byEdge = [](const Border& s) { return std::tuple(std::min(s.from, s.to), std::max(s.from, s.to), s.from > s.to); };
                    std::ranges::sort(sides, {}, byEdge);
                    std::vector<Border> left;
                    for (const Border& side : sides)
                        if (!left.empty() && left.back().from == side.to && left.back().to == side.from)
                            left.pop_back();
                        else if (side.from != side.to)
                            left.push_back(side);
                    std::ranges::sort(left, {}, [](const Border& s) { return std::pair(s.from, s.to); });
                    sides = std::move(left);
                });
                return become;
            }

            [[nodiscard]] Mesh put(Kept& keptA, Kept& keptB) const
            {
                std::vector<Face> faces = cutFaces(true, keptA);
                std::ranges::move(cutFaces(false, keptB), std::back_inserter(faces));
                const auto                         become = merge(faces);
                std::vector<std::vector<Triangle>> made(faces.size());
                forEachFace(faces.size(), [&](std::size_t f) { made[f] = fill(faces[f]); });

                // The others are kept whole, or not at all.
                const std::size_t ofA       = a_->triangles.size();
                const auto        timesKept = [&](std::size_t i) {
                    return i < ofA ? keptA.ofWhole(i, a_->triangles[i].v[0]) : keptB.ofWhole(i - ofA, b_->triangles[i - ofA].v[0]);
                };
                const auto triangleAt = [&](std::size_t i) { return i < ofA ? numberedFor(true, a_->triangles[i], become) : numberedFor(false, b_->triangles[i - ofA], become); };
                Mesh       result;
                result.vertices.resize(a_->vertices.size() + b_->vertices.size() + points_.size());
                forEachItem(*monitor_, result.vertices.size(), [&](std::size_t i) { result.vertices[i] = positionOf(static_cast<std::uint32_t>(i)); });
                const std::vector<Triangle> more = gather(
                    *monitor_, ofA + b_->triangles.size(), std::vector<Triangle>{},
                    [&](std::vector<Triangle>& extra, std::size_t i) { // only where a surface goes through itself
                        const int times = timesKept(i);
                        if (times == 0 || times == 1)
                            return;
                        Triangle t = triangleAt(i);
                        if (times < 0)
                            std::swap(t.v[1], t.v[2]);
                        extra.insert(extra.end(), static_cast<std::size_t>(std::abs(times)), t);
                    },
                    [](std::vector<Triangle>& all, const std::vector<Triangle>& some) { all.insert(all.end(), some.begin(), some.end()); });
                distribute(
                    *monitor_, ofA + b_->triangles.size(), 1, [&](std::size_t i) { return timesKept(i) == 1 ? 0U : kNoGroup; },
                    [&](std::size_t /*group*/, std::size_t count) { result.triangles.resize(count); },
                    [&](std::size_t i, std::uint32_t /*group*/, std::uint32_t at) { result.triangles[at] = triangleAt(i); });
                result.triangles.insert(result.triangles.end(), more.begin(), more.end());
                for (const auto& some : made)
                    result.triangles.insert(result.triangles.end(), some.begin(), some.end());
                if (!become.empty())
                    std::erase_if(result.triangles, [](const Triangle& t) { return t.v[0] == t.v[1] || t.v[1] == t.v[2] || t.v[2] == t.v[0]; });
                compact(result, *monitor_);
                return result;
            }

            const Mesh*        a_;
            const Mesh*        b_;
            Counting           counting_;
            double             tolerance_;
            const Monitor*     monitor_;
            Box3               shared_; // where both have something
            std::vector<Vec3>  out_;    // by vertex of A: see Corner
            std::vector<Point> points_; // sorted
            std::vector<Seam>  seams_;
        };

        // Coordinates closer than that are as good as equal: a few times what single precision tells apart.
        double toleranceOf(const Box3& box)
        {
            const Vec3 size = box.size();
            return std::exp2(std::ceil(std::log2(std::max({size.x, size.y, size.z, 1e-30}))) - 22.0);
        }

        double& component(Vec3& p, std::size_t axis)
        {
            if (axis == 0)
                return p.x;
            return axis == 1 ? p.y : p.z;
        }

        // Makes coordinates along an axis that close equal; `count`: how many there are.
        void snapFew(std::vector<Mesh>& meshes, std::size_t axis, double tolerance, std::size_t count)
        {
            std::vector<double> values;
            values.reserve(count);
            for (const Mesh& mesh : meshes)
                std::ranges::transform(mesh.vertices, std::back_inserter(values), [&](const Vec3& p) { return p[axis]; });
            std::ranges::sort(values);
            const auto repeated = std::ranges::unique(values);
            values.erase(repeated.begin(), repeated.end());
            std::vector<double> become = values;
            for (std::size_t i = 1; i < become.size(); ++i)
                if (values[i] - become[i - 1] <= tolerance)
                    become[i] = become[i - 1];
            for (Mesh& mesh : meshes)
                for (Vec3& p : mesh.vertices)
                    component(p, axis) = become[static_cast<std::size_t>(std::ranges::lower_bound(values, p[axis]) - values.begin())];
        }

        // The same when there are millions: sorting them would take longer than going through each interval that wide.
        void snapMany(std::vector<Mesh>& meshes, std::size_t axis, double tolerance, const Box3& box)
        {
            const double start = box.min[axis];
            const auto   binOf = [&](double x) { return static_cast<std::size_t>((x - start) / tolerance); };

            struct Bin
            {
                double low  = kInfinity;
                double high = -kInfinity;
            };

            std::vector<Bin> bins(binOf(box.max[axis]) + 1);
            for (const Mesh& mesh : meshes)
                for (const Vec3& p : mesh.vertices)
                {
                    Bin& bin = bins[binOf(p[axis])];
                    bin.low  = std::min(bin.low, p[axis]);
                    bin.high = std::max(bin.high, p[axis]);
                }
            double value = -kInfinity;
            for (Bin& bin : bins)
                if (bin.low <= bin.high)
                {
                    if (bin.high - value > tolerance)
                        value = bin.low;
                    bin.low = value; // what those in it become
                }
            for (Mesh& mesh : meshes)
                for (Vec3& p : mesh.vertices)
                    component(p, axis) = bins[binOf(p[axis])].low;
        }

        // Makes coordinates that close equal, each axis on its own: faces that touch then do so exactly.
        void snap(std::vector<Mesh>& meshes, const Box3& box, double tolerance, const Monitor& monitor)
        {
            constexpr std::size_t kFew     = 100'000;
            const std::size_t     vertices = std::accumulate(meshes.begin(), meshes.end(), std::size_t{0}, [](std::size_t sum, const Mesh& mesh) { return sum + mesh.vertices.size(); });
            monitor.forEach(3, [&](std::size_t axis) {
                if (vertices < kFew)
                    snapFew(meshes, axis, tolerance, vertices);
                else
                    snapMany(meshes, axis, tolerance, box);
            });
        }

        // Puts meshes that have nothing to do with each other in one.
        Mesh joined(std::vector<Mesh> meshes, const Monitor& monitor)
        {
            if (meshes.size() == 1)
                return std::move(meshes.front());
            std::vector<std::size_t> vertex(1, 0);
            std::vector<std::size_t> triangle(1, 0);
            for (const Mesh& mesh : meshes)
            {
                vertex.push_back(vertex.back() + mesh.vertices.size());
                triangle.push_back(triangle.back() + mesh.triangles.size());
            }
            Mesh all;
            all.vertices.resize(vertex.back());
            all.triangles.resize(triangle.back());
            monitor.forEach(meshes.size(), [&](std::size_t m) {
                std::ranges::copy(meshes[m].vertices, all.vertices.begin() + static_cast<std::ptrdiff_t>(vertex[m]));
                std::ranges::transform(meshes[m].triangles, all.triangles.begin() + static_cast<std::ptrdiff_t>(triangle[m]), [first = static_cast<std::uint32_t>(vertex[m])](const Triangle& t) {
                    return relabeled(t, [&](std::uint32_t v) { return v + first; });
                });
                meshes[m] = {};
            });
            return all;
        }

        std::vector<Mesh> single(Mesh mesh)
        {
            std::vector<Mesh> meshes;
            meshes.push_back(std::move(mesh));
            return meshes;
        }

        // Groups of solids whose boxes are clear of each other: each group is a solid like any other.
        std::vector<Mesh> layersOf(std::vector<Mesh> solids, const std::vector<Box3>& boxes, double margin, const Monitor& monitor)
        {
            std::vector<std::vector<std::size_t>> layers;
            for (std::size_t s = 0; s < solids.size(); ++s)
            {
                auto layer = std::ranges::find_if(layers, [&](const std::vector<std::size_t>& others) {
                    return std::ranges::none_of(others, [&](std::size_t other) { return boxes[s].overlaps(boxes[other], margin); });
                });
                if (layer == layers.end())
                    layer = layers.insert(layers.end(), std::vector<std::size_t>{});
                layer->push_back(s);
            }
            std::vector<Mesh> merged(layers.size());
            for (std::size_t l = 0; l < layers.size(); ++l)
            {
                std::vector<Mesh> members;
                std::ranges::transform(layers[l], std::back_inserter(members), [&](std::size_t s) { return std::move(solids[s]); });
                merged[l] = joined(std::move(members), monitor);
            }
            return merged;
        }
    } // namespace

    United unite(std::vector<Mesh> meshes, const Monitor& monitor)
    {
        std::erase_if(meshes, [](const Mesh& mesh) { return mesh.triangles.empty(); });
        if (meshes.empty())
            throw SectionError(Failure::NotAMesh, "There is no triangle to unite");
        std::vector<Mesh> solids;
        for (Mesh& mesh : meshes)
        {
            if (!isClosed(mesh, monitor))
                throw SectionError(Failure::OpenSurface, "Only closed surfaces can be united");
            forEachItem(monitor, mesh.triangles.size(), [&](std::size_t i) { mesh.triangles[i].shell = 0; }); // or separate() leaves those that overlap together
            std::ranges::move(separate(std::move(mesh), monitor), std::back_inserter(solids));
        }
        std::ranges::stable_sort(solids, std::ranges::greater{}, [](const Mesh& mesh) { return mesh.triangles.size(); });

        Box3              all;
        std::vector<Box3> boxes;
        for (const Mesh& solid : solids)
        {
            boxes.push_back(bounds(solid, monitor));
            all.add(boxes.back());
        }
        const double tolerance = toleranceOf(all);
        if (solids.size() > 1)
            snap(solids, all, tolerance, monitor);
        std::vector<Mesh> layers = layersOf(std::move(solids), boxes, tolerance, monitor);
        monitor.report(0.1);

        // Two by two, then what that gave two by two, and so on: each pass goes over every triangle about once.
        const double passes = std::ceil(std::log2(static_cast<double>(std::max<std::size_t>(layers.size(), 2))));
        for (double pass = 0.0; layers.size() > 1; pass += 1.0)
        {
            std::vector<Mesh> merged((layers.size() + 1) / 2);
            const Monitor     whole = monitor.part(0.1 + 0.85 * pass / passes, 0.1 + 0.85 * (pass + 1.0) / passes);
            Monitor           quiet = monitor; // only one may report
            quiet.progress          = {};
            monitor.forEach(merged.size(), [&](std::size_t i) {
                if (2 * i + 1 == layers.size())
                {
                    merged[i] = std::move(layers[2 * i]);
                    return;
                }
                merged[i]         = Union(layers[2 * i], layers[2 * i + 1], tolerance, merged.size() == 1 ? whole : quiet).run();
                layers[2 * i]     = {};
                layers[2 * i + 1] = {};
            });
            whole.report(1.0);
            layers = std::move(merged);
        }

        United result{std::move(layers.front()), 0};
        result.solids = dropFlakes(result.mesh, 4.0 * tolerance, monitor);
        monitor.report(1.0);
        return result;
    }

    United combine(Mesh first, Mesh second, Combination how, const Monitor& monitor)
    {
        // Each on its own first: what goes through itself would count twice.
        std::vector<Mesh> both(2);
        both[0] = unite(single(std::move(first)), monitor.part(0.0, 0.2)).mesh;
        both[1] = unite(single(std::move(second)), monitor.part(0.2, 0.4)).mesh;
        Box3 all;
        for (const Mesh& mesh : both)
            all.add(bounds(mesh, monitor));
        const double tolerance = toleranceOf(all);
        snap(both, all, tolerance, monitor);
        United result{Union(both[0], both[1], tolerance, monitor.part(0.4, 0.95), Counting::of(how)).run(), 0};
        if (!result.mesh.triangles.empty())
            result.solids = dropFlakes(result.mesh, 4.0 * tolerance, monitor);
        monitor.report(1.0);
        return result;
    }
} // namespace geometry::section
