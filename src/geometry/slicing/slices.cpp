#include "slices.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numeric>
#include <utility>

namespace geometry::slicing
{
    namespace
    {
        using Clipper2Lib::Path64;
        using Clipper2Lib::Point64;

        // Where a triangle is cut: from an edge to another, what is solid on its left.
        // Triangles that share an edge are cut at the same point of it.
        struct Segment
        {
            std::uint64_t from = 0;
            std::uint64_t to   = 0;
            Point64       start;
            Point64       end;
        };

        std::uint64_t edgeOf(std::uint32_t a, std::uint32_t b)
        {
            return (static_cast<std::uint64_t>(std::min(a, b)) << 32U) | std::max(a, b);
        }

        Point64 crossing(const section::Mesh& mesh, std::uint32_t a, std::uint32_t b, double z)
        {
            const auto&  low   = mesh.vertices[std::min(a, b)]; // always from the same end, to round the same
            const auto&  high  = mesh.vertices[std::max(a, b)];
            const double share = (z - low.z) / (high.z - low.z);
            return toUnits({low.x + (high.x - low.x) * share, low.y + (high.y - low.y) * share});
        }

        // The triangles each layer goes through, one layer after the other.
        struct Crossed
        {
            std::vector<std::size_t>   first; // of each layer, and the end
            std::vector<std::uint32_t> triangles;
        };

        // The layers a triangle is cut by: those whose middle is in (lowest, highest].
        std::pair<std::size_t, std::size_t> layersOf(const section::Mesh& mesh, const section::Triangle& triangle, double layer, std::size_t count)
        {
            const auto corners           = mesh.corners(triangle);
            const auto [lowest, highest] = std::minmax({corners[0].z, corners[1].z, corners[2].z});
            const auto after             = [&](double z) { return static_cast<std::size_t>(std::clamp(std::floor(z / layer - 0.5) + 1.0, 0.0, static_cast<double>(count))); };
            return {after(lowest), after(highest)};
        }

        Crossed crossedBy(const section::Mesh& mesh, double layer, std::size_t count)
        {
            Crossed crossed;
            crossed.first.assign(count + 1, 0);
            for (const auto& triangle : mesh.triangles)
                for (auto [i, end] = layersOf(mesh, triangle, layer, count); i < end; ++i)
                    ++crossed.first[i + 1];
            std::partial_sum(crossed.first.begin(), crossed.first.end(), crossed.first.begin());
            crossed.triangles.resize(crossed.first.back());
            auto next = crossed.first;
            for (std::size_t t = 0; t < mesh.triangles.size(); ++t)
                for (auto [i, end] = layersOf(mesh, mesh.triangles[t], layer, count); i < end; ++i)
                    crossed.triangles[next[i]++] = static_cast<std::uint32_t>(t);
            return crossed;
        }

        std::vector<Segment> segmentsAt(const section::Mesh& mesh, std::span<const std::uint32_t> triangles, double z)
        {
            std::vector<Segment> segments;
            segments.reserve(triangles.size());
            for (const auto t : triangles)
            {
                const auto&               v = mesh.triangles[t].v;
                const std::array<bool, 3> isAbove{mesh.vertices[v[0]].z > z, mesh.vertices[v[1]].z > z, mesh.vertices[v[2]].z > z};
                if (isAbove[0] == isAbove[1] && isAbove[1] == isAbove[2])
                    continue; // as rounding has it
                const std::size_t odd  = section::oddOne(isAbove);
                const auto        tip  = v[odd];
                const auto        next = v[(odd + 1) % 3];
                const auto        last = v[(odd + 2) % 3];
                Segment           segment{edgeOf(tip, next), edgeOf(last, tip), crossing(mesh, tip, next, z), crossing(mesh, last, tip, z)};
                if (!isAbove[odd])
                {
                    std::swap(segment.from, segment.to);
                    std::swap(segment.start, segment.end);
                }
                segments.push_back(segment);
            }
            return segments;
        }

        double distance(const Point64& a, const Point64& b)
        {
            return std::hypot(static_cast<double>(a.x - b.x), static_cast<double>(a.y - b.y));
        }

        // Makes outlines of lines with gaps between them: each goes on with the nearest start, its own included.
        void closeGaps(std::vector<Path64> lines, Region& outlines)
        {
            while (!lines.empty())
            {
                Path64 line = std::move(lines.back());
                lines.pop_back();
                while (true)
                {
                    const auto nearest = std::ranges::min_element(lines, {}, [&](const Path64& other) { return distance(line.back(), other.front()); });
                    if (nearest == lines.end() || distance(line.back(), nearest->front()) >= distance(line.back(), line.front()))
                        break;
                    line.insert(line.end(), nearest->begin(), nearest->end());
                    std::swap(*nearest, lines.back());
                    lines.pop_back();
                }
                if (line.size() > 2)
                    outlines.push_back(std::move(line));
            }
        }

        // Puts segments end to end.
        void addOutlines(std::vector<Segment> segments, Region& outlines)
        {
            std::ranges::sort(segments, {}, &Segment::from);
            std::vector<bool>   isUsed(segments.size(), false);
            std::vector<Path64> open;
            for (std::size_t first = 0; first < segments.size(); ++first)
            {
                if (isUsed[first])
                    continue;
                Path64      line{segments[first].start};
                std::size_t at = first;
                while (true)
                {
                    isUsed[at] = true;
                    line.push_back(segments[at].end);
                    auto next = static_cast<std::size_t>(std::ranges::lower_bound(segments, segments[at].to, {}, &Segment::from) - segments.begin());
                    while (next < segments.size() && segments[next].from == segments[at].to && isUsed[next])
                        ++next;
                    if (next == segments.size() || segments[next].from != segments[at].to)
                        break;
                    at = next;
                }
                if (segments[at].to == segments[first].from)
                    outlines.push_back(std::move(line));
                else
                    open.push_back(std::move(line));
            }
            closeGaps(std::move(open), outlines);
        }
    } // namespace

    std::vector<Region> slicesOf(std::span<const section::Mesh> meshes, double layer, const section::Monitor& monitor)
    {
        constexpr double     kDetail = 0.005; // mm: finer than a printer moves
        const double         top     = std::accumulate(meshes.begin(), meshes.end(), 0.0, [&](double most, const section::Mesh& mesh) { return std::max(most, section::bounds(mesh, monitor).max.z); });
        const auto           count   = static_cast<std::size_t>(std::max(std::floor(top / layer + 0.5), 1.0));
        std::vector<Crossed> crossed(meshes.size());
        monitor.forEach(meshes.size(), [&](std::size_t i) { crossed[i] = crossedBy(meshes[i], layer, count); });

        std::vector<Region> slices(count);
        monitor.forEach(count, [&](std::size_t i) {
            Region outlines;
            for (std::size_t m = 0; m < meshes.size(); ++m)
            {
                const auto own = std::span(crossed[m].triangles).subspan(crossed[m].first[i], crossed[m].first[i + 1] - crossed[m].first[i]);
                addOutlines(segmentsAt(meshes[m], own, (static_cast<double>(i) + 0.5) * layer), outlines);
            }
            slices[i] = Clipper2Lib::SimplifyPaths(Clipper2Lib::Union(outlines, Clipper2Lib::FillRule::NonZero), kDetail * kUnits);
        });
        return slices;
    }
} // namespace geometry::slicing
