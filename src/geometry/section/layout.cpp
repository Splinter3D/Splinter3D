#include "geometry/section/layout.hpp"

#include "geometry/section/numbered.hpp"

#include <algorithm>
#include <numbers>

namespace geometry::section
{
    namespace
    {
        struct Row
        {
            std::size_t plate  = 0;
            double      bottom = 0.0;
            double      depth  = 0.0;
            double      used   = 0.0; // along the width
        };

        // Centres what each plate holds.
        void center(std::vector<PlatePosition>& positions, std::span<const Row> rows, std::span<const double> usedDepth)
        {
            for (std::size_t plate = 0; plate < usedDepth.size(); ++plate)
            {
                double used = 0.0;
                for (const auto& row : rows)
                    if (row.plate == plate)
                        used = std::max(used, row.used);
                for (auto& position : positions)
                    if (position.plate == plate)
                        position.center = position.center - Vec2{used, usedDepth[plate]} * 0.5;
            }
        }
    } // namespace

    std::vector<PlatePosition> arrangeOnPlates(std::span<const Vec2> sizes, const BuildVolume& volume, double gap)
    {
        // On a round bed, the square inscribed in it: rows need straight sides.
        const bool   round = volume.shape == BedShape::Round;
        const double width = round ? volume.width / std::numbers::sqrt2 : volume.width;
        const double depth = round ? volume.width / std::numbers::sqrt2 : volume.depth;

        std::vector<Row>    rows;
        std::vector<double> usedDepth; // per plate

        // Deepest first: each row is as deep as its first part.
        auto order = numbered<std::size_t>(sizes.size());
        std::ranges::stable_sort(order, [&](std::size_t a, std::size_t b) { return sizes[a].y > sizes[b].y; });

        std::vector<PlatePosition> positions(sizes.size());
        for (const auto part : order)
        {
            const Vec2& size = sizes[part];
            auto        row  = std::ranges::find_if(rows, [&](const Row& r) { return r.used + gap + size.x <= width && size.y <= r.depth; });
            if (row == rows.end())
            {
                auto plate = std::ranges::find_if(usedDepth, [&](double used) { return used + gap + size.y <= depth && size.x <= width; });
                if (plate == usedDepth.end())
                {
                    usedDepth.push_back(0.0);
                    plate = usedDepth.end() - 1;
                }
                const double bottom = *plate > 0.0 ? *plate + gap : 0.0;
                rows.push_back({static_cast<std::size_t>(plate - usedDepth.begin()), bottom, size.y, 0.0});
                *plate = bottom + size.y;
                row    = rows.end() - 1;
            }
            const double left = row->used > 0.0 ? row->used + gap : 0.0;
            positions[part]   = {row->plate, {left + size.x / 2.0, row->bottom + size.y / 2.0}};
            row->used         = left + size.x;
        }

        center(positions, rows, usedDepth);
        return positions;
    }
} // namespace geometry::section
