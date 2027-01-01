#include "mesh_pick_index.hpp"

#include <BRep_Tool.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopoDS.hxx>
#include <algorithm>
#include <array>
#include <cmath>
#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>
#include <limits>
#include <memory>
#include <ranges>
#include <unordered_map>
#include <utility>
#include <vector>

namespace geometry::occt
{
    namespace
    {
        constexpr std::uint32_t kLeafSize = 8;
        // Barycentric slack, so a line through a shared edge or corner hits.
        constexpr double kEdgeSlack = 1e-12;
        // Triangles one parallelFor call handles, and the most chunks (rows of the radix sort's counts).
        constexpr std::size_t kChunk     = std::size_t{1} << 15U;
        constexpr std::size_t kMaxChunks = 256;
        // The Morton code: 10 bits per axis, sorted 10 bits (one radix pass) at a time.
        constexpr unsigned    kAxisBits = 10;
        constexpr std::size_t kRadix    = std::size_t{1} << kAxisBits;
        // Subtrees built in parallel: about this many.
        constexpr std::uint32_t kSubtrees = 1024;

        float roundedDown(double value)
        {
            return std::nextafter(static_cast<float>(value), -std::numeric_limits<float>::infinity());
        }

        float roundedUp(double value)
        {
            return std::nextafter(static_cast<float>(value), std::numeric_limits<float>::infinity());
        }

        // The 10 low bits of value, moved to every third bit.
        std::uint32_t spreadBits(std::uint32_t value) noexcept
        {
            value &= 0x3FFU;
            value = (value | (value << 16U)) & 0x030000FFU;
            value = (value | (value << 8U)) & 0x0300F00FU;
            value = (value | (value << 4U)) & 0x030C30C3U;
            value = (value | (value << 2U)) & 0x09249249U;
            return value;
        }

        // The point of a triangle nearest to p.
        gp_XYZ nearestPoint(const gp_XYZ& p, const gp_XYZ& a, const gp_XYZ& b, const gp_XYZ& c)
        {
            const auto onEdge = [&p](const gp_XYZ& from, const gp_XYZ& to) {
                const gp_XYZ along  = to - from;
                const double length = along.SquareModulus();
                return length > 0.0 ? from + along * std::clamp((p - from).Dot(along) / length, 0.0, 1.0) : from;
            };
            const gp_XYZ normal = (b - a).Crossed(c - a);
            const double area   = normal.SquareModulus();
            if (area > 0.0)
            {
                const auto   inside = [&](const gp_XYZ& from, const gp_XYZ& to) { return (to - from).Crossed(p - from).Dot(normal) >= 0.0; };
                const gp_XYZ foot   = p - normal * ((p - a).Dot(normal) / area);
                if (inside(a, b) && inside(b, c) && inside(c, a))
                    return foot;
            }
            const std::array<gp_XYZ, 3> points{onEdge(a, b), onEdge(b, c), onEdge(c, a)};
            return *std::ranges::min_element(points, {}, [&p](const gp_XYZ& point) { return (point - p).SquareModulus(); });
        }
    } // namespace

    // Builds an index's triangle order and tree (see the class comment).
    class MeshPickIndex::Builder
    {
      public:
        Builder(MeshPickIndex& index, const ParallelFor& parallelFor, std::uint32_t total)
            : index_(&index)
            , parallelFor_(&parallelFor)
            , total_(total)
            , chunks_{total, std::clamp<std::size_t>(total / kChunk, 1, kMaxChunks)}
        { }

        void run()
        {
            sortAlongCurve();
            countNodes();
            index_->nodes_.resize(sizes_.at(total_));

            // The top of the tree, down to subtrees of about total / kSubtrees
            // triangles: those are built in parallel, then the top's boxes.
            const auto           isTop = [this](std::uint32_t count) { return count > kLeafSize && count > total_ / kSubtrees; };
            std::vector<Subtree> subtrees;
            walk({0, 0, total_}, isTop, [&](const Subtree& subtree) { subtrees.push_back(subtree); }, [](std::uint32_t) { });
            runParallel(*parallelFor_, 0, subtrees.size(), [&](std::size_t i) {
                walk(subtrees[i], [](std::uint32_t count) { return count > kLeafSize; }, [this](const Subtree& leaf) { fillLeaf(leaf); }, [this](std::uint32_t node) { merge(node); });
            });
            walk({0, 0, total_}, isTop, [](const Subtree&) { }, [this](std::uint32_t node) { merge(node); });
        }

      private:
        // The centres' bounds, then each triangle's Morton code; triangles_
        // ends up sorted by code (ties: by id), by a stable LSD radix sort.
        void sortAlongCurve()
        {
            std::vector<std::array<double, 6>> chunkBounds(chunks_.parts);
            forEachChunk([&](std::size_t chunk, std::uint32_t id) {
                auto&        box    = chunkBounds[chunk];
                const gp_XYZ centre = centreOf(id);
                if (id == chunks_.begin(chunk))
                    box = {centre.X(), centre.Y(), centre.Z(), centre.X(), centre.Y(), centre.Z()};
                for (std::size_t axis = 0; axis < 3; ++axis)
                {
                    box.at(axis)     = std::min(box.at(axis), centre.Coord(static_cast<int>(axis) + 1));
                    box.at(3 + axis) = std::max(box.at(3 + axis), centre.Coord(static_cast<int>(axis) + 1));
                }
            });
            std::array<double, 3> low  = {chunkBounds[0][0], chunkBounds[0][1], chunkBounds[0][2]};
            std::array<double, 3> high = {chunkBounds[0][3], chunkBounds[0][4], chunkBounds[0][5]};
            for (const auto& box : chunkBounds)
                for (std::size_t axis = 0; axis < 3; ++axis)
                {
                    low.at(axis)  = std::min(low.at(axis), box.at(axis));
                    high.at(axis) = std::max(high.at(axis), box.at(3 + axis));
                }
            std::array<double, 3> scale{};
            for (std::size_t axis = 0; axis < 3; ++axis)
                scale.at(axis) = high.at(axis) > low.at(axis) ? static_cast<double>(kRadix) / (high.at(axis) - low.at(axis)) : 0.0;

            // Code in the high half, id in the low half: never zero-filled, every entry is written.
            UninitializedVector<std::uint64_t> keys(total_);
            forEachChunk([&](std::size_t, std::uint32_t id) {
                const gp_XYZ  centre = centreOf(id);
                std::uint32_t code   = 0;
                for (std::size_t axis = 0; axis < 3; ++axis)
                {
                    const double cell = (centre.Coord(static_cast<int>(axis) + 1) - low.at(axis)) * scale.at(axis);
                    const auto   bits = static_cast<std::uint32_t>(std::clamp(cell, 0.0, static_cast<double>(kRadix - 1)));
                    code |= spreadBits(bits) << (2U - static_cast<unsigned>(axis));
                }
                keys[id] = static_cast<std::uint64_t>(code) << 32U | id;
            });

            UninitializedVector<std::uint64_t> spare(total_);
            for (unsigned shift = 32; shift < 32 + 3 * kAxisBits; shift += kAxisBits)
            {
                radixPass(keys.data(), spare.data(), shift);
                std::swap(keys, spare);
            }
            spare = {};
            index_->triangles_.resize(total_);
            forEachChunk([&](std::size_t, std::uint32_t i) { index_->triangles_[i] = static_cast<std::uint32_t>(keys[i]); });
        }

        // Stable scatter of from into to by the kAxisBits bits at shift.
        void radixPass(const std::uint64_t* from, std::uint64_t* to, unsigned shift)
        {
            const auto               digit = [shift](std::uint64_t key) { return static_cast<std::size_t>(key >> shift) & (kRadix - 1); };
            std::vector<std::size_t> offsets(chunks_.parts * kRadix, 0); // chunk-major
            runParallel(*parallelFor_, 0, chunks_.parts, [&](std::size_t chunk) {
                std::size_t* row = offsets.data() + chunk * kRadix;
                for (std::size_t i = chunks_.begin(chunk); i < chunks_.begin(chunk + 1); ++i)
                    ++row[digit(from[i])];
            });
            // Digits in order, and within a digit, chunks in order.
            std::size_t position = 0;
            for (std::size_t value = 0; value < kRadix; ++value)
                for (std::size_t chunk = 0; chunk < chunks_.parts; ++chunk)
                {
                    const std::size_t count         = offsets[chunk * kRadix + value];
                    offsets[chunk * kRadix + value] = position;
                    position += count;
                }
            runParallel(*parallelFor_, 0, chunks_.parts, [&](std::size_t chunk) {
                std::size_t* next = offsets.data() + chunk * kRadix;
                for (std::size_t i = chunks_.begin(chunk); i < chunks_.begin(chunk + 1); ++i)
                    to[next[digit(from[i])]++] = from[i];
            });
        }

        // body(chunk, i) for every i in [0, total), one chunk per parallelFor call.
        template <typename Body>
        void forEachChunk(const Body& body)
        {
            runParallel(*parallelFor_, 0, chunks_.parts, [&](std::size_t chunk) {
                for (std::size_t i = chunks_.begin(chunk); i < chunks_.begin(chunk + 1); ++i)
                    body(chunk, static_cast<std::uint32_t>(i));
            });
        }

        [[nodiscard]] gp_XYZ centreOf(std::uint32_t triangle) const
        {
            gp_XYZ a;
            gp_XYZ b;
            gp_XYZ c;
            index_->corners(triangle, a, b, c);
            return (a + b + c) / 3.0;
        }

        // A subtree to build: its root node, over triangles_[start, start + count).
        struct Subtree
        {
            std::uint32_t node  = 0;
            std::uint32_t start = 0;
            std::uint32_t count = 0;
        };

        // The nodes in a subtree over each count of triangles the tree has
        // (at most two counts per depth), from the leaves up.
        void countNodes()
        {
            std::vector<std::vector<std::uint32_t>> depths{{total_}};
            while (std::ranges::any_of(depths.back(), [](std::uint32_t count) { return count > kLeafSize; }))
            {
                std::vector<std::uint32_t> next;
                for (const std::uint32_t count : depths.back())
                    if (count > kLeafSize)
                        for (const std::uint32_t half : {count / 2, count - count / 2})
                            if (std::ranges::find(next, half) == next.end())
                                next.push_back(half);
                depths.push_back(std::move(next));
            }
            const auto size = [this](std::uint32_t count) {
                return count <= kLeafSize ? 1 : 1 + sizes_.at(count / 2) + sizes_.at(count - count / 2);
            };
            for (const auto& depth : std::views::reverse(depths))
                std::ranges::for_each(depth, [&](std::uint32_t count) { sizes_.try_emplace(count, size(count)); });
        }

        // Walks a subtree depth first, splitting a node's triangles in
        // halves (left child next to it) while descend(count): calls
        // stop(subtree) where it does not, and inner(node) on every node it
        // split, after its children's calls.
        template <typename Descend, typename Stop, typename Inner>
        void walk(const Subtree& root, const Descend& descend, const Stop& stop, const Inner& inner)
        {
            struct Frame
            {
                Subtree subtree;
                bool    childrenDone = false;
            };

            std::vector<Frame> stack{{root}};
            while (!stack.empty())
            {
                const Frame frame = stack.back();
                stack.pop_back();
                const auto& [node, start, count] = frame.subtree;
                if (!descend(count))
                {
                    stop(frame.subtree);
                    continue;
                }
                if (frame.childrenDone)
                {
                    inner(node);
                    continue;
                }
                const std::uint32_t half   = count / 2;
                const std::uint32_t right  = node + 1 + sizes_.at(half);
                index_->nodes_[node].right = right;
                stack.push_back({frame.subtree, true});
                stack.push_back({{right, start + half, count - half}});
                stack.push_back({{node + 1, start, half}});
            }
        }

        // A leaf: the box around its triangles.
        void fillLeaf(const Subtree& leaf)
        {
            Node&                 self = index_->nodes_[leaf.node];
            std::array<double, 3> low{};
            std::array<double, 3> high{};
            low.fill(std::numeric_limits<double>::infinity());
            high.fill(-std::numeric_limits<double>::infinity());
            for (std::uint32_t i = leaf.start; i < leaf.start + leaf.count; ++i)
            {
                std::array<gp_XYZ, 3> corner;
                index_->corners(index_->triangles_[i], corner[0], corner[1], corner[2]);
                for (const gp_XYZ& p : corner)
                    for (std::size_t axis = 0; axis < 3; ++axis)
                    {
                        low.at(axis)  = std::min(low.at(axis), p.Coord(static_cast<int>(axis) + 1));
                        high.at(axis) = std::max(high.at(axis), p.Coord(static_cast<int>(axis) + 1));
                    }
            }
            for (std::size_t axis = 0; axis < 3; ++axis)
            {
                self.min[axis] = roundedDown(low.at(axis));
                self.max[axis] = roundedUp(high.at(axis));
            }
            self.start = leaf.start;
            self.count = leaf.count;
        }

        // An inner node's box: around its children's.
        void merge(std::uint32_t node)
        {
            Node&       self  = index_->nodes_[node];
            const Node& left  = index_->nodes_[node + 1];
            const Node& right = index_->nodes_[self.right];
            for (std::size_t axis = 0; axis < 3; ++axis)
            {
                self.min[axis] = std::min(left.min[axis], right.min[axis]);
                self.max[axis] = std::max(left.max[axis], right.max[axis]);
            }
            self.count = 0;
        }

        MeshPickIndex*                                   index_;
        const ParallelFor*                               parallelFor_;
        std::uint32_t                                    total_;
        Split                                            chunks_;
        std::unordered_map<std::uint32_t, std::uint32_t> sizes_;
    };

    std::shared_ptr<const MeshPickIndex> MeshPickIndex::build(const Shape& shape, const ParallelFor& parallelFor)
    {
        if (shape.isNull())
            return nullptr;

        auto          index = std::make_shared<MeshPickIndex>();
        std::uint32_t total = 0;
        for (TopExp_Explorer it(shape.value(), TopAbs_FACE); it.More(); it.Next())
        {
            TopLoc_Location location;
            const auto      mesh = BRep_Tool::Triangulation(TopoDS::Face(it.Current()), location);
            if (mesh.IsNull() || mesh->NbTriangles() == 0)
                continue;
            Face face;
            face.mesh     = mesh;
            face.location = location.Transformation();
            face.moved    = !location.IsIdentity();
            face.first    = total;
            total += static_cast<std::uint32_t>(mesh->NbTriangles());
            index->faces_.push_back(std::move(face));
        }
        if (total == 0)
            return nullptr;

        Builder(*index, parallelFor, total).run();
        return index;
    }

    void MeshPickIndex::corners(std::uint32_t triangle, gp_XYZ& a, gp_XYZ& b, gp_XYZ& c) const
    {
        // The last face starting at or before this triangle.
        const auto  face = std::ranges::upper_bound(faces_, triangle, std::ranges::less{}, &Face::first) - 1;
        const auto& mesh = face->mesh;
        int         n1   = 0;
        int         n2   = 0;
        int         n3   = 0;
        mesh->Triangle(static_cast<int>(triangle - face->first) + 1).Get(n1, n2, n3);
        gp_Pnt p1 = mesh->Node(n1);
        gp_Pnt p2 = mesh->Node(n2);
        gp_Pnt p3 = mesh->Node(n3);
        if (face->moved)
        {
            p1.Transform(face->location);
            p2.Transform(face->location);
            p3.Transform(face->location);
        }
        a = p1.XYZ();
        b = p2.XYZ();
        c = p3.XYZ();
    }

    double MeshPickIndex::hitTriangle(std::uint32_t triangle, const gp_XYZ& origin, const gp_XYZ& direction, bool& hit) const
    {
        // Möller-Trumbore, on the whole line.
        gp_XYZ a;
        gp_XYZ b;
        gp_XYZ c;
        corners(triangle, a, b, c);
        const gp_XYZ edge1 = b - a;
        const gp_XYZ edge2 = c - a;
        const gp_XYZ p     = direction.Crossed(edge2);
        const double det   = edge1.Dot(p);
        hit                = false;
        if (std::abs(det) < 1e-300)
            return 0.0;
        const double inverse = 1.0 / det;
        const gp_XYZ s       = origin - a;
        const double u       = s.Dot(p) * inverse;
        if (u < -kEdgeSlack || u > 1.0 + kEdgeSlack)
            return 0.0;
        const gp_XYZ q = s.Crossed(edge1);
        const double v = direction.Dot(q) * inverse;
        if (v < -kEdgeSlack || u + v > 1.0 + kEdgeSlack)
            return 0.0;
        hit = true;
        return edge2.Dot(q) * inverse;
    }

    std::optional<double> MeshPickIndex::intersect(const std::array<double, 3>& origin, const std::array<double, 3>& direction) const
    {
        return intersect(gp_Lin(gp_Pnt(origin[0], origin[1], origin[2]), gp_Dir(direction[0], direction[1], direction[2])));
    }

    std::array<double, 6> MeshPickIndex::bounds() const
    {
        const Node& root = nodes_.front(); // build() never makes an index without triangles
        return {static_cast<double>(root.min[0]), static_cast<double>(root.min[1]), static_cast<double>(root.min[2]),
                static_cast<double>(root.max[0]), static_cast<double>(root.max[1]), static_cast<double>(root.max[2])};
    }

    std::optional<double> MeshPickIndex::enter(const Node& node, const gp_XYZ& origin, const gp_XYZ& direction)
    {
        double tMin = -std::numeric_limits<double>::infinity();
        double tMax = std::numeric_limits<double>::infinity();
        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            const double o  = origin.Coord(static_cast<int>(axis) + 1);
            const double d  = direction.Coord(static_cast<int>(axis) + 1);
            const auto   lo = static_cast<double>(node.min.at(axis));
            const auto   hi = static_cast<double>(node.max.at(axis));
            if (d == 0.0)
            {
                if (o < lo || o > hi)
                    return std::nullopt;
                continue;
            }
            const double t0 = (lo - o) / d;
            const double t1 = (hi - o) / d;
            tMin            = std::max(tMin, std::min(t0, t1));
            tMax            = std::min(tMax, std::max(t0, t1));
            if (tMin > tMax)
                return std::nullopt;
        }
        return tMin;
    }

    void MeshPickIndex::hitLeaf(const Node& leaf, const gp_XYZ& origin, const gp_XYZ& direction, std::optional<Nearest>& best) const
    {
        for (std::uint32_t i = leaf.start; i < leaf.start + leaf.count; ++i)
        {
            bool         hit = false;
            const double t   = hitTriangle(triangles_[i], origin, direction, hit);
            if (hit && (!best || t < best->along))
                best = Nearest{t, triangles_[i]};
        }
    }

    std::optional<double> MeshPickIndex::intersect(const gp_Lin& ray) const
    {
        const auto found = nearest(ray.Location().XYZ(), ray.Direction().XYZ());
        return found ? std::optional(found->along) : std::nullopt;
    }

    std::optional<MeshPickIndex::Hit> MeshPickIndex::findHit(const gp_Lin& ray) const
    {
        const auto found = nearest(ray.Location().XYZ(), ray.Direction().XYZ());
        if (!found)
            return std::nullopt;
        gp_XYZ a;
        gp_XYZ b;
        gp_XYZ c;
        corners(found->triangle, a, b, c);
        gp_XYZ normal = (b - a).Crossed(c - a); // not null: the line crosses the triangle
        normal /= normal.Dot(ray.Direction().XYZ()) > 0.0 ? -normal.Modulus() : normal.Modulus();
        return Hit{found->along, {normal.X(), normal.Y(), normal.Z()}, found->triangle};
    }

    double MeshPickIndex::awayFrom(const Node& node, const gp_XYZ& point)
    {
        double sum = 0.0;
        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            const double at     = point.Coord(static_cast<int>(axis) + 1);
            const double beside = std::max({static_cast<double>(node.min.at(axis)) - at, at - static_cast<double>(node.max.at(axis)), 0.0});
            sum += beside * beside;
        }
        return sum;
    }

    void MeshPickIndex::visitNear(const std::array<double, 3>& point, double within, const std::function<void(std::uint32_t triangle)>& visit) const
    {
        const gp_XYZ               at(point[0], point[1], point[2]);
        std::vector<std::uint32_t> stack{0};
        while (!stack.empty())
        {
            const std::uint32_t self = stack.back();
            const Node&         node = nodes_[self];
            stack.pop_back();
            if (awayFrom(node, at) > within * within)
                continue;
            if (node.count > 0)
            {
                for (std::uint32_t i = node.start; i < node.start + node.count; ++i)
                    visit(triangles_[i]);
                continue;
            }
            stack.push_back(node.right);
            stack.push_back(self + 1);
        }
    }

    std::array<std::array<double, 3>, 3> MeshPickIndex::cornersOf(std::uint32_t triangle) const
    {
        gp_XYZ a;
        gp_XYZ b;
        gp_XYZ c;
        corners(triangle, a, b, c);
        return {{{a.X(), a.Y(), a.Z()}, {b.X(), b.Y(), b.Z()}, {c.X(), c.Y(), c.Z()}}};
    }

    std::optional<std::uint32_t> MeshPickIndex::closest(const std::array<double, 3>& point, const std::array<double, 3>& normal, double within) const
    {
        const gp_XYZ                 at(point[0], point[1], point[2]);
        const gp_XYZ                 out(normal[0], normal[1], normal[2]);
        const bool                   isFacing = out.SquareModulus() > 0.0;
        double                       best     = within * within;
        std::optional<std::uint32_t> found;
        const auto                   look = [&](std::uint32_t triangle) {
            gp_XYZ a;
            gp_XYZ b;
            gp_XYZ c;
            corners(triangle, a, b, c);
            if (isFacing && (b - a).Crossed(c - a).Dot(out) <= 0.0)
                return; // the other side of something thin
            if (const double away = (nearestPoint(at, a, b, c) - at).SquareModulus(); away <= best)
            {
                best  = away;
                found = triangle;
            }
        };
        std::array<std::uint32_t, 64> stack{}; // the tree is balanced: two for each level at most
        std::size_t                   height = 1;
        while (height > 0)
        {
            const std::uint32_t self = stack.at(--height);
            const Node&         node = nodes_[self];
            if (awayFrom(node, at) > best)
                continue;
            if (node.count > 0)
            {
                for (std::uint32_t i = node.start; i < node.start + node.count; ++i)
                    look(triangles_[i]);
                continue;
            }
            // The nearer one first: it may leave nothing to find in the other.
            const bool leftFirst = awayFrom(nodes_[self + 1], at) <= awayFrom(nodes_[node.right], at);
            stack.at(height++)   = leftFirst ? node.right : self + 1;
            stack.at(height++)   = leftFirst ? self + 1 : node.right;
        }
        return found;
    }

    std::optional<MeshPickIndex::Nearest> MeshPickIndex::nearest(const gp_XYZ& origin, const gp_XYZ& direction) const
    {
        if (nodes_.empty())
            return std::nullopt;
        std::optional<Nearest> best;

        std::vector<std::uint32_t> stack{0};
        while (!stack.empty())
        {
            const std::uint32_t self = stack.back();
            const Node&         node = nodes_[self];
            stack.pop_back();
            const auto entry = enter(node, origin, direction);
            if (!entry || (best && *entry > best->along))
                continue;
            if (node.count > 0)
            {
                hitLeaf(node, origin, direction, best);
                continue;
            }
            stack.push_back(node.right);
            stack.push_back(self + 1);
        }
        return best;
    }
} // namespace geometry::occt
