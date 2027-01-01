#include "toolpaths.hpp"

#include "geometry/slicing/fill.hpp"
#include "geometry/slicing/infill.hpp"
#include "geometry/slicing/region.hpp"
#include "geometry/slicing/slices.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <limits>
#include <numbers>
#include <numeric>
#include <utility>

namespace geometry::slicing
{
    namespace
    {
        using section::Vec2;

        constexpr double kRoundness      = 1.0 - std::numbers::pi / 4.0; // what the round sides of a line lack, in layer heights
        constexpr double kDiagonal       = std::numbers::pi / 4.0;
        constexpr double kSupportGap     = 0.6; // mm beside the model
        constexpr double kSupportMargin  = 1.0; // mm around what it holds: what is thin would not stand
        constexpr double kSupportSpacing = 2.5; // mm between its lines
        constexpr double kSkirtGap       = 3.0; // mm

        std::vector<Vec2> pointsOf(const Clipper2Lib::Path64& path)
        {
            std::vector<Vec2> points(path.size());
            std::ranges::transform(path, points.begin(), toMillimeters);
            return points;
        }

        double lengthOf(const Region& lines)
        {
            return std::accumulate(lines.begin(), lines.end(), 0.0, [](double sum, const auto& line) { return sum + Clipper2Lib::Length(line) / kUnits; });
        }

        void addLoops(const Region& loops, Kind kind, double width, std::vector<ToolPath>& paths)
        {
            for (const auto& loop : loops)
            {
                auto points = pointsOf(loop);
                // They all start at the back, for the seam to be a line there.
                std::ranges::rotate(points, std::ranges::max_element(points, {}, [](const Vec2& p) { return std::pair(p.y, p.x); }));
                paths.push_back({std::move(points), kind, true, width});
            }
        }

        void addOpen(const Region& lines, Kind kind, double width, std::vector<ToolPath>& paths)
        {
            std::ranges::transform(lines, std::back_inserter(paths), [&](const auto& line) { return ToolPath{pointsOf(line), kind, false, width}; });
        }

        void addLines(const Region& region, double angle, double spacing, Kind kind, double width, std::vector<ToolPath>& paths)
        {
            const bool isJoined = spacing < 1.5 * width || kind == Kind::Support;
            std::ranges::transform(linesIn(region, angle, spacing, isJoined), std::back_inserter(paths), [&](const std::vector<Vec2>& line) { return ToolPath{line, kind, false, width}; });
        }

        // Draws a wall along the edge of a region. Where there is no room for a line
        // on each side, the two have less plastic.
        void addWall(const Region& region, Kind kind, double width, std::vector<ToolPath>& paths)
        {
            constexpr double kJustEnough = 1.9; // lines
            const Region     loops       = grown(region, -width / 2.0);
            const Region     wide        = grown(grown(region, -kJustEnough * width / 2.0), kJustEnough * width / 2.0 + 0.01);
            const Region     narrow      = opened(without(region, wide), 0.1 * width);
            if (narrow.empty())
            {
                addLoops(loops, kind, width, paths);
                return;
            }
            Region around = loops;
            for (auto& loop : around)
                if (!loop.empty())
                    loop.push_back(loop.front());
            addOpen(cutLines(around, narrow).outside, kind, width, paths);
            for (const auto& piece : piecesOf(narrow))
            {
                const Region lines = cutLines(around, piece).inside;
                if (const double length = lengthOf(lines); length > 0.0)
                    addOpen(lines, kind, std::clamp(areaOf(piece) / length, 0.3 * width, width), paths);
            }
        }

        // What all layers work with.
        struct Work
        {
            SliceOptions        options;
            std::vector<Region> slices;
            std::vector<Region> supports; // empty without any
        };

        // What is in each of the layers from first to last; nothing beyond them.
        Region inAll(const std::vector<Region>& slices, std::ptrdiff_t first, std::ptrdiff_t last)
        {
            if (first < 0 || last >= std::ssize(slices))
                return {};
            Region common = slices[static_cast<std::size_t>(first)];
            for (auto i = first + 1; i <= last && !common.empty(); ++i)
                common = shared(common, slices[static_cast<std::size_t>(i)]);
            return common;
        }

        // Fills the inside of a layer: solid near the top and the bottom of the model, sparse elsewhere.
        void addInside(const Work& work, std::size_t index, const Region& inside, std::vector<ToolPath>& paths)
        {
            const SliceOptions&       options = work.options;
            const double              width   = options.line;
            const auto                i       = static_cast<std::ptrdiff_t>(index);
            const auto                shell   = std::max<std::ptrdiff_t>(std::lround(std::ceil(options.shell / options.layer - 1e-6)), 1);
            const double              angle   = index % 2 == 0 ? kDiagonal : 3.0 * kDiagonal;
            const Clipper2Lib::Rect64 area    = Clipper2Lib::GetBounds(inside);
            if (inside.empty() || area.IsEmpty())
                return;

            Region solid = inside;
            if (options.infill < 0.99)
            {
                const Region buried = shared(inAll(work.slices, i - shell, i - 1), inAll(work.slices, i + 1, i + shell));
                // A little more than what shows, to hold on to what is under it.
                solid = shared(grown(opened(without(inside, buried), 0.2 * width), width), inside);
            }
            Region bridges;
            if (index > 0)
                bridges = shared(grown(opened(without(inside, grown(work.slices[index - 1], width / 2.0)), 2.0 * width), 3.0 * width), inside);
            const auto reached = [&](const Region& region) { return grown(region, -0.25 * width); };
            for (const auto& bridge : piecesOf(bridges))
                addLines(reached(bridge), shortestWayAcross(bridge), width, Kind::Bridge, width, paths);
            addLines(reached(without(solid, bridges)), angle, width, Kind::Solid, width, paths);
            if (options.infill > 0.0)
                std::ranges::move(infillIn(reached(without(inside, united(solid, bridges))), {options.pattern, options.infill, width, index, static_cast<double>(index + 1) * options.layer}),
                                  std::back_inserter(paths));
        }

        // Columns under what leans out by more than 45 degrees, a layer below it and beside the model.
        std::vector<Region> supportsOf(const std::vector<Region>& slices, const SliceOptions& options, const section::Monitor& monitor)
        {
            std::vector<Region> hanging(slices.size());
            std::vector<Region> blocked(slices.size());
            monitor.forEach(slices.size(), [&](std::size_t i) {
                if (i > 0)
                    hanging[i] = grown(opened(without(slices[i], grown(slices[i - 1], options.layer)), 0.2), kSupportMargin);
                Region covered = slices[i];
                if (i > 0)
                    covered = united(covered, slices[i - 1]);
                if (i + 1 < slices.size())
                    covered = united(covered, slices[i + 1]);
                blocked[i] = grown(covered, kSupportGap);
            });
            std::vector<Region> supports(slices.size());
            Region              column;
            for (std::size_t i = slices.size(); i-- > 0;)
            {
                monitor.check();
                // What hangs over is subtracted there, and would be taken out just under it: a gap to break it off.
                if (i + 2 < slices.size())
                    column = united(column, hanging[i + 2]);
                column      = Clipper2Lib::SimplifyPaths(without(column, blocked[i]), 0.05 * kUnits);
                supports[i] = opened(column, 2.0 * options.line);
            }
            return supports;
        }

        void addSupports(const Work& work, std::size_t i, std::vector<ToolPath>& paths)
        {
            const double width = work.options.line;
            if (work.supports.empty() || work.supports[i].empty())
                return;
            // Closer lines on the first layer, to hold on to the bed, and on the last, to carry what comes over.
            const Region above = i + 2 < work.supports.size() ? work.supports[i + 2] : Region{};
            const Region dense = i == 0 ? work.supports[i] : opened(without(work.supports[i], above), width);
            addLoops(grown(work.supports[i], -width / 2.0), Kind::Support, width, paths);
            const Region inside = grown(work.supports[i], -width);
            addLines(shared(dense, inside), std::numbers::pi / 2.0, 2.0 * width, Kind::Support, width, paths);
            addLines(without(inside, dense), 0.0, kSupportSpacing, Kind::Support, width, paths);
        }

        // Around everything on the bed: a brim to hold it, or a skirt.
        void addSurroundings(const Work& work, std::vector<ToolPath>& paths)
        {
            const SliceOptions& options = work.options;
            Region              all     = work.supports.empty() ? work.slices.front() : united(work.slices.front(), work.supports.front());
            std::erase_if(all, [](const auto& outline) { return !Clipper2Lib::IsPositive(outline); }); // not in holes
            const auto addAround = [&](double by, Kind kind) {
                Region loops = grown(all, by);
                std::erase_if(loops, [](const auto& outline) { return !Clipper2Lib::IsPositive(outline); });
                addLoops(loops, kind, options.line, paths);
            };
            if (options.brim <= 0.0)
            {
                addAround(kSkirtGap, Kind::Skirt);
                return;
            }
            for (auto i = std::lround(options.brim / options.line); i > 0; --i) // from the outside in
                addAround((static_cast<double>(i) - 0.5) * options.line, Kind::Brim);
        }

        // Orders paths so that the nozzle goes the shortest way to the next, as far as the next tells; lines may be drawn backwards.
        void order(std::span<ToolPath> paths, Vec2& at)
        {
            for (std::size_t done = 0; done < paths.size(); ++done)
            {
                double      nearest = std::numeric_limits<double>::infinity();
                std::size_t next    = done;
                bool        isBack  = false;
                for (std::size_t i = done; i < paths.size(); ++i)
                {
                    const double toStart = section::length(paths[i].points.front() - at);
                    const double toEnd   = paths[i].isClosed ? toStart : section::length(paths[i].points.back() - at);
                    if (std::min(toStart, toEnd) < nearest)
                    {
                        nearest = std::min(toStart, toEnd);
                        next    = i;
                        isBack  = toEnd < toStart;
                    }
                }
                std::swap(paths[done], paths[next]);
                if (isBack)
                    std::ranges::reverse(paths[done].points);
                at = paths[done].isClosed ? paths[done].points.front() : paths[done].points.back();
            }
        }

        // One kind after the other.
        void orderByKind(std::vector<ToolPath>& paths, Vec2& at)
        {
            std::ranges::stable_sort(paths, {}, &ToolPath::kind);
            for (auto first = paths.begin(); first != paths.end();)
            {
                const auto last = std::find_if(first, paths.end(), [&](const ToolPath& path) { return path.kind != first->kind; });
                order({first, last}, at);
                first = last;
            }
        }

        // A piece of the layer is finished before the next.
        void addPiece(const Work& work, std::size_t index, Region region, std::vector<ToolPath>& paths)
        {
            const SliceOptions& options = work.options;
            for (int wall = 0; wall < options.walls && !region.empty(); ++wall)
            {
                addWall(region, wall == 0 ? Kind::OuterWall : Kind::InnerWall, options.line, paths);
                region = grown(region, -options.line);
            }
            addInside(work, index, region, paths);
        }

        Layer layerOf(const Work& work, std::size_t index)
        {
            const SliceOptions& options = work.options;
            Layer               layer{static_cast<double>(index + 1) * options.layer, {}, 0.0, 0.0};
            Vec2                at;
            const auto          finish = [&](std::vector<ToolPath> paths) {
                std::erase_if(paths, [](const ToolPath& path) { return path.points.size() < 2; });
                orderByKind(paths, at);
                std::ranges::move(paths, std::back_inserter(layer.paths));
            };
            std::vector<ToolPath> around;
            if (index == 0)
                addSurroundings(work, around);
            addSupports(work, index, around);
            finish(std::move(around));

            // The round side of the outer line sticks out of where it is counted to be.
            const Region covered = grown(work.slices[index], -options.layer * kRoundness / 2.0);
            layer.area           = areaOf(covered);
            layer.lost           = layer.area - areaOf(opened(covered, options.line));
            auto pieces          = piecesOf(covered);
            while (!pieces.empty())
            {
                const auto            nearest = std::ranges::min_element(pieces, {}, [&](const Region& piece) { return section::length(toMillimeters(piece.front().front()) - at); });
                std::vector<ToolPath> paths;
                addPiece(work, index, std::move(*nearest), paths);
                std::swap(*nearest, pieces.back());
                pieces.pop_back();
                finish(std::move(paths));
            }
            return layer;
        }

        // How far a box is from another, seen from above; 0 or less if one is over the other.
        double gapBetween(const section::Box3& a, const section::Box3& b)
        {
            return std::max({a.min.x - b.max.x, b.min.x - a.max.x, a.min.y - b.max.y, b.min.y - a.max.y});
        }

        // Says which model a line is for: the one it is at, or the nearest. Around several, it is for none.
        void findModel(ToolPath& path, const std::vector<section::Box3>& models)
        {
            section::Box3 box;
            for (const Vec2& point : path.points)
                box.add(section::Vec3{point.x, point.y, 0.0});
            const auto gap = [&](const section::Box3& model) { return gapBetween(box, model); };
            if (std::ranges::count_if(models, [&](const section::Box3& model) { return gap(model) < 0.0; }) < 2)
                path.model = static_cast<std::size_t>(std::ranges::min_element(models, {}, gap) - models.begin());
        }
    } // namespace

    std::vector<Layer> toolPaths(std::span<const section::Mesh> meshes, const SliceOptions& options, const section::Monitor& monitor)
    {
        Work work{options, slicesOf(meshes, options.layer, monitor.part(0.0, 0.3)), {}};
        monitor.report(0.3);
        if (options.supports)
            work.supports = supportsOf(work.slices, options, monitor.part(0.3, 0.5));
        monitor.report(0.5);
        std::vector<Layer>         layers(work.slices.size());
        std::vector<section::Box3> models(meshes.size());
        std::ranges::transform(meshes, models.begin(), [&](const section::Mesh& mesh) { return section::bounds(mesh, monitor.part(0.5, 0.5)); });
        monitor.forEach(layers.size(), [&](std::size_t i) {
            layers[i] = layerOf(work, i);
            for (ToolPath& path : layers[i].paths)
                findModel(path, models);
        });
        monitor.report(1.0);
        return layers;
    }
} // namespace geometry::slicing
