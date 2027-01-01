#include "infill_stiffness.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <iterator>

namespace geometry::slicing
{
    namespace
    {
        using section::LayeredStiffness;

        constexpr std::size_t kKnown = 6;

        using Row = std::array<LayeredStiffness, kKnown>;

        constexpr std::array<double, kKnown> kShares{0.0, 0.1, 0.2, 0.4, 0.7, 1.0};

        constexpr LayeredStiffness kSolid = LayeredStiffness::even(100.0, 0.35);

        // At these shares: with lines 0.45 mm wide, 0.2 mm high, and a Poisson's ratio of 0.35. Aside, across, between, up, slide, in percent.
        constexpr Row stiffnessAt(Pattern pattern)
        {
            switch (pattern)
            {
                case Pattern::Grid:
                    return {{{}, {3.67, 2.26, 2.07, 11.20, 1.88}, {7.61, 4.73, 4.32, 22.02, 3.81}, {16.75, 10.15, 9.41, 42.59, 7.86}, {35.85, 19.20, 19.27, 71.62, 14.54}, kSolid}};
                case Pattern::Triangles:
                    return {{{}, {4.20, 1.46, 1.98, 10.93, 1.81}, {8.91, 3.21, 4.24, 21.98, 3.76}, {19.06, 7.24, 9.21, 42.47, 7.70}, {37.21, 14.79, 18.20, 70.52, 13.88}, kSolid}};
                case Pattern::Cubic:
                    return {{{}, {5.32, 2.03, 2.40, 4.77, 2.11}, {11.23, 4.45, 5.24, 10.32, 4.35}, {23.64, 9.72, 11.08, 22.05, 8.60}, {45.50, 19.55, 21.34, 43.43, 15.02}, kSolid}};
                case Pattern::Honeycomb:
                    return {{{}, {2.33, 2.27, 1.61, 10.73, 1.70}, {4.93, 4.40, 3.26, 21.15, 3.51}, {11.88, 7.47, 6.77, 40.37, 7.27}, {25.59, 9.36, 12.23, 65.91, 12.93}, kSolid}};
                case Pattern::Gyroid:
                    return {{{}, {3.65, 2.05, 2.21, 5.10, 1.23}, {8.38, 4.41, 4.71, 10.89, 2.82}, {18.13, 8.47, 9.45, 23.68, 6.59}, {35.43, 14.61, 16.73, 44.87, 12.72}, kSolid}};
                case Pattern::Concentric: // as side by side, with nothing across
                    return {{{}, {2.14, 0.71, 1.00, 10.70, 0.93}, {4.28, 1.43, 1.99, 21.40, 1.85}, {8.55, 2.85, 3.99, 42.79, 3.70}, {15.09, 5.03, 7.04, 75.52, 6.54}, kSolid}};
                case Pattern::Lines: // which only touch those under them where they cross
                default:
                    return {{{}, {3.37, 2.02, 0.22, 1.13, 0.01}, {7.46, 4.22, 0.96, 4.59, 0.14}, {19.30, 8.82, 4.63, 19.26, 1.78}, {55.09, 22.00, 22.89, 72.42, 16.19}, kSolid}};
            }
        }

        LayeredStiffness mixed(const LayeredStiffness& a, const LayeredStiffness& b, double way)
        {
            const auto at = [way](double first, double second) { return std::lerp(first, second, way) / 100.0; };
            return {.aside = at(a.aside, b.aside), .across = at(a.across, b.across), .between = at(a.between, b.between), .up = at(a.up, b.up), .slide = at(a.slide, b.slide)};
        }
    } // namespace

    LayeredStiffness stiffnessOf(Pattern pattern, double share)
    {
        const Row    known = stiffnessAt(pattern);
        const double at    = std::clamp(share, 0.0, 1.0);
        const auto   next  = static_cast<std::size_t>(std::max<std::ptrdiff_t>(std::ranges::lower_bound(kShares, at) - kShares.begin(), 1));
        return mixed(known.at(next - 1), known.at(next), (at - kShares.at(next - 1)) / (kShares.at(next) - kShares.at(next - 1)));
    }
} // namespace geometry::slicing
