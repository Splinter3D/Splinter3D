#include "geometry/section/direction_scan.hpp"

#include "geometry/section/parallel.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace geometry::section
{
    namespace
    {
        // Handled at once: few enough to stay in a core's own cache while every direction goes over them.
        constexpr std::size_t kBatch = 1024;

        using Column = std::array<float, kBatch>; // one number per item, side by side: the compiler does several at once

        struct PointBatch
        {
            std::array<Column, 3> at{};
            std::size_t           size = 0;
        };

        struct TriangleBatch
        {
            std::array<Column, 3> normal{}; // twice the area long
            std::array<Column, 3> center{}; // three times it
            Column                steep{};  // the least (normal along the direction)2 that needs support
            std::size_t           size = 0;
        };

        void load(const ScanSurface& surface, std::size_t first, std::size_t last, PointBatch& batch)
        {
            batch.size = last - first;
            for (std::size_t i = 0; i < batch.size; ++i)
                for (std::size_t axis = 0; axis < 3; ++axis)
                    batch.at[axis][i] = surface.points[(first + i) * 3 + axis];
        }

        // Written as in the GPU's program, operation for operation (see the note at the top of the header).
        void load(const ScanSurface& surface, std::size_t first, std::size_t last, float steepness, TriangleBatch& batch)
        {
            batch.size = last - first;
            for (std::size_t i = 0; i < batch.size; ++i)
            {
                const std::uint32_t* const corner = surface.triangles.data() + (first + i) * 3;
                const float* const         a      = surface.points.data() + std::size_t{corner[0]} * 3;
                const float* const         b      = surface.points.data() + std::size_t{corner[1]} * 3;
                const float* const         c      = surface.points.data() + std::size_t{corner[2]} * 3;
                const std::array<float, 3> p{b[0] - a[0], b[1] - a[1], b[2] - a[2]};
                const std::array<float, 3> q{c[0] - a[0], c[1] - a[1], c[2] - a[2]};
                const float                x = p[1] * q[2] - p[2] * q[1];
                const float                y = p[2] * q[0] - p[0] * q[2];
                const float                z = p[0] * q[1] - p[1] * q[0];
                batch.normal[0][i]           = x;
                batch.normal[1][i]           = y;
                batch.normal[2][i]           = z;
                batch.steep[i]               = steepness * (x * x + y * y + z * z);
                for (std::size_t axis = 0; axis < 3; ++axis)
                    batch.center[axis][i] = a[axis] + b[axis] + c[axis];
            }
        }

        void along(const std::array<Column, 3>& items, std::size_t size, const std::array<float, 3>& direction, Column& result)
        {
            const float x = direction[0];
            const float y = direction[1];
            const float z = direction[2];
            for (std::size_t i = 0; i < size; ++i)
                result[i] = items[0][i] * x + items[1][i] * y + items[2][i] * z;
        }

        void widen(const Column& values, std::size_t size, float& low, float& high)
        {
            // Several running extremes, side by side for the same reason.
            constexpr std::size_t     kLanes = 8;
            std::array<float, kLanes> lows{};
            std::array<float, kLanes> highs{};
            lows.fill(low);
            highs.fill(high);
            std::size_t i = 0;
            for (; i + kLanes <= size; i += kLanes)
                for (std::size_t lane = 0; lane < kLanes; ++lane)
                {
                    const float value = values[i + lane];
                    lows[lane]        = value < lows[lane] ? value : lows[lane];
                    highs[lane]       = value > highs[lane] ? value : highs[lane];
                }
            for (; i < size; ++i)
            {
                lows[0]  = std::min(lows[0], values[i]);
                highs[0] = std::max(highs[0], values[i]);
            }
            low  = *std::ranges::min_element(lows);
            high = *std::ranges::max_element(highs);
        }

        void count(const TriangleBatch& batch, const ScanDirection& direction, const ScanLimits& limits, ScanResult& result)
        {
            Column facing;
            Column height;
            along(batch.normal, batch.size, direction.up, facing);
            along(batch.center, batch.size, direction.up, height);
            const float bed = 3.0F * result.low[0];
            for (std::size_t i = 0; i < batch.size; ++i)
            {
                const bool needsSupport = facing[i] < 0.0F && facing[i] * facing[i] > batch.steep[i];
                if (!needsSupport)
                    continue;
                const float down = -facing[i];
                const float over = height[i] - bed;
                const auto  area = static_cast<std::int64_t>(down * limits.areaUnits);
                if (over <= limits.firstLayers)
                    result.contact += area;
                else
                {
                    result.area += area;
                    result.volume += static_cast<std::int64_t>(down * over * limits.volumeUnits);
                }
            }
        }

        std::array<float, 3> toFloats(const Vec3& p) noexcept
        {
            return {static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z)};
        }

        // The largest power of two that keeps a total under 2^62.
        float unitsFor(double total)
        {
            return static_cast<float>(std::exp2(std::clamp(std::floor(62.0 - std::log2(std::max(total, 1e-30))), -100.0, 100.0)));
        }
    } // namespace

    ScanSurface ScanSurface::of(const Mesh& mesh, const Monitor& monitor)
    {
        const Box3  box    = bounds(mesh, monitor);
        const Vec3  middle = box.center();
        ScanSurface surface;
        surface.diagonal = length(box.size());
        surface.points.resize(mesh.vertices.size() * 3);
        forEachItem(monitor, mesh.vertices.size(), [&](std::size_t i) {
            const auto p = toFloats(mesh.vertices[i] - middle);
            std::ranges::copy(p, surface.points.begin() + static_cast<std::ptrdiff_t>(i * 3));
        });
        distribute(
            monitor, mesh.triangles.size(), 1, [&](std::size_t i) { return mesh.triangles[i].cut == kSocketSurface ? kNoGroup : 0U; },
            [&](std::size_t /*group*/, std::size_t count) { surface.triangles.resize(count * 3); },
            [&](std::size_t i, std::uint32_t /*group*/, std::uint32_t at) {
                std::ranges::copy(mesh.triangles[i].v, surface.triangles.begin() + static_cast<std::ptrdiff_t>(at) * 3);
            });
        surface.area = gather(
            monitor, mesh.triangles.size(), 0.0,
            [&](double& sum, std::size_t i) {
                const auto c = mesh.corners(mesh.triangles[i]);
                sum += 0.5 * length(cross(c[1] - c[0], c[2] - c[0]));
            },
            [](double& sum, double more) { sum += more; });
        return surface;
    }

    ScanDirection ScanDirection::of(const Vec3& up) noexcept
    {
        const Basis basis = Basis::around(up);
        return {toFloats(basis.n), toFloats(basis.u), toFloats(basis.v)};
    }

    ScanLimits ScanLimits::of(const ScanSurface& surface, double overhangAngle, double firstLayer)
    {
        const double cosine = std::cos(overhangAngle * std::numbers::pi / 180.0);
        // Room for rounding, and for triangles counted twice and heights three times.
        const double area = 2.0 * surface.area * 1.01;
        return {static_cast<float>(cosine * cosine), static_cast<float>(3.0 * firstLayer), unitsFor(area), unitsFor(area * 3.0 * surface.diagonal * 1.01)};
    }

    std::vector<ScanResult> scan(const ScanSurface& surface, std::span<const ScanDirection> directions, const ScanLimits& limits, const Monitor& monitor)
    {
        if (monitor.accelerator != nullptr)
        {
            std::vector<ScanResult> results(directions.size());
            if (monitor.accelerator->scan(surface, directions, limits, results))
                return results;
        }
        return scanOnProcessor(surface, directions, limits, monitor);
    }

    std::vector<ScanResult> scanOnProcessor(const ScanSurface& surface, std::span<const ScanDirection> directions, const ScanLimits& limits,
                                            const Monitor& monitor)
    {
        // Each block goes over its items batch by batch, on results of its own.
        const auto over = [&](std::size_t count, std::vector<ScanResult>& results, const auto& body, const auto& join) {
            const Blocks                         blocks(count);
            std::vector<std::vector<ScanResult>> found(blocks.size());
            monitor.forEach(blocks.size(), [&](std::size_t block) {
                std::vector<ScanResult> own = results;
                const std::size_t       end = blocks.end(block);
                for (std::size_t first = blocks.begin(block); first < end; first += kBatch)
                    body(first, std::min(first + kBatch, end), own);
                found[block] = std::move(own);
            });
            for (const auto& block : found)
                for (std::size_t d = 0; d < results.size(); ++d)
                    join(results[d], block[d]);
        };

        std::vector<ScanResult> results(directions.size());
        over(
            surface.pointCount(), results,
            [&](std::size_t first, std::size_t last, std::vector<ScanResult>& own) {
                PointBatch batch;
                Column     position;
                load(surface, first, last, batch);
                for (std::size_t d = 0; d < directions.size(); ++d)
                {
                    const std::array<const std::array<float, 3>*, 3> axes{&directions[d].up, &directions[d].u, &directions[d].v};
                    for (std::size_t axis = 0; axis < 3; ++axis)
                    {
                        along(batch.at, batch.size, *axes[axis], position);
                        widen(position, batch.size, own[d].low[axis], own[d].high[axis]);
                    }
                }
            },
            [](ScanResult& all, const ScanResult& more) {
                for (std::size_t axis = 0; axis < 3; ++axis)
                {
                    all.low[axis]  = std::min(all.low[axis], more.low[axis]);
                    all.high[axis] = std::max(all.high[axis], more.high[axis]);
                }
            });
        // The totals are 0 so far: each block starts from there, with the extents now known.
        over(
            surface.triangleCount(), results,
            [&](std::size_t first, std::size_t last, std::vector<ScanResult>& own) {
                TriangleBatch batch;
                load(surface, first, last, limits.steepness, batch);
                for (std::size_t d = 0; d < directions.size(); ++d)
                    count(batch, directions[d], limits, own[d]);
            },
            [](ScanResult& all, const ScanResult& more) {
                all.volume += more.volume;
                all.area += more.area;
                all.contact += more.contact;
            });
        return results;
    }
} // namespace geometry::section
