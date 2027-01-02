#include "geometry/section/contact.hpp"

#include "geometry/section/parallel.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iterator>
#include <limits>
#include <utility>

namespace geometry::section
{
    namespace
    {
        constexpr std::int32_t kMaxSide      = 1024; // cells
        constexpr double       kSmallestArea = 1.0;  // mm2: less is a scratch, not a contact
        constexpr std::size_t  kMostGrids    = 16;   // marked at once, by as many threads

        double squaredDistance(const Vec2& a, const Vec2& b)
        {
            return dot(a - b, a - b);
        }

        // A part's flat face on a cut, seen from above.
        struct Footprint
        {
            std::size_t                part = 0;
            Side                       side = Side::Below;
            std::vector<OutlineEdge>   outline;
            std::vector<std::uint32_t> close; // the part's triangles less than kMaxDepth from the cut, those on it excepted
            Vec2                       min{std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity()};
            Vec2                       max{-std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity()};
        };

        Footprint footprintOf(const Mesh& mesh, std::span<const std::uint32_t> face, std::size_t part, const Basis& basis)
        {
            Footprint                  result;
            std::vector<std::uint64_t> edges; // lower vertex, higher one, and which way: see below
            double                     facing = 0.0;
            result.part                       = part;
            edges.reserve(face.size() * 3);
            for (const auto index : face)
            {
                const Triangle&     t = mesh.triangles[index];
                std::array<Vec2, 3> flat{};
                for (std::size_t i = 0; i < 3; ++i)
                {
                    flat[i]    = to2d(basis, mesh.vertices[t.v[i]]);
                    result.min = {std::min(result.min.x, flat[i].x), std::min(result.min.y, flat[i].y)};
                    result.max = {std::max(result.max.x, flat[i].x), std::max(result.max.y, flat[i].y)};

                    const std::uint32_t a = t.v[i];
                    const std::uint32_t b = t.v[(i + 1) % 3];
                    // Vertices take 31 bits (OpenCascade's limit), which leaves one for the direction.
                    edges.push_back((std::uint64_t{std::min(a, b)} << 32U) | (std::uint64_t{std::max(a, b)} << 1U) | (a < b ? 1U : 0U));
                }
                facing += cross(flat[1] - flat[0], flat[2] - flat[0]);
            }
            result.side = facing >= 0.0 ? Side::Below : Side::Above; // a part's face looks away from it

            // The outline: edges that no opposite one matches.
            std::ranges::sort(edges);
            for (std::size_t i = 0; i < edges.size();)
            {
                const std::uint64_t edge  = edges[i] >> 1U;
                int                 count = 0;
                for (; i < edges.size() && edges[i] >> 1U == edge; ++i)
                    count += (edges[i] & 1U) != 0 ? 1 : -1;
                const Vec2 low  = to2d(basis, mesh.vertices[static_cast<std::uint32_t>(edge >> 31U)]);
                const Vec2 high = to2d(basis, mesh.vertices[static_cast<std::uint32_t>(edge & 0x7fffffffU)]);
                for (int n = 0; n < std::abs(count); ++n)
                    result.outline.push_back(count > 0 ? OutlineEdge{low, high} : OutlineEdge{high, low});
            }
            return result;
        }

        // The cells entirely within a footprint.
        Marks cellsWithin(const Grid& grid, const Footprint& footprint)
        {
            Marks inside(grid.count(), 0);
            markInside(grid, footprint.outline, inside);
            Marks edge(grid.count(), 0);
            for (const auto& [from, to] : footprint.outline)
                markConvex(grid, std::array{from, to}, edge);
            for (std::size_t i = 0; i < inside.size(); ++i)
                if (edge[i] != 0)
                    inside[i] = 0;
            return inside;
        }

        // Cells in one piece: how far they go, and how many they are.
        struct Patch
        {
            std::int32_t left   = std::numeric_limits<std::int32_t>::max();
            std::int32_t bottom = std::numeric_limits<std::int32_t>::max();
            std::int32_t right  = -1;
            std::int32_t top    = -1;
            std::size_t  cells  = 0;
        };

        // The groups of cells, by label.
        std::vector<Patch> patchesOf(const Grid& grid, std::span<const std::int32_t> labels, std::int32_t groups)
        {
            std::vector<Patch> patches(static_cast<std::size_t>(groups));
            for (std::int32_t y = 0; y < grid.height; ++y)
                for (std::int32_t x = 0; x < grid.width; ++x)
                    if (const auto label = labels[grid.index(x, y)]; label > 0)
                    {
                        Patch& patch = patches[static_cast<std::size_t>(label - 1)];
                        patch.left   = std::min(patch.left, x);
                        patch.right  = std::max(patch.right, x);
                        patch.bottom = std::min(patch.bottom, y);
                        patch.top    = std::max(patch.top, y);
                        ++patch.cells;
                    }
            return patches;
        }
    } // namespace

    ClearanceMap::Best ClearanceMap::best() const
    {
        if (distance.empty())
            return {};
        const auto highest = std::ranges::max_element(distance);
        // On a plateau (the middle of a long strip), its middle rather than its first cell.
        Vec2        sum;
        std::size_t count = 0;
        for (std::size_t i = 0; i < distance.size(); ++i)
            if (distance[i] >= *highest * 0.98F)
            {
                sum = sum + grid.center(i);
                ++count;
            }
        const Vec2  middle  = sum * (1.0 / static_cast<double>(count));
        std::size_t nearest = static_cast<std::size_t>(highest - distance.begin());
        for (std::size_t i = 0; i < distance.size(); ++i)
            if (distance[i] >= *highest * 0.98F && squaredDistance(grid.center(i), middle) < squaredDistance(grid.center(nearest), middle))
                nearest = i;
        return {grid.center(nearest), static_cast<double>(distance[nearest])};
    }

    std::vector<Vec2> ClearanceMap::spread(double radius, double spacing, std::size_t count) const
    {
        std::vector<Vec2> open;
        for (std::size_t i = 0; i < distance.size(); ++i)
            if (distance[i] > 0.0F && static_cast<double>(distance[i]) >= radius)
                open.push_back(grid.center(i));
        if (open.empty() || count == 0)
            return {};

        // The ends first: the point furthest from an arbitrary one, then
        // always the one furthest from all those chosen.
        const auto          furthestFrom = [&](const Vec2& p) { return *std::ranges::max_element(open, {}, [&](const Vec2& q) { return squaredDistance(p, q); }); };
        std::vector<Vec2>   chosen{furthestFrom(open.front())};
        std::vector<double> nearest(open.size(), std::numeric_limits<double>::infinity());
        while (chosen.size() < count)
        {
            for (std::size_t i = 0; i < open.size(); ++i)
                nearest[i] = std::min(nearest[i], squaredDistance(open[i], chosen.back()));
            const auto next = std::ranges::max_element(nearest);
            if (*next < spacing * spacing)
                break;
            chosen.push_back(open[static_cast<std::size_t>(next - nearest.begin())]);
        }
        return chosen;
    }

    ClearanceMap Contact::clearance(double depthBelow, double depthAbove) const
    {
        const double low     = -std::min(depthBelow, kMaxDepth);
        const double high    = std::min(depthAbove, kMaxDepth);
        const Marks  blocked = gather(
            monitor_, walls_.size(), outside_,
            [&](Marks& marks, std::size_t i) {
                const Wall& wall         = walls_[i];
                const auto [bottom, top] = std::ranges::minmax(wall.heights);
                if (top < low || bottom > high)
                    return;
                if (bottom >= low && top <= high)
                    markConvex(grid_, wall.flat, marks);
                else
                    markConvex(grid_, sliceTriangle(wall.flat, wall.heights, low, high).polygon(), marks);
            },
            [](Marks& marks, const Marks& more) {
                for (std::size_t i = 0; i < marks.size(); ++i)
                    marks[i] = static_cast<std::uint8_t>(marks[i] | more[i]);
            },
            kMostGrids);
        return {grid_, distanceToMarks(grid_, blocked, monitor_)};
    }

    Vec2 Contact::center() const
    {
        Vec2   sum;
        double cells = 0.0;
        for (std::size_t i = 0; i < outside_.size(); ++i)
            if (outside_[i] == 0)
            {
                sum = sum + grid_.center(i);
                cells += 1.0;
            }
        return cells > 0.0 ? sum * (1.0 / cells) : sum;
    }

    std::vector<Vec2> Contact::rim() const
    {
        std::vector<Vec2> ends;
        for (std::int32_t y = 0; y < grid_.height; ++y)
        {
            std::int32_t left  = -1;
            std::int32_t right = -1;
            for (std::int32_t x = 0; x < grid_.width; ++x)
                if (outside_[grid_.index(x, y)] == 0)
                {
                    left  = left < 0 ? x : left;
                    right = x;
                }
            if (left >= 0)
            {
                ends.push_back(grid_.center(left, y));
                ends.push_back(grid_.center(right, y));
            }
        }
        return ends;
    }

    double Contact::distanceTo(const Vec2& p) const
    {
        // Every cell would be exact, and slow; a few thousand will do.
        const std::size_t step  = std::max<std::size_t>(grid_.count() / 4096, 1) | 1U; // odd: not always the same columns
        double            least = std::numeric_limits<double>::infinity();
        if (p.x >= grid_.origin.x && p.y >= grid_.origin.y && p.x < grid_.origin.x + grid_.cell * static_cast<double>(grid_.width) &&
            p.y < grid_.origin.y + grid_.cell * static_cast<double>(grid_.height) && outside_[grid_.index(grid_.column(p.x), grid_.row(p.y))] == 0)
            return 0.0;
        for (std::size_t i = 0; i < outside_.size(); i += step)
            if (outside_[i] == 0)
                least = std::min(least, squaredDistance(grid_.center(i), p));
        return std::sqrt(least);
    }

    /** @brief Builds the contacts between two footprints. */
    class ContactFinder
    {
      public:
        ContactFinder(std::span<const Mesh> parts, std::span<const std::vector<Box3>> taken, const Plane& plane, std::int32_t cut, const Monitor& monitor)
            : parts_(parts)
            , taken_(taken)
            , plane_(&plane)
            , basis_(plane.basis())
            , cut_(cut)
            , monitor_(&monitor)
        { }

        // Fills Footprint::close.
        void findClose(Footprint& footprint) const
        {
            using Indices    = std::vector<std::uint32_t>;
            const Mesh& mesh = parts_[footprint.part];
            footprint.close  = gather(
                *monitor_, mesh.triangles.size(), Indices{},
                [&](Indices& close, std::size_t i) {
                    const Triangle& t = mesh.triangles[i];
                    if (t.cut == cut_)
                        return;
                    const auto   corners = mesh.corners(t);
                    const double a       = plane_->distance(corners[0]);
                    const double b       = plane_->distance(corners[1]);
                    const double c       = plane_->distance(corners[2]);
                    if (footprint.side == Side::Below ? std::max({a, b, c}) >= -Contact::kMaxDepth : std::min({a, b, c}) <= Contact::kMaxDepth)
                        close.push_back(static_cast<std::uint32_t>(i));
                },
                [](Indices& all, const Indices& more) { all.insert(all.end(), more.begin(), more.end()); });
        }

        void find(const Footprint& below, const Footprint& above, std::vector<Contact>& found) const
        {
            constexpr double kCell = 0.25; // mm
            const Vec2       min{std::max(below.min.x, above.min.x), std::max(below.min.y, above.min.y)};
            const Vec2       max{std::min(below.max.x, above.max.x), std::min(below.max.y, above.max.y)};
            if (min.x >= max.x || min.y >= max.y)
                return;
            const Grid grid   = Grid::covering(min, max, kCell, kMaxSide);
            Marks      common = cellsWithin(grid, below);
            const auto other  = cellsWithin(grid, above);
            for (std::size_t i = 0; i < common.size(); ++i)
                common[i] = static_cast<std::uint8_t>(common[i] & other[i]);

            std::vector<std::int32_t> labels;
            const std::int32_t        groups  = labelGroups(grid, common, labels);
            const std::vector<Patch>  patches = patchesOf(grid, labels, groups);
            for (std::int32_t g = 0; g < groups; ++g)
            {
                const Patch& patch = patches[static_cast<std::size_t>(g)];
                Contact      contact;
                contact.below = below.part;
                contact.above = above.part;
                // Cells the outline goes through are not counted: about half of them are in.
                const auto   cells     = static_cast<double>(patch.cells);
                const double perimeter = 2.0 * static_cast<double>((patch.right - patch.left) + (patch.top - patch.bottom) + 2);
                contact.area           = (cells + perimeter * 0.5) * grid.cell * grid.cell;
                if (contact.area < kSmallestArea)
                    continue;
                place(contact, patch, grid, labels, g + 1);
                contact.walls_   = wallsNear(below, above, contact.grid_);
                contact.monitor_ = *monitor_;
                found.push_back(std::move(contact));
            }
        }

      private:
        // Tells a contact the cells it is made of: those of a patch with that label, and one more all around.
        static void place(Contact& contact, const Patch& patch, const Grid& grid, std::span<const std::int32_t> labels, std::int32_t label)
        {
            contact.grid_        = grid;
            contact.grid_.origin = {grid.origin.x + static_cast<double>(patch.left - 1) * grid.cell,
                                    grid.origin.y + static_cast<double>(patch.bottom - 1) * grid.cell};
            contact.grid_.width  = patch.right - patch.left + 3;
            contact.grid_.height = patch.top - patch.bottom + 3;
            contact.outside_.assign(contact.grid_.count(), 1);
            for (std::int32_t y = patch.bottom; y <= patch.top; ++y)
                for (std::int32_t x = patch.left; x <= patch.right; ++x)
                    if (labels[grid.index(x, y)] == label)
                        contact.outside_[contact.grid_.index(x - patch.left + 1, y - patch.bottom + 1)] = 0;
        }

        // Every surface of the two parts close to the cut within the grid, the faces on it excepted.
        [[nodiscard]] std::vector<Contact::Wall> wallsNear(const Footprint& below, const Footprint& above, const Grid& grid) const
        {
            using Walls       = std::vector<Contact::Wall>;
            const Vec2 min    = grid.origin;
            const Vec2 max    = {min.x + grid.cell * static_cast<double>(grid.width), min.y + grid.cell * static_cast<double>(grid.height)};
            const auto isNear = [&](const Contact::Wall& wall) {
                const auto& [a, b, c] = wall.flat;
                return std::max({a.x, b.x, c.x}) >= min.x && std::min({a.x, b.x, c.x}) <= max.x && std::max({a.y, b.y, c.y}) >= min.y &&
                       std::min({a.y, b.y, c.y}) <= max.y;
            };
            const auto append = [](Walls& all, const Walls& more) {
                all.insert(all.end(), more.begin(), more.end());
            };
            Walls walls;
            for (const Footprint* footprint : {&below, &above})
            {
                const std::size_t part = footprint->part;
                const Mesh&       mesh = parts_[part];
                const auto        add  = [&](Walls& found, std::size_t i) {
                    const auto    corners = mesh.corners(mesh.triangles[footprint->close[i]]);
                    Contact::Wall wall;
                    for (std::size_t corner = 0; corner < 3; ++corner)
                    {
                        wall.flat[corner]    = to2d(basis_, corners[corner]);
                        wall.heights[corner] = plane_->distance(corners[corner]);
                    }
                    if (isNear(wall))
                        found.push_back(wall);
                };
                append(walls, gather(*monitor_, footprint->close.size(), Walls{}, add, append));
                if (part < taken_.size())
                    for (const auto& box : taken_[part])
                        std::ranges::copy(asWalls(box), std::back_inserter(walls));
            }
            return walls;
        }

        // A box as two triangles covering what it covers seen from above, at its height closest to the cut.
        [[nodiscard]] std::array<Contact::Wall, 2> asWalls(const Box3& box) const
        {
            Box3 seen; // z: height
            for (std::size_t i = 0; i < 8; ++i)
            {
                const Vec3 corner{(i & 1U) != 0 ? box.max.x : box.min.x, (i & 2U) != 0 ? box.max.y : box.min.y, (i & 4U) != 0 ? box.max.z : box.min.z};
                const Vec2 flat = to2d(basis_, corner);
                seen.add(Vec3{flat.x, flat.y, plane_->distance(corner)});
            }
            const double                height = std::clamp(0.0, seen.min.z, seen.max.z);
            const std::array<double, 3> heights{height, height, height};
            const std::array<Vec2, 4>   c{Vec2{seen.min.x, seen.min.y}, Vec2{seen.max.x, seen.min.y}, Vec2{seen.max.x, seen.max.y}, Vec2{seen.min.x, seen.max.y}};
            return {Contact::Wall{{c[0], c[1], c[2]}, heights}, Contact::Wall{{c[0], c[2], c[3]}, heights}};
        }

        std::span<const Mesh>              parts_;
        std::span<const std::vector<Box3>> taken_;
        const Plane*                       plane_;
        Basis                              basis_;
        std::int32_t                       cut_;
        const Monitor*                     monitor_;
    };

    std::vector<Contact> findContacts(std::span<const Mesh> parts, std::span<const CutFaces> faces, std::span<const std::vector<Box3>> taken,
                                      const Plane& plane, std::int32_t cut, const Monitor& monitor)
    {
        const Basis            basis = plane.basis();
        std::vector<Footprint> below;
        std::vector<Footprint> above;
        for (std::size_t p = 0; p < parts.size(); ++p)
            if (const auto face = faces[p].on(cut); !face.empty())
            {
                auto footprint = footprintOf(parts[p], face, p, basis);
                (footprint.side == Side::Below ? below : above).push_back(std::move(footprint));
            }

        const ContactFinder finder(parts, taken, plane, cut, monitor);
        if (below.empty() || above.empty())
            return {};
        monitor.forEach(below.size() + above.size(),
                        [&](std::size_t i) { finder.findClose(i < below.size() ? below[i] : above[i - below.size()]); });
        std::vector<std::vector<Contact>> perPair(below.size() * above.size());
        monitor.forEach(perPair.size(), [&](std::size_t i) { finder.find(below[i / above.size()], above[i % above.size()], perPair[i]); });
        std::vector<Contact> found;
        for (auto& contacts : perPair)
            std::ranges::move(contacts, std::back_inserter(found));
        return found;
    }
} // namespace geometry::section
