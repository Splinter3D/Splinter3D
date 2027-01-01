#include "layer_preview.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <numeric>
#include <utility>

namespace application::service
{
    namespace
    {
        using geometry::section::Vec2;
        using geometry::slicing::Layer;
        using geometry::slicing::ToolPath;

        constexpr double kFinest    = 0.02; // mm: no one sees more
        constexpr double kSharpest  = 0.5;  // cosine: beyond, the corner of a line is cut
        constexpr float  kSlope     = 0.8F; // of the sides of a line, as light falls on them
        constexpr float  kSlopeRise = 0.6F;

        // The renderer takes linear values.
        std::uint8_t linear(std::uint8_t value)
        {
            const double share = value / 255.0;
            return static_cast<std::uint8_t>(std::lround(255.0 * (share <= 0.04045 ? share / 12.92 : std::pow((share + 0.055) / 1.055, 2.4))));
        }

        std::array<std::uint8_t, 4> linearOf(LineKind kind)
        {
            const Rgb colour = colourOf(kind);
            return {linear(colour.red), linear(colour.green), linear(colour.blue), 255};
        }

        double distance(const Vec2& p, const Vec2& from, const Vec2& to)
        {
            const Vec2   way    = to - from;
            const double square = way.x * way.x + way.y * way.y;
            const double share  = square > 0.0 ? std::clamp(((p.x - from.x) * way.x + (p.y - from.y) * way.y) / square, 0.0, 1.0) : 0.0;
            return length(p - (from + way * share));
        }

        // Without the points a line is nearly straight at (Douglas and Peucker). The first and the last stay.
        std::vector<Vec2> thinned(const std::vector<Vec2>& points, double tolerance)
        {
            if (points.size() < 3)
                return points;
            std::vector<char>                                kept(points.size(), 0);
            std::vector<std::pair<std::size_t, std::size_t>> left{{0, points.size() - 1}};
            kept.front() = kept.back() = 1;
            while (!left.empty())
            {
                const auto [from, to] = left.back();
                left.pop_back();
                double      most = tolerance;
                std::size_t away = from;
                for (std::size_t i = from + 1; i < to; ++i)
                    if (const double off = distance(points[i], points[from], points[to]); off > most)
                    {
                        most = off;
                        away = i;
                    }
                if (away == from)
                    continue;
                kept[away] = 1;
                left.emplace_back(from, away);
                left.emplace_back(away, to);
            }
            std::vector<Vec2> rest;
            for (std::size_t i = 0; i < points.size(); ++i)
                if (kept[i] != 0 && (rest.empty() || length(points[i] - rest.back()) > 1e-6))
                    rest.push_back(points[i]);
            return rest;
        }

        // The points to draw a path with: the first again at the end if it is closed.
        std::vector<Vec2> pointsOf(const ToolPath& path, double tolerance)
        {
            if (!path.isClosed)
                return thinned(path.points, tolerance);
            auto round = path.points;
            round.push_back(path.points.front());
            return thinned(round, tolerance);
        }

        Vec2 unit(const Vec2& v)
        {
            const double size = length(v);
            return size > 0.0 ? v * (1.0 / size) : Vec2{1.0, 0.0};
        }

        // What is to the left of a line at one of its points, as far as its side is there.
        struct Side
        {
            Vec2   way; // unit vector
            double away = 0.0;
        };

        Side sideAt(const std::vector<Vec2>& points, std::size_t i, bool isClosed, double half)
        {
            const std::size_t last   = points.size() - 1;
            const auto        normal = [&](std::size_t from) {
                const Vec2 way = unit(points[from + 1] - points[from]);
                return Vec2{-way.y, way.x};
            };
            const bool isEnd  = i == 0 || i == last;
            const Vec2 before = isEnd && !isClosed ? normal(i == 0 ? 0 : last - 1) : normal(i == 0 ? last - 1 : i - 1);
            const Vec2 after  = isEnd && !isClosed ? before : normal(i == last ? 0 : i);
            const Vec2 middle = before + after;
            if (length(middle) < 1e-6) // it goes straight back
                return {before, half};
            const Vec2 way = unit(middle);
            return {way, half / std::max(way.x * before.x + way.y * before.y, kSharpest)};
        }

        void addPath(LineMesh& mesh, const ToolPath& path, double top, double height, double tolerance)
        {
            auto points = pointsOf(path, tolerance);
            if (points.size() < 2)
                return;
            const double half   = path.width / 2.0;
            const double bottom = top - height;
            if (!path.isClosed) // the plastic is round there: about as long as half a line more
            {
                points.front() = points.front() + unit(points.front() - points[1]) * half;
                points.back()  = points.back() + unit(points.back() - points[points.size() - 2]) * half;
            }
            const auto colour = linearOf(path.kind);
            const auto first  = static_cast<std::uint32_t>(mesh.vertices.size());
            const auto put    = [&](const Vec2& at, double z, const std::array<float, 3>& normal) {
                mesh.vertices.push_back({{static_cast<float>(at.x), static_cast<float>(at.y), static_cast<float>(z)}, normal, colour});
                mesh.box.add(Vec3{at.x, at.y, z});
            };
            for (std::size_t i = 0; i < points.size(); ++i)
            {
                const auto  side = sideAt(points, i, path.isClosed, half);
                const auto  x    = static_cast<float>(side.way.x) * kSlope;
                const auto  y    = static_cast<float>(side.way.y) * kSlope;
                const Vec2& at   = points[i];
                put(at + side.way * side.away, bottom, {x, y, kSlopeRise});
                put(at, top, {x, y, kSlopeRise}); // once for each side: walls show which way they face
                put(at, top, {-x, -y, kSlopeRise});
                put(at - side.way * side.away, bottom, {-x, -y, kSlopeRise});
            }
            const auto add  = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c) { mesh.indices.insert(mesh.indices.end(), {first + a, first + b, first + c}); };
            const auto last = static_cast<std::uint32_t>(points.size() - 1);
            for (std::uint32_t i = 0; i < last; ++i) // left, ridge, ridge, right; then the same of the next point
            {
                const std::uint32_t now  = 4 * i;
                const std::uint32_t next = now + 4;
                add(now, now + 1, next);
                add(next, now + 1, next + 1);
                add(now + 2, now + 3, next + 2);
                add(next + 2, now + 3, next + 3);
            }
            if (!path.isClosed)
            {
                add(0, 3, 1);
                add(4 * last, 4 * last + 1, 4 * last + 3);
            }
        }

        // How many points layers take, one drawn as finely as `tolerance` says.
        std::size_t pointsIn(std::span<const Layer> layers, double tolerance, const geometry::section::Monitor& monitor)
        {
            std::vector<std::size_t> counts(layers.size());
            monitor.forEach(layers.size(), [&](std::size_t i) {
                counts[i] = std::accumulate(layers[i].paths.begin(), layers[i].paths.end(), std::size_t{0}, [&](std::size_t sum, const ToolPath& path) { return sum + pointsOf(path, tolerance).size(); });
            });
            return std::accumulate(counts.begin(), counts.end(), std::size_t{0});
        }

        // The lines of a model in all layers, which then no longer have them.
        LineMesh joined(std::vector<std::vector<LineMesh>>& layers, std::size_t model)
        {
            LineMesh    whole;
            std::size_t vertices = 0;
            std::size_t indices  = 0;
            for (const auto& layer : layers)
            {
                vertices += layer[model].vertices.size();
                indices += layer[model].indices.size();
            }
            whole.vertices.reserve(vertices);
            whole.indices.reserve(indices);
            for (auto& layer : layers)
                whole.add(std::exchange(layer[model], {}));
            return whole;
        }
    } // namespace

    Rgb colourOf(LineKind kind) noexcept
    {
        switch (kind)
        {
            case LineKind::Skirt:
            case LineKind::Brim:
                return {0x2b, 0xb0, 0xa6};
            case LineKind::Support:
                return {0x4c, 0xc3, 0x4f};
            case LineKind::InnerWall:
                return {0xff, 0xd5, 0x4a};
            case LineKind::OuterWall:
                return {0xff, 0x7d, 0x38};
            case LineKind::Bridge:
                return {0x4d, 0x8f, 0xd6};
            case LineKind::Solid:
                return {0xa8, 0x66, 0xd8};
            case LineKind::Infill:
            default:
                return {0xd0, 0x3f, 0x3a};
        }
    }

    std::string_view idOf(LineKind kind) noexcept
    {
        constexpr std::array<std::string_view, kLineKinds.size()> kIds{"skirt", "brim", "support", "inner_wall", "outer_wall", "bridge", "solid", "infill"};
        const auto                                                place = static_cast<std::size_t>(std::ranges::find(kLineKinds, kind) - kLineKinds.begin());
        return place < kIds.size() ? kIds[place] : kIds.back();
    }

    void LineMesh::add(const LineMesh& other)
    {
        const auto first = static_cast<std::uint32_t>(vertices.size());
        vertices.insert(vertices.end(), other.vertices.begin(), other.vertices.end());
        std::ranges::transform(other.indices, std::back_inserter(indices), [first](std::uint32_t index) { return first + index; });
        box.add(other.box);
    }

    LineMesh meshOf(const Layer& layer, double height, double tolerance, const ChosenModels& models)
    {
        LineMesh mesh;
        for (const auto& path : layer.paths)
            if (models.empty() || models.contains(path.model))
                addPath(mesh, path, layer.top, height, tolerance);
        return mesh;
    }

    std::vector<LineMesh> meshesOf(std::span<const Layer> layers, std::size_t models, double height, std::size_t most, const geometry::section::Monitor& monitor)
    {
        constexpr double kCoarsest = 0.5; // mm: what is left is then drawn whatever it takes
        double           tolerance = kFinest;
        while (tolerance < kCoarsest && pointsIn(layers, tolerance, monitor) > most)
            tolerance *= 2.0;
        std::vector<std::vector<LineMesh>> parts(layers.size(), std::vector<LineMesh>(models + 1));
        monitor.forEach(layers.size(), [&](std::size_t i) {
            for (const auto& path : layers[i].paths)
                addPath(parts[i][std::min(path.model, models)], path, layers[i].top, height, tolerance);
        });
        std::vector<LineMesh> wholes(models + 1);
        for (std::size_t model = 0; model < wholes.size(); ++model)
            wholes[model] = joined(parts, model);
        return wholes;
    }

    PrintEstimate SlicedPrint::estimate() const
    {
        PrintEstimate all;
        for (const auto& plate : plates)
            all.add(plate.estimate);
        return all;
    }

    bool SlicedPrint::isOf(const std::vector<ModelId>& ids) const
    {
        return std::ranges::is_permutation(models, ids, {}, &SceneService::Model::id);
    }

    Vec3 plateOrigin(const Box3& models, const BuildVolume& volume)
    {
        const Vec3 middle = models.center() - middleOf(volume);
        return {middle.x, middle.y, models.min.z};
    }
} // namespace application::service
