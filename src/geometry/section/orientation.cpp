#include "geometry/section/orientation.hpp"

#include "geometry/section/direction_scan.hpp"
#include "geometry/section/parallel.hpp"
#include "geometry/section/raster.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>
#include <numbers>
#include <unordered_map>
#include <utility>
#include <vector>

namespace geometry::section
{
    namespace
    {
        constexpr std::size_t  kFlatFaces     = 16;  // largest flat faces tried on the bed
        constexpr int          kAllAround     = 100; // directions tried whatever the part looks like
        constexpr std::size_t  kMeasured      = 8;   // of all these, how many are measured precisely
        constexpr double       kSupportCell   = 0.5; // mm
        constexpr std::int32_t kSupportCells  = 256;
        constexpr double       kTouching      = 0.05; // mm: surfaces closer than this are printed as one
        constexpr double       kMarkDepth     = 2.0;  // mm3 of support a mm2 of marked surface is worth
        constexpr double       kPlugDepth     = 5.0;  // mm3 of support a mm2 of plug standing up is worth
        constexpr double       kLeastContact  = 0.05; // share of the footprint that should touch the bed
        constexpr double       kRounding      = 1e-4; // mm a part may be too tall by: heights are estimated in single precision
        constexpr double       kUnstableDepth = 0.5;  // mm3 of support a mm2 of missing contact is worth, per mm of height

        double uprightPlugs(std::span<const PlugAxis> plugs, const Vec3& up)
        {
            double sum = 0.0;
            for (const auto& plug : plugs)
            {
                const double c = dot(normalized(plug.direction), up);
                sum += plug.strength * c * c;
            }
            return sum;
        }

        // Supports as if they all went down to the bed.
        PrintCost estimate(const ScanResult& scanned, const ScanLimits& limits, const Vec3& up, std::span<const PlugAxis> plugs)
        {
            PrintCost cost;
            cost.height        = scanned.extent(0);
            cost.footprint     = scanned.extent(1) * scanned.extent(2);
            cost.supportVolume = static_cast<double>(scanned.volume) / static_cast<double>(limits.volumeUnits) / 6.0;
            cost.supportedArea = static_cast<double>(scanned.area) / static_cast<double>(limits.areaUnits) / 2.0;
            cost.contactArea   = static_cast<double>(scanned.contact) / static_cast<double>(limits.areaUnits) / 2.0;
            cost.uprightPlugs  = uprightPlugs(plugs, up);
            return cost;
        }

        // The ways the largest flat faces look: triangles facing the same way count together, whichever plane they are in.
        std::vector<Vec3> flatFacings(const Mesh& mesh, const Monitor& monitor)
        {
            struct Facing
            {
                std::uint32_t key = 0; // the direction, rounded
                Vec3          sum;
                double        area = 0.0;
            };

            using Facings  = std::unordered_map<std::uint32_t, Facing>;
            const auto add = [](Facings& facings, const Facing& more) {
                Facing& facing = facings[more.key];
                facing.key     = more.key;
                facing.sum     = facing.sum + more.sum;
                facing.area += more.area;
            };
            const Facings facings = gather(
                monitor, mesh.triangles.size(), Facings{},
                [&](Facings& found, std::size_t i) {
                    const Triangle& t = mesh.triangles[i];
                    if (t.cut == kSocketSurface)
                        return;
                    const auto   c    = mesh.corners(t);
                    const Vec3   n    = cross(c[1] - c[0], c[2] - c[0]);
                    const double area = length(n);
                    if (area <= 0.0)
                        return;
                    const auto rounded = [&](double x) {
                        constexpr double kSteps = 40.0;
                        return static_cast<std::uint32_t>(std::lround(x * kSteps / area + kSteps));
                    };
                    add(found, {(rounded(n.x) << 16U) | (rounded(n.y) << 8U) | rounded(n.z), n, area});
                },
                [&](Facings& all, const Facings& more) {
                    for (const auto& [key, facing] : more)
                        add(all, facing);
                },
                16);

            std::vector<Facing> largest;
            largest.reserve(facings.size());
            for (const auto& [key, facing] : facings)
                largest.push_back(facing);
            const std::size_t count = std::min(largest.size(), kFlatFaces);
            std::ranges::partial_sort(largest, largest.begin() + static_cast<std::ptrdiff_t>(count),
                                      [](const Facing& a, const Facing& b) { return a.area != b.area ? a.area > b.area : a.key < b.key; });
            std::vector<Vec3> directions(count);
            std::ranges::transform(largest.begin(), largest.begin() + static_cast<std::ptrdiff_t>(count), directions.begin(),
                                   [](const Facing& facing) { return normalized(facing.sum); });
            return directions;
        }

        std::vector<Vec3> directionsToTry(const Mesh& mesh, const Monitor& monitor)
        {
            std::vector<Vec3> directions;
            for (std::size_t axis = 0; axis < 3; ++axis)
            {
                directions.push_back(axisVector(axis));
                directions.push_back(-axisVector(axis));
            }
            std::ranges::transform(flatFacings(mesh, monitor), std::back_inserter(directions), [](const Vec3& facing) { return -facing; }); // on the bed: it faces down
            // A Fibonacci lattice: evenly spread over the sphere.
            const double golden = std::numbers::pi * (3.0 - std::sqrt(5.0));
            for (int i = 0; i < kAllAround; ++i)
            {
                const double z = 1.0 - 2.0 * (static_cast<double>(i) + 0.5) / static_cast<double>(kAllAround);
                const double r = std::sqrt(1.0 - z * z);
                directions.push_back({r * std::cos(golden * static_cast<double>(i)), r * std::sin(golden * static_cast<double>(i)), z});
            }
            return directions;
        }

        // The outline of a part seen from above once turned: the convex hull of its points, that is, of the hulls of blocks of them.
        std::vector<Vec2> outlineOf(const Mesh& mesh, const Rotation& rotation, const Monitor& monitor)
        {
            const Blocks                   blocks(mesh.vertices.size());
            std::vector<std::vector<Vec2>> hulls(blocks.size());
            monitor.forEach(blocks.size(), [&](std::size_t block) {
                std::vector<Vec2> flat;
                flat.reserve(blocks.end(block) - blocks.begin(block));
                for (std::size_t i = blocks.begin(block); i < blocks.end(block); ++i)
                    flat.push_back({dot(rotation.rows[0], mesh.vertices[i]), dot(rotation.rows[1], mesh.vertices[i])});
                hulls[block] = convexHull(std::move(flat));
            });
            std::vector<Vec2> all;
            for (const auto& hull : hulls)
                all.insert(all.end(), hull.begin(), hull.end());
            return convexHull(std::move(all));
        }

        // A surface over the centre of a cell.
        struct Layer
        {
            float height  = 0.0F;
            bool  hanging = false; // needs something under it
            bool  facesUp = false;
        };

        using Layers = std::vector<std::pair<std::uint32_t, Layer>>; // and which cell

        // Whether a point is in a triangle, which looks up (turn: 1) or down (-1).
        // On an edge shared by two triangles: in the one it goes up or left along, so counted once.
        bool isOver(const std::array<Vec3, 3>& p, const Vec2& at, double turn)
        {
            bool inside = true;
            for (std::size_t i = 0; i < 3 && inside; ++i)
            {
                const Vec3&  a    = p[i];
                const Vec3&  b    = p[(i + 1) % 3];
                const double side = turn * ((b.x - a.x) * (at.y - a.y) - (b.y - a.y) * (at.x - a.x));
                const bool   owns = turn * (b.y - a.y) > 0.0 || (b.y == a.y && turn * (b.x - a.x) < 0.0);
                inside            = side > 0.0 || (side == 0.0 && owns);
            }
            return inside;
        }

        // Finds the surfaces of a part, once turned, over the centre of each cell.
        class LayerFinder
        {
          public:
            // `steepest`: how much at least a surface that needs support looks down, from 0 to -1.
            LayerFinder(const Mesh& mesh, const Rotation& rotation, const Grid& grid, double bed, double steepest)
                : mesh_(&mesh)
                , rotation_(rotation)
                , grid_(grid)
                , bed_(bed)
                , steepest_(steepest)
            {
            }

            void add(const Triangle& t, Layers& layers) const
            {
                const auto                c = mesh_->corners(t);
                const std::array<Vec3, 3> p{rotation_ * c[0], rotation_ * c[1], rotation_ * c[2]};
                const std::int32_t        left   = firstAfter(std::min({p[0].x, p[1].x, p[2].x}), grid_.origin.x);
                const std::int32_t        right  = lastBefore(std::max({p[0].x, p[1].x, p[2].x}), grid_.origin.x, grid_.width);
                const std::int32_t        bottom = firstAfter(std::min({p[0].y, p[1].y, p[2].y}), grid_.origin.y);
                const std::int32_t        top    = lastBefore(std::max({p[0].y, p[1].y, p[2].y}), grid_.origin.y, grid_.height);
                if (left > right || bottom > top)
                    return;
                const Vec3   n     = cross(p[1] - p[0], p[2] - p[0]);
                const double area2 = length(n);
                if (std::abs(n.z) <= 1e-9 * area2 || area2 <= 0.0)
                    return; // vertical: covers no cell
                Layer layer{0.0F, n.z < steepest_ * area2 && t.cut != kSocketSurface, n.z > 0.0};
                for (std::int32_t y = bottom; y <= top; ++y)
                    for (std::int32_t x = left; x <= right; ++x)
                    {
                        const Vec2 at = grid_.center(x, y);
                        if (!isOver(p, at, n.z > 0.0 ? 1.0 : -1.0))
                            continue;
                        const double z = p[0].z - (n.x * (at.x - p[0].x) + n.y * (at.y - p[0].y)) / n.z;
                        layer.height   = static_cast<float>(z - bed_);
                        layers.emplace_back(static_cast<std::uint32_t>(grid_.index(x, y)), layer);
                    }
            }

          private:
            // The cells whose centre is between two coordinates. Most triangles of a dense mesh fall between centres.
            [[nodiscard]] std::int32_t firstAfter(double x, double origin) const
            {
                return static_cast<std::int32_t>(std::max(std::ceil((x - origin) / grid_.cell - 0.5 - 1e-6), 0.0));
            }

            [[nodiscard]] std::int32_t lastBefore(double x, double origin, std::int32_t count) const
            {
                return static_cast<std::int32_t>(std::min(std::floor((x - origin) / grid_.cell - 0.5 + 1e-6), static_cast<double>(count - 1)));
            }

            const Mesh* mesh_;
            Rotation    rotation_;
            Grid        grid_;
            double      bed_; // how high it is, in the turned part
            double      steepest_;
        };

        // Adds the supports of a column, and what touches the bed. Going up, a surface
        // facing down enters the material, one facing up leaves it. Solids may touch or overlap.
        void addColumn(PrintCost& cost, std::span<const Layers::value_type> column, double firstLayer, double cellArea)
        {
            int    depth = 0;    // how many solids we are in
            double under = 0.0;  // where the last one ended: the part's own surface...
            bool   onBed = true; // ...or the bed
            for (const auto& [cell, layer] : column)
            {
                const auto height = static_cast<double>(layer.height);
                if (layer.facesUp)
                {
                    depth = std::max(depth - 1, 0);
                    if (depth == 0)
                    {
                        under = height;
                        onBed = false;
                    }
                    continue;
                }
                if (depth++ > 0 || !layer.hanging)
                    continue;
                if (height <= firstLayer)
                    cost.contactArea += cellArea;
                else if (height - under > kTouching)
                {
                    cost.supportVolume += (height - under) * cellArea;
                    cost.supportedArea += onBed ? cellArea : 2.0 * cellArea; // standing on the part, supports mark it twice
                }
            }
        }
    } // namespace

    double PrintCost::total() const noexcept
    {
        const double missingContact = std::max(0.0, kLeastContact * footprint - contactArea);
        return supportVolume + kMarkDepth * supportedArea + kUnstableDepth * missingContact * height + kPlugDepth * uprightPlugs + height;
    }

    std::optional<Rotation> placedOnBed(const Mesh& mesh, const Rotation& rotation, const BuildVolume& volume, const Monitor& monitor)
    {
        const auto yaw = yawToFit(volume, outlineOf(mesh, rotation, monitor));
        if (!yaw)
            return std::nullopt;
        return rotation.thenYaw(*yaw);
    }

    PrintCost printCost(const Mesh& mesh, const Vec3& up, std::span<const PlugAxis> plugs, const OrientationSettings& settings, const Monitor& monitor)
    {
        const Rotation rotation = rotationToZ(up);
        const Box3     box      = gather(
            monitor, mesh.vertices.size(), Box3{}, [&](Box3& all, std::size_t i) { all.add(rotation * mesh.vertices[i]); },
            [](Box3& all, const Box3& more) { all.add(more); });

        PrintCost cost;
        cost.height       = box.size().z;
        cost.footprint    = box.size().x * box.size().y;
        cost.uprightPlugs = uprightPlugs(plugs, normalized(up));

        // Every surface over each cell's centre: how high, and whether it is too flat to print on nothing.
        const Grid grid = Grid::covering({box.min.x, box.min.y}, {box.max.x, box.max.y}, kSupportCell, kSupportCells);

        const LayerFinder find{mesh, rotation, grid, box.min.z, -std::cos(settings.overhangAngle * std::numbers::pi / 180.0)};
        Layers            layers = gather(monitor, mesh.triangles.size(), Layers{}, [&](Layers& found, std::size_t i) { find.add(mesh.triangles[i], found); }, [](Layers& all, const Layers& more) { all.insert(all.end(), more.begin(), more.end()); });
        std::ranges::sort(layers, [](const auto& a, const auto& b) { return a.first != b.first ? a.first < b.first : a.second.height < b.second.height; });

        for (auto rest = std::span<const Layers::value_type>(layers); !rest.empty();)
        {
            const auto next = std::ranges::find_if(rest, [&](const auto& l) { return l.first != rest.front().first; });
            const auto size = static_cast<std::size_t>(next - rest.begin());
            addColumn(cost, rest.first(size), settings.firstLayer, grid.cell * grid.cell);
            rest = rest.subspan(size);
        }
        return cost;
    }

    std::optional<Orientation> bestOrientation(const Mesh& mesh, std::span<const PlugAxis> plugs, const OrientationSettings& settings, const Monitor& monitor)
    {
        const auto                 directions = directionsToTry(mesh, monitor);
        std::vector<ScanDirection> looks(directions.size());
        std::ranges::transform(directions, looks.begin(), &ScanDirection::of);
        std::vector<ScanResult> scanned;
        ScanLimits              limits;
        {
            const auto surface = ScanSurface::of(mesh, monitor);
            limits             = ScanLimits::of(surface, settings.overhangAngle, settings.firstLayer);
            scanned            = scan(surface, looks, limits, monitor);
        }

        struct Try
        {
            Vec3      up;
            PrintCost cost;
        };

        std::vector<Try> tries(directions.size());
        for (std::size_t i = 0; i < tries.size(); ++i)
            tries[i] = {directions[i], estimate(scanned[i], limits, directions[i], plugs)};
        std::ranges::stable_sort(tries, {}, [](const Try& t) { return t.cost.total(); });

        // The best that fit, measured.
        std::vector<Orientation> fitting;
        std::vector<Vec3>        ups;
        for (const auto& t : tries)
        {
            monitor.check();
            if (t.cost.height > settings.volume.height + kRounding || std::ranges::any_of(ups, [&](const Vec3& up) { return dot(up, t.up) > 0.9999; }))
                continue;
            if (const auto rotation = placedOnBed(mesh, rotationToZ(t.up), settings.volume, monitor))
            {
                ups.push_back(t.up);
                fitting.push_back({*rotation, t.cost});
            }
            if (fitting.size() == kMeasured)
                break;
        }
        if (fitting.empty())
            return std::nullopt;
        monitor.forEach(fitting.size(), [&](std::size_t i) { fitting[i].cost = printCost(mesh, ups[i], plugs, settings, monitor); });
        return *std::ranges::min_element(fitting, {}, [](const Orientation& o) { return o.cost.total(); });
    }
} // namespace geometry::section
