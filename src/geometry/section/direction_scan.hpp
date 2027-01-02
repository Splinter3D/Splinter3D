#pragma once

#include "geometry/occt/parallel_for.hpp"
#include "geometry/section/math.hpp"
#include "geometry/section/mesh.hpp"
#include "geometry/section/monitor.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

/**
 * @file direction_scan.hpp
 * @brief What the whole surface of a part gives in each of many directions:
 * over a hundred ways up, times millions of triangles.
 *
 * The one step of sectioning that is nothing but arithmetic, so the one a GPU
 * can take over: see Accelerator. Both do the same operations in the same
 * order on 32-bit floats (which every GPU has, integrated ones included; many
 * lack 64-bit ones), and add up integers. The result does not depend on how
 * the work was spread, nor on what did it. For that, the compiler must not fuse
 * operations: see cmake/5-Sources.cmake.
 */

namespace geometry::section
{
    /** @brief A part's surface, in single precision. */
    struct ScanSurface
    {
        occt::UninitializedVector<float>         points;         // x, y, z of each vertex, from the middle of the part
        occt::UninitializedVector<std::uint32_t> triangles;      // three vertices each; the insides of joint sockets are left out
        double                                   area     = 0.0; // mm2
        double                                   diagonal = 0.0; // of its bounding box, mm

        [[nodiscard]] static ScanSurface of(const Mesh& mesh, const Monitor& monitor = {});

        [[nodiscard]] std::size_t pointCount() const noexcept
        {
            return points.size() / 3;
        }

        [[nodiscard]] std::size_t triangleCount() const noexcept
        {
            return triangles.size() / 3;
        }
    };

    /** @brief A way up, and two directions along the bed. Unit vectors, square to each other. */
    struct ScanDirection
    {
        std::array<float, 3> up{};
        std::array<float, 3> u{};
        std::array<float, 3> v{};

        [[nodiscard]] static ScanDirection of(const Vec3& up) noexcept;
    };

    /** @brief What to count, and the units to count it in: powers of two, as fine as 64-bit totals allow. */
    struct ScanLimits
    {
        float steepness   = 0.5F; // a surface needs support if it faces down with (cosine of its angle to the vertical)2 over this
        float firstLayers = 0.9F; // three times the first layer's height: what is lower lies on the bed
        float areaUnits   = 1.0F; // per mm2
        float volumeUnits = 1.0F; // per mm3

        [[nodiscard]] static ScanLimits of(const ScanSurface& surface, double overhangAngle, double firstLayer);
    };

    /** @brief For one direction. Raw: see supportVolume() and the like. */
    struct ScanResult
    {
        // How far the part goes along up, u and v.
        std::array<float, 3> low{kFar, kFar, kFar};
        std::array<float, 3> high{-kFar, -kFar, -kFar};
        // Over the triangles that need support, seen from below.
        std::int64_t volume  = 0; // under those not on the bed, six times
        std::int64_t area    = 0; // of those, twice
        std::int64_t contact = 0; // of those lying on the bed, twice

        [[nodiscard]] bool operator==(const ScanResult&) const = default;

        [[nodiscard]] double extent(std::size_t axis) const noexcept
        {
            return std::max(static_cast<double>(high[axis]) - static_cast<double>(low[axis]), 0.0);
        }

      private:
        static constexpr float kFar = std::numeric_limits<float>::infinity();
    };

    /** @brief Something faster than the processor at scanning directions: a GPU. */
    class Accelerator
    {
      public:
        Accelerator()          = default;
        virtual ~Accelerator() = default;

        Accelerator(const Accelerator&)            = delete;
        Accelerator& operator=(const Accelerator&) = delete;
        Accelerator(Accelerator&&)                 = delete;
        Accelerator& operator=(Accelerator&&)      = delete;

        /**
         * @brief Fills one result per direction, as scanOnProcessor() would.
         * Called from several threads.
         *
         * @return False if it can't, or would not be faster: results are then
         * left to the processor, whatever is in them.
         */
        [[nodiscard]] virtual bool scan(const ScanSurface& surface, std::span<const ScanDirection> directions, const ScanLimits& limits,
                                        std::span<ScanResult> results) = 0;
    };

    /** @brief Scans on the monitor's accelerator if it has one that will, else on the processor. */
    [[nodiscard]] std::vector<ScanResult> scan(const ScanSurface& surface, std::span<const ScanDirection> directions, const ScanLimits& limits,
                                               const Monitor& monitor);

    /** @brief The same, always on the processor, on as many threads as the monitor gives. */
    [[nodiscard]] std::vector<ScanResult> scanOnProcessor(const ScanSurface& surface, std::span<const ScanDirection> directions, const ScanLimits& limits,
                                                          const Monitor& monitor = {});
} // namespace geometry::section
