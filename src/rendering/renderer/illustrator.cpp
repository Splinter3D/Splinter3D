#include "rendering/renderer/illustrator.hpp"

#include "geometry/section/contact.hpp"
#include "geometry/section/parallel.hpp"
#include "geometry/section/raster.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <utility>

namespace rendering
{
    namespace
    {
        using geometry::section::Monitor;
        using geometry::section::Vec2;
        using geometry::section::Vec3;

        constexpr std::size_t   kFiner   = 2;  // samples across each pixel, for smooth edges
        constexpr std::size_t   kBand    = 64; // rows of samples drawn at a time
        constexpr std::uint16_t kNothing = std::numeric_limits<std::uint16_t>::max();
        constexpr int           kTones   = 40; // as few as look smooth: pictures compress better

        // Samples as seen, by rows.
        struct Samples
        {
            std::size_t                 width;
            std::size_t                 height;
            std::vector<float>          depth;  // the higher, the closer
            std::vector<std::uint16_t>  what;   // a figure; from figures on, a line; or kNothing
            std::vector<Figure::Normal> facing; // along the picture's axes

            Samples(std::size_t w, std::size_t h)
                : width(w)
                , height(h)
                , depth(w * h)
                , what(w * h)
                , facing(w * h)
            { }

            // Whether something in front of that depth is there already.
            [[nodiscard]] bool isHidden(std::size_t at, float behind) const
            {
                return what[at] != kNothing && behind <= depth[at];
            }
        };

        // Rows of samples drawn together.
        struct Band
        {
            std::size_t first;
            std::size_t last; // not in it
        };

        // A figure as the camera sees it.
        struct Projected
        {
            const Figure::Level*              level = nullptr;
            std::vector<std::array<float, 3>> points;
            geometry::section::Rotation       turn; // of the figure's directions, to the picture's axes
        };

        Projected projectedOn(const Samples& samples, const Drawn& item, const OrthographicCamera& camera, const Monitor& monitor)
        {
            Projected result;
            result.level       = &item.figure->forPixel(static_cast<double>(kFiner) / camera.scale);
            const auto& rows   = item.placement.rotation.rows;
            const auto  turned = [&](const Vec3& axis) { return rows[0] * axis.x + rows[1] * axis.y + rows[2] * axis.z; };
            result.turn        = {{turned(camera.right), turned(camera.up), turned(camera.toward)}};
            const double left  = static_cast<double>(samples.width) / 2.0;
            const double top   = static_cast<double>(samples.height) / 2.0;
            result.points.resize(result.level->points.size());
            geometry::section::forEachItem(monitor, result.points.size(), [&](std::size_t i) {
                const auto& p    = result.level->points[i];
                const Vec3  at   = camera.project(item.placement({static_cast<double>(p[0]), static_cast<double>(p[1]), static_cast<double>(p[2])}));
                result.points[i] = {static_cast<float>(at.x + left), static_cast<float>(at.y + top), static_cast<float>(at.z)};
            });
            return result;
        }

        std::size_t clampedSample(double value, std::size_t limit)
        {
            return static_cast<std::size_t>(std::clamp(value, 0.0, static_cast<double>(limit)));
        }

        // A triangle as the camera sees it.
        struct Facet
        {
            std::array<Vec3, 3> corners;
            double              area; // twice, and negative if it turns the other way

            explicit Facet(const std::array<const std::array<float, 3>*, 3>& points)
                : corners{toVec3(*points[0]), toVec3(*points[1]), toVec3(*points[2])}
                , area((corners[1].x - corners[0].x) * (corners[2].y - corners[0].y) - (corners[1].y - corners[0].y) * (corners[2].x - corners[0].x))
            { }

            // How much of a point is each corner's.
            [[nodiscard]] Vec3 sharesAt(double x, double y) const
            {
                const auto& [a, b, c] = corners;
                const double ofA      = ((b.x - x) * (c.y - y) - (b.y - y) * (c.x - x)) / area;
                const double ofB      = ((c.x - x) * (a.y - y) - (c.y - y) * (a.x - x)) / area;
                return {ofA, ofB, 1.0 - ofA - ofB};
            }

            static Vec3 toVec3(const std::array<float, 3>& p)
            {
                return {static_cast<double>(p[0]), static_cast<double>(p[1]), static_cast<double>(p[2])};
            }
        };

        // Draws a triangle of a figure; directionAt(corner): that of the surface there.
        template <typename DirectionAt>
        void drawFacet(Samples& samples, const Facet& facet, std::uint16_t number, const Band& band, const DirectionAt& directionAt)
        {
            const auto& [a, b, c] = facet.corners;
            // Samples are in the middle of their cell.
            const std::size_t   x0 = clampedSample(std::ceil(std::min({a.x, b.x, c.x}) - 0.5), samples.width);
            const std::size_t   x1 = clampedSample(std::floor(std::max({a.x, b.x, c.x}) + 0.5), samples.width);
            const std::size_t   y0 = std::max(clampedSample(std::ceil(std::min({a.y, b.y, c.y}) - 0.5), samples.height), band.first);
            const std::size_t   y1 = std::min(clampedSample(std::floor(std::max({a.y, b.y, c.y}) + 0.5), samples.height), band.last);
            std::array<Vec3, 3> normals;
            bool                known = false; // most small triangles show in no sample
            for (std::size_t y = y0; y < y1; ++y)
                for (std::size_t x = x0; x < x1; ++x)
                {
                    const Vec3 shares = facet.sharesAt(static_cast<double>(x) + 0.5, static_cast<double>(y) + 0.5);
                    if (shares.x < -1e-6 || shares.y < -1e-6 || shares.z < -1e-6)
                        continue;
                    const auto        depth = static_cast<float>(shares.x * a.z + shares.y * b.z + shares.z * c.z);
                    const std::size_t at    = y * samples.width + x;
                    if (samples.isHidden(at, depth))
                        continue;
                    if (!known)
                        normals = {directionAt(0), directionAt(1), directionAt(2)};
                    known  = true;
                    Vec3 n = normalized(normals[0] * shares.x + normals[1] * shares.y + normals[2] * shares.z);
                    if (n.z < 0.0) // the inside of a surface with holes
                        n = -n;
                    samples.depth[at]  = depth;
                    samples.what[at]   = number;
                    samples.facing[at] = {static_cast<std::int8_t>(std::lround(n.x * 127.0)), static_cast<std::int8_t>(std::lround(n.y * 127.0)),
                                          static_cast<std::int8_t>(std::lround(n.z * 127.0))};
                }
        }

        void drawFigure(Samples& samples, const Projected& figure, std::uint16_t number, const Band& band)
        {
            const auto& level = *figure.level;
            const auto  low   = static_cast<float>(band.first);
            const auto  high  = static_cast<float>(band.last);
            for (std::size_t t = 0; t < level.triangles.size(); ++t)
            {
                const auto& a = figure.points[level.triangles[t][0]];
                const auto& b = figure.points[level.triangles[t][1]];
                const auto& c = figure.points[level.triangles[t][2]];
                if (std::max({a[1], b[1], c[1]}) < low || std::min({a[1], b[1], c[1]}) > high)
                    continue;
                if (const Facet facet({&a, &b, &c}); std::abs(facet.area) >= 1e-9)
                    drawFacet(samples, facet, number, band, [&](std::size_t corner) {
                        const auto& n = level.normals[t][corner];
                        return figure.turn * Vec3{static_cast<double>(n[0]), static_cast<double>(n[1]), static_cast<double>(n[2])};
                    });
            }
        }

        void drawLine(Samples& samples, const Vec3& from, const Vec3& to, double width, std::uint16_t number, const Band& band)
        {
            const Vec2   along{to.x - from.x, to.y - from.y};
            const double length2 = std::max(dot(along, along), 1e-9);
            const double half    = width / 2.0;
            const auto   x0      = clampedSample(std::min(from.x, to.x) - half, samples.width);
            const auto   x1      = clampedSample(std::max(from.x, to.x) + half + 1.0, samples.width);
            const auto   y0      = std::max(clampedSample(std::min(from.y, to.y) - half, samples.height), band.first);
            const auto   y1      = std::min(clampedSample(std::max(from.y, to.y) + half + 1.0, samples.height), band.last);
            for (std::size_t y = y0; y < y1; ++y)
                for (std::size_t x = x0; x < x1; ++x)
                {
                    const Vec2   p{static_cast<double>(x) + 0.5 - from.x, static_cast<double>(y) + 0.5 - from.y};
                    const double t = std::clamp(dot(p, along) / length2, 0.0, 1.0);
                    if (length(p - along * t) > half)
                        continue;
                    const auto        depth = static_cast<float>(from.z + (to.z - from.z) * t + half);
                    const std::size_t at    = y * samples.width + x;
                    if (samples.isHidden(at, depth))
                        continue;
                    samples.depth[at] = depth;
                    samples.what[at]  = number;
                }
        }

        // Whether an outline goes through a sample: between two figures, around
        // one, where part of a figure is in front of another, or along an edge.
        bool isOutline(const Samples& samples, std::size_t x, std::size_t y, std::size_t figures)
        {
            const std::size_t   at   = y * samples.width + x;
            const std::uint16_t what = samples.what[at];
            const auto&         n    = samples.facing[at];
            const double        nz   = std::max(static_cast<double>(n[2]) / 127.0, 0.15);
            const auto          ends = [&](std::ptrdiff_t dx, std::ptrdiff_t dy) {
                const auto column = static_cast<std::ptrdiff_t>(x) + dx;
                const auto row    = static_cast<std::ptrdiff_t>(y) + dy;
                if (column < 0 || row < 0 || column >= static_cast<std::ptrdiff_t>(samples.width) || row >= static_cast<std::ptrdiff_t>(samples.height))
                    return false;
                const std::size_t   other = static_cast<std::size_t>(row) * samples.width + static_cast<std::size_t>(column);
                const std::uint16_t there = samples.what[other];
                if (there != what)
                    return there < figures || there == kNothing; // lines have none
                if (what == kNothing)
                    return false;
                const auto   steps = static_cast<double>(std::abs(dx) + std::abs(dy));
                const double slope = (std::abs(static_cast<double>(n[0]) * static_cast<double>(dx)) + std::abs(static_cast<double>(n[1]) * static_cast<double>(dy))) / 127.0 / nz;
                return std::abs(static_cast<double>(samples.depth[at]) - static_cast<double>(samples.depth[other])) > 4.0 * steps + 3.0 * slope;
            };
            if (ends(1, 0) || ends(-1, 0) || ends(0, 1) || ends(0, -1) || ends(2, 0) || ends(-2, 0) || ends(0, 2) || ends(0, -2))
                return true;
            if (what == kNothing || x < 2 || y < 2 || x + 2 >= samples.width || y + 2 >= samples.height)
                return false;
            // An edge: the surface turns between the two sides of the sample. Looked at from
            // two distances: the odd speck of a detailed surface is no edge. Nothing else is
            // that close, or there would be an outline already.
            const auto turns = [&](std::size_t before, std::size_t after) {
                const auto& a = samples.facing[before];
                const auto& b = samples.facing[after];
                return static_cast<double>(a[0] * b[0] + a[1] * b[1] + a[2] * b[2]) < 0.6 * 127.0 * 127.0;
            };
            const std::size_t row = samples.width;
            return (turns(at - 1, at + 1) && turns(at - 2, at + 2)) || (turns(at - row, at + row) && turns(at - 2 * row, at + 2 * row));
        }

        double lightOn(const Figure::Normal& n)
        {
            // From above, on the left, behind the viewer.
            constexpr Vec3 kLight{-0.36, 0.72, 0.59};
            const double   light = (static_cast<double>(n[0]) * kLight.x + static_cast<double>(n[1]) * kLight.y + static_cast<double>(n[2]) * kLight.z) / 127.0;
            const double   tone  = 0.58 + 0.27 * (light + 0.6);
            return std::round(std::clamp(tone, 0.45, 1.0) * kTones) / kTones;
        }

        // What the camera sees of a scene.
        Samples sampled(std::span<const Drawn> scene, std::span<const DrawnLine> lines, const OrthographicCamera& camera, const Canvas& canvas, const Monitor& monitor)
        {
            Samples            samples(canvas.width * kFiner, canvas.height * kFiner);
            OrthographicCamera finer = camera;
            finer.scale *= static_cast<double>(kFiner);

            std::vector<Projected> figures(scene.size());
            monitor.forEach(scene.size(), [&](std::size_t i) { figures[i] = projectedOn(samples, scene[i], finer, monitor); });
            const auto onSamples = [&](const Vec3& p) {
                const Vec3 at = finer.project(p);
                return Vec3{at.x + static_cast<double>(samples.width) / 2.0, at.y + static_cast<double>(samples.height) / 2.0, at.z};
            };
            monitor.forEach((samples.height + kBand - 1) / kBand, [&](std::size_t number) {
                const Band band{number * kBand, std::min((number + 1) * kBand, samples.height)};
                std::fill(samples.what.begin() + static_cast<std::ptrdiff_t>(band.first * samples.width),
                          samples.what.begin() + static_cast<std::ptrdiff_t>(band.last * samples.width), kNothing);
                for (std::size_t i = 0; i < figures.size(); ++i)
                    drawFigure(samples, figures[i], static_cast<std::uint16_t>(i), band);
                for (std::size_t i = 0; i < lines.size(); ++i)
                    drawLine(samples, onSamples(lines[i].from), onSamples(lines[i].to), lines[i].width * static_cast<double>(kFiner),
                             static_cast<std::uint16_t>(scene.size() + i), band);
            });
            return samples;
        }

        // The color of a sample, and how light it is.
        std::pair<renderer::Color, double> colorAt(const Samples& samples, std::size_t x, std::size_t y, std::span<const Drawn> scene, std::span<const DrawnLine> lines,
                                                   const renderer::Color& background)
        {
            const std::size_t   at   = y * samples.width + x;
            const std::uint16_t what = samples.what[at];
            if (what != kNothing && what >= scene.size())
                return {lines[what - scene.size()].color, 1.0};
            if (isOutline(samples, x, y, scene.size()))
                return {{0x26, 0x2b, 0x33}, 1.0};
            if (what == kNothing)
                return {background, 1.0};
            return {scene[what].color, lightOn(samples.facing[at])};
        }

        std::optional<Picture::Name> nameOf(const Samples& samples, std::uint16_t number, const Monitor& monitor)
        {
            // How far each point is from anything else, on cells of a few samples.
            constexpr double         kCell = 6.0;
            const auto               grid  = geometry::section::Grid::covering({0.0, 0.0}, {static_cast<double>(samples.width), static_cast<double>(samples.height)}, kCell, 2048);
            geometry::section::Marks elsewhere(grid.count(), 1);
            bool                     visible = false;
            for (std::int32_t row = 0; row < grid.height; ++row)
                for (std::int32_t column = 0; column < grid.width; ++column)
                {
                    const Vec2 p = grid.center(column, row);
                    if (p.x < 0.0 || p.y < 0.0 || p.x >= static_cast<double>(samples.width) || p.y >= static_cast<double>(samples.height))
                        continue;
                    if (samples.what[static_cast<std::size_t>(p.y) * samples.width + static_cast<std::size_t>(p.x)] == number)
                    {
                        elsewhere[grid.index(column, row)] = 0;
                        visible                            = true;
                    }
                }
            if (!visible)
                return std::nullopt;
            const geometry::section::ClearanceMap map{grid, geometry::section::distanceToMarks(grid, elsewhere, monitor)};
            const auto                            best = map.best();
            return Picture::Name{best.position * (1.0 / static_cast<double>(kFiner)), best.distance / static_cast<double>(kFiner)};
        }
    } // namespace

    OrthographicCamera fitted(OrthographicCamera camera, std::span<const Drawn> scene, std::size_t width, std::size_t height, double margin)
    {
        Vec2 least{std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity()};
        Vec2 most{-std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity()};
        camera.scale = 1.0;
        for (const auto& item : scene)
            for (const auto& p : item.figure->levels().back().points)
            {
                const Vec3 at = camera.project(item.placement({static_cast<double>(p[0]), static_cast<double>(p[1]), static_cast<double>(p[2])}));
                least         = {std::min(least.x, at.x), std::min(least.y, at.y)};
                most          = {std::max(most.x, at.x), std::max(most.y, at.y)};
            }
        if (least.x > most.x)
            return camera;
        const Vec2 center = (least + most) * 0.5;
        camera.middle     = camera.middle + camera.right * center.x - camera.up * center.y;
        const auto room   = [&](std::size_t pixels) { return std::max(static_cast<double>(pixels) - 2.0 * margin, 1.0); };
        camera.scale      = std::min(room(width) / std::max(most.x - least.x, 1e-3), room(height) / std::max(most.y - least.y, 1e-3));
        return camera;
    }

    Picture draw(std::span<const Drawn> scene, std::span<const DrawnLine> lines, const OrthographicCamera& camera, const Canvas& canvas,
                 const geometry::section::Monitor& monitor)
    {
        const Samples samples = sampled(scene, lines, camera, canvas, monitor);
        Picture       picture;
        picture.image = {canvas.width, canvas.height, std::vector<std::uint8_t>(canvas.width * canvas.height * 3)};
        monitor.forEach(canvas.height, [&](std::size_t row) {
            for (std::size_t column = 0; column < canvas.width; ++column)
            {
                std::array<double, 3> sum{};
                for (std::size_t y = row * kFiner; y < (row + 1) * kFiner; ++y)
                    for (std::size_t x = column * kFiner; x < (column + 1) * kFiner; ++x)
                    {
                        const auto [color, tone] = colorAt(samples, x, y, scene, lines, canvas.background);
                        sum[0] += static_cast<double>(color.r) * tone;
                        sum[1] += static_cast<double>(color.g) * tone;
                        sum[2] += static_cast<double>(color.b) * tone;
                    }
                for (std::size_t channel = 0; channel < 3; ++channel)
                    picture.image.rgb[(row * canvas.width + column) * 3 + channel] =
                        static_cast<std::uint8_t>(std::lround(std::clamp(sum[channel] / static_cast<double>(kFiner * kFiner), 0.0, 255.0)));
            }
        });

        picture.names.resize(scene.size());
        monitor.forEach(scene.size(), [&](std::size_t i) {
            if (scene[i].named)
                picture.names[i] = nameOf(samples, static_cast<std::uint16_t>(i), monitor);
        });
        return picture;
    }
} // namespace rendering
