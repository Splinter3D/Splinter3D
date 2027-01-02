#include "contact_shadow.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace rendering::lights
{
    using geometry::section::Box3;
    using geometry::section::Footprint;
    using geometry::section::Vec3;

    namespace
    {
        constexpr std::size_t           kSide = 112;                           // corners along the longest side
        constexpr std::array<double, 5> kLevels{0.012, 0.05, 0.14, 0.34, 0.8}; // of the size of what casts it: up to that high
        constexpr std::array<double, 5> kDark{0.55, 0.38, 0.32, 0.28, 0.22};   // taken from the light by each
        constexpr double                kMargin = 0.55;                        // of that size, around the shapes

        // The mean of `reach` values on each side, along lines of `count` values `step` apart.
        void blurLines(std::span<float> values, std::size_t lines, std::size_t count, std::size_t step, std::size_t next, int reach)
        {
            std::vector<float> line(count);
            const auto         size = static_cast<int>(count);
            for (std::size_t start = 0; start < lines; ++start)
            {
                const auto at  = [&](int i) -> float& { return values[start * next + static_cast<std::size_t>(i) * step]; };
                float      sum = 0.0F;
                for (int i = 0; i < std::min(reach, size); ++i)
                    sum += at(i);
                for (int i = 0; i < size; ++i)
                {
                    sum += i + reach < size ? at(i + reach) : 0.0F;
                    line[static_cast<std::size_t>(i)] = sum / static_cast<float>(2 * reach + 1);
                    sum -= i - reach >= 0 ? at(i - reach) : 0.0F;
                }
                for (int i = 0; i < size; ++i)
                    at(i) = line[static_cast<std::size_t>(i)];
            }
        }

        bool isCasting(const Standing& shape)
        {
            return shape.footprint != nullptr && !shape.footprint->box.empty();
        }

        // Where the corners of a shadow are: a grid over its area.
        class Grid
        {
          public:
            explicit Grid(ContactShadow& shadow)
                : shadow_(&shadow)
                , wide_(shadow.area.size())
                , cell_(std::max(wide_.x, wide_.y) / static_cast<double>(kSide - 1))
            {
                shadow.columns = std::max<std::size_t>(2, static_cast<std::size_t>(std::ceil(wide_.x / cell_)) + 1);
                shadow.rows    = std::max<std::size_t>(2, static_cast<std::size_t>(std::ceil(wide_.y / cell_)) + 1);
            }

            [[nodiscard]] double cell() const noexcept
            {
                return cell_;
            }

            [[nodiscard]] Vec3 at(std::size_t column, std::size_t row) const
            {
                return {shadow_->area.min.x + wide_.x * static_cast<double>(column) / static_cast<double>(shadow_->columns - 1),
                        shadow_->area.min.y + wide_.y * static_cast<double>(row) / static_cast<double>(shadow_->rows - 1), 0.0};
            }

            // The columns and the rows a box covers: the first ones, then those after the last.
            struct Range
            {
                std::size_t left;
                std::size_t right;
                std::size_t front;
                std::size_t back;
            };

            [[nodiscard]] Range under(const Box3& box) const
            {
                const auto before = [](double at, double from, double side, std::size_t count) {
                    return static_cast<std::size_t>(std::clamp(std::floor((at - from) / side * static_cast<double>(count - 1)), 0.0, static_cast<double>(count - 1)));
                };
                const Vec3& from = shadow_->area.min;
                return {before(box.min.x, from.x, wide_.x, shadow_->columns), std::min(shadow_->columns, before(box.max.x, from.x, wide_.x, shadow_->columns) + 2),
                        before(box.min.y, from.y, wide_.y, shadow_->rows), std::min(shadow_->rows, before(box.max.y, from.y, wide_.y, shadow_->rows) + 2)};
            }

          private:
            const ContactShadow* shadow_;
            Vec3                 wide_;
            double               cell_;
        };

        // How high the lowest thing over each corner is.
        std::vector<float> heightsOver(std::span<const Standing> shapes, const ContactShadow& shadow, const Grid& grid)
        {
            std::vector<float> heights(shadow.columns * shadow.rows, Footprint::kNothing);
            for (const Standing& shape : shapes)
            {
                if (!isCasting(shape))
                    continue;
                // Only where it is: there can be hundreds of parts.
                const auto [left, right, front, back] = grid.under({shape.footprint->box.min + shape.move, shape.footprint->box.max + shape.move});
                for (std::size_t row = front; row < back; ++row)
                    for (std::size_t column = left; column < right; ++column)
                    {
                        const Vec3 at     = grid.at(column, row) - shape.move;
                        float&     lowest = heights[row * shadow.columns + column];
                        lowest            = std::min(lowest, shape.footprint->at(at.x, at.y) + static_cast<float>(shape.move.z));
                    }
            }
            return heights;
        }

        // Light left: the higher something is, the wider and the fainter its
        // shadow. What stands on the ground goes up from there, and casts them all.
        std::vector<float> lightUnder(const std::vector<float>& heights, const ContactShadow& shadow, double scale, double cell)
        {
            std::vector<float> light(heights.size(), 1.0F);
            for (std::size_t level = 0; level < kLevels.size(); ++level)
            {
                const double       to = kLevels.at(level) * scale;
                std::vector<float> covered(heights.size());
                // Gradually around that height: what goes up or down has its shadow fade, not vanish.
                std::ranges::transform(heights, covered.begin(), [&](float at) { return static_cast<float>(std::clamp(2.5 - 2.0 * static_cast<double>(at) / to, 0.0, 1.0)); });
                const int reach = std::max(1, static_cast<int>(std::lround(0.42 * to / cell)));
                for (int pass = 0; pass < 2; ++pass)
                {
                    blurLines(covered, shadow.rows, shadow.columns, 1, shadow.columns, reach);
                    blurLines(covered, shadow.columns, shadow.rows, shadow.columns, 1, reach);
                }
                const auto dark = static_cast<float>(kDark.at(level));
                std::ranges::transform(light, covered, light.begin(), [dark](float left, float share) { return left * (1.0F - dark * share); });
            }
            return light;
        }
    } // namespace

    ContactShadow contactShadow(std::span<const Standing> shapes, const Box3& ground, const Box3& within)
    {
        Box3 around = within;
        for (const Standing& shape : shapes)
            if (isCasting(shape))
            {
                around.add(shape.footprint->box.min + shape.move);
                around.add(shape.footprint->box.max + shape.move);
            }
        ContactShadow shadow;
        if (around.empty())
            return shadow;
        const Vec3   size   = around.size();
        const double side   = std::max(size.x, size.y);
        const double scale  = std::max({std::min(side, 1.5 * size.z + 0.3 * side), 0.2 * side, 1e-6});
        const double margin = kMargin * scale;
        shadow.area.add(Vec3{around.min.x - margin, around.min.y - margin, 0.0});
        shadow.area.add(Vec3{around.max.x + margin, around.max.y + margin, 0.0});
        const Grid grid(shadow);
        const auto light = lightUnder(heightsOver(shapes, shadow, grid), shadow, scale, grid.cell());

        shadow.density.resize(light.size());
        for (std::size_t row = 0; row < shadow.rows; ++row)
            for (std::size_t column = 0; column < shadow.columns; ++column)
            {
                const Vec3        at       = grid.at(column, row);
                const bool        isOn     = ground.empty() || (at.x >= ground.min.x && at.x <= ground.max.x && at.y >= ground.min.y && at.y <= ground.max.y);
                const bool        isBorder = row == 0 || column == 0 || row + 1 == shadow.rows || column + 1 == shadow.columns;
                const std::size_t i        = row * shadow.columns + column;
                shadow.density[i]          = isOn && !isBorder ? static_cast<std::uint8_t>(std::lround((1.0F - light[i]) * 255.0F)) : std::uint8_t{0};
            }
        return shadow;
    }
} // namespace rendering::lights
