#include "footprint.hpp"

#include "geometry/section/stretch.hpp"

#include <Poly_Triangulation.hxx>
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace geometry::occt
{
    namespace
    {
        constexpr std::size_t kChunk     = std::size_t{1} << 16U; // triangles a thread takes at once
        constexpr std::size_t kMostParts = 64;                    // each has a grid of its own

        using section::Vec3;

        // Lowers the cells of a grid to what is over them.
        class Grid
        {
          public:
            Grid(const section::Footprint& like, std::vector<float>& lowest)
                : lowest_(&lowest)
                , columns_(like.columns)
                , rows_(like.rows)
                , low_(like.box.min)
                , perX_(static_cast<double>(like.columns) / std::max(like.box.size().x, 1e-9))
                , perY_(static_cast<double>(like.rows) / std::max(like.box.size().y, 1e-9))
            { }

            void add(const Vec3& point) const
            {
                const auto cell   = [](double at, std::size_t count) { return static_cast<std::size_t>(std::clamp(at, 0.0, static_cast<double>(count - 1))); };
                float&     lowest = (*lowest_)[cell((point.y - low_.y) * perY_, rows_) * columns_ + cell((point.x - low_.x) * perX_, columns_)];
                lowest            = std::min(lowest, static_cast<float>(point.z));
            }

            // Points all over a triangle, closer together than cells are.
            void add(const std::array<Vec3, 3>& corners) const
            {
                const auto   cells = [&](const Vec3& a, const Vec3& b) { return std::max(std::abs(a.x - b.x) * perX_, std::abs(a.y - b.y) * perY_); };
                const double reach = std::max({cells(corners[0], corners[1]), cells(corners[1], corners[2]), cells(corners[2], corners[0])});
                if (reach < 1.0)
                {
                    for (const Vec3& corner : corners)
                        add(corner);
                    return;
                }
                const int steps = static_cast<int>(std::ceil(reach * 1.5));
                for (int i = 0; i <= steps; ++i)
                    for (int j = 0; j <= steps - i; ++j)
                        add(corners[0] + (corners[1] - corners[0]) * (static_cast<double>(i) / steps) + (corners[2] - corners[0]) * (static_cast<double>(j) / steps));
            }

          private:
            std::vector<float>* lowest_;
            std::size_t         columns_;
            std::size_t         rows_;
            Vec3                low_;
            double              perX_;
            double              perY_;
        };
    } // namespace

    section::Footprint footprintOf(const Shape& shape, const section::Placement& placement, std::size_t cells, const ParallelFor& parallelFor)
    {
        section::Footprint print;
        print.box = section::boxAround(shape, placement, parallelFor);
        if (print.box.empty())
            return print;
        const auto mesh = shape.mesh();
        if (mesh.IsNull())
        {
            print.columns = 1;
            print.rows    = 1;
            print.lowest  = {static_cast<float>(print.box.min.z)};
            return print;
        }
        const Vec3   size  = print.box.size();
        const double side  = std::max({size.x, size.y, 1e-9});
        const auto   along = [&](double of) { return std::clamp<std::size_t>(static_cast<std::size_t>(std::lround(of / side * static_cast<double>(cells))), 1, cells); };
        print.columns      = along(size.x);
        print.rows         = along(size.y);

        const auto                      count = static_cast<std::size_t>(mesh->NbTriangles());
        const Split                     split{count, std::clamp<std::size_t>(count / kChunk, 1, kMostParts)};
        std::vector<std::vector<float>> parts(split.parts);
        runParallel(parallelFor, 0, split.parts, [&](std::size_t part) {
            parts[part].assign(print.columns * print.rows, section::Footprint::kNothing);
            const Grid grid(print, parts[part]);
            const auto at = [&](int node) {
                const gp_Pnt point = mesh->Node(node);
                return placement({point.X(), point.Y(), point.Z()});
            };
            for (std::size_t i = split.begin(part); i < split.begin(part + 1); ++i)
            {
                int a = 0;
                int b = 0;
                int c = 0;
                mesh->Triangle(static_cast<int>(i) + 1).Get(a, b, c);
                grid.add({at(a), at(b), at(c)});
            }
        });
        print.lowest = std::move(parts.front());
        for (std::size_t part = 1; part < parts.size(); ++part)
            std::ranges::transform(print.lowest, parts[part], print.lowest.begin(), [](float a, float b) { return std::min(a, b); });
        return print;
    }
} // namespace geometry::occt
