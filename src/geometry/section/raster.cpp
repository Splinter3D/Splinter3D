#include "geometry/section/raster.hpp"

#include "geometry/section/parallel.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <span>
#include <utility>

namespace geometry::section
{
    namespace
    {
        constexpr double kInfinity = std::numeric_limits<double>::infinity();

        // One row or column of the distance transform: squared distances (in
        // cells) to the nearest marked cell, given those along the other axis.
        class LineTransform
        {
          public:
            explicit LineTransform(std::size_t size)
                : squared_(size)
                , vertices_(size)
                , bounds_(size + 1)
            { }

            // get(i) reads a value, set(i, v) writes it back.
            template <typename Get, typename Set>
            void run(std::size_t size, const Get& get, const Set& set)
            {
                std::size_t parabolas = 0;
                for (std::size_t i = 0; i < size; ++i)
                {
                    squared_[i] = get(i);
                    if (squared_[i] == kInfinity)
                        continue;
                    const auto x     = static_cast<double>(i);
                    double     start = -kInfinity;
                    while (parabolas > 0)
                    {
                        const auto v = static_cast<double>(vertices_[parabolas - 1]);
                        start        = (squared_[i] + x * x - squared_[vertices_[parabolas - 1]] - v * v) / (2.0 * (x - v));
                        if (start > bounds_[parabolas - 1])
                            break;
                        --parabolas;
                        start = -kInfinity;
                    }
                    vertices_[parabolas] = i;
                    bounds_[parabolas]   = start;
                    ++parabolas;
                }
                if (parabolas == 0)
                    return;
                std::size_t p = 0;
                for (std::size_t i = 0; i < size; ++i)
                {
                    const auto x = static_cast<double>(i);
                    while (p + 1 < parabolas && bounds_[p + 1] < x)
                        ++p;
                    const double d = x - static_cast<double>(vertices_[p]);
                    set(i, d * d + squared_[vertices_[p]]);
                }
            }

          private:
            std::vector<double>      squared_;
            std::vector<std::size_t> vertices_;
            std::vector<double>      bounds_;
        };

        // A rectangle of cells, its ends included.
        struct Cells
        {
            std::int32_t firstColumn = 0;
            std::int32_t lastColumn  = 0;
            std::int32_t firstRow    = 0;
            std::int32_t lastRow     = 0;
        };

        // Those around a polygon; none if it is beside the grid.
        std::optional<Cells> cellsAround(const Grid& grid, std::span<const Vec2> polygon)
        {
            if (polygon.empty())
                return std::nullopt;
            Vec2 min = polygon.front();
            Vec2 max = polygon.front();
            for (const auto& p : polygon)
            {
                min = {std::min(min.x, p.x), std::min(min.y, p.y)};
                max = {std::max(max.x, p.x), std::max(max.y, p.y)};
            }
            if (max.x < grid.origin.x || max.y < grid.origin.y || min.x > grid.origin.x + grid.cell * static_cast<double>(grid.width) ||
                min.y > grid.origin.y + grid.cell * static_cast<double>(grid.height))
                return std::nullopt;
            return Cells{grid.column(min.x), grid.column(max.x), grid.row(min.y), grid.row(max.y)};
        }

        void markAll(const Grid& grid, const Cells& cells, Marks& marks)
        {
            for (std::int32_t y = cells.firstRow; y <= cells.lastRow; ++y)
                for (std::int32_t x = cells.firstColumn; x <= cells.lastColumn; ++x)
                    marks[grid.index(x, y)] = 1;
        }

        bool isMarked(const Grid& grid, const Cells& cells, const Marks& marks)
        {
            bool all = true;
            for (std::int32_t y = cells.firstRow; y <= cells.lastRow; ++y)
                for (std::int32_t x = cells.firstColumn; x <= cells.lastColumn; ++x)
                    all = all && marks[grid.index(x, y)] != 0;
            return all;
        }

        struct Edge
        {
            Vec2   a; // the lower end
            Vec2   b;
            double slope = 0.0;

            static Edge between(const Vec2& p, const Vec2& q)
            {
                const bool up = p.y <= q.y;
                return {up ? p : q, up ? q : p, p.y != q.y ? (q.x - p.x) / (q.y - p.y) : 0.0};
            }
        };

        // What a convex polygon covers between two heights: from the left to the right of its edges there.
        std::pair<double, double> extentOf(std::span<const Edge> edges, double bottom, double top)
        {
            double left  = kInfinity;
            double right = -kInfinity;
            for (const Edge& edge : edges)
            {
                if (edge.b.y < bottom || edge.a.y > top)
                    continue;
                const double x0 = edge.a.y < bottom ? edge.a.x + (bottom - edge.a.y) * edge.slope : edge.a.x;
                const double x1 = edge.b.y > top ? edge.a.x + (top - edge.a.y) * edge.slope : edge.b.x;
                left            = std::min({left, x0, x1});
                right           = std::max({right, x0, x1});
            }
            return {left, right};
        }

        // Marks what is inside an outline in a row, which the outline crosses there, each time that way.
        void markRow(const Grid& grid, std::int32_t y, std::vector<std::pair<double, int>>& crossings, Marks& marks)
        {
            std::ranges::sort(crossings);
            int         winding = 0;
            std::size_t next    = 0;
            for (std::int32_t x = 0; x < grid.width && next <= crossings.size(); ++x)
            {
                const double middle = grid.center(x, y).x;
                while (next < crossings.size() && crossings[next].first <= middle)
                    winding += crossings[next++].second;
                if (winding != 0)
                    marks[grid.index(x, y)] = 1;
            }
        }
    } // namespace

    Grid Grid::covering(const Vec2& min, const Vec2& max, double cell, std::int32_t maxSide)
    {
        const double extent = std::max(max.x - min.x, max.y - min.y);
        Grid         grid;
        grid.cell   = std::max(cell, extent / static_cast<double>(std::max(maxSide - 3, 1)));
        grid.origin = {min.x - 1.5 * grid.cell, min.y - 1.5 * grid.cell};
        grid.width  = static_cast<std::int32_t>(std::floor((max.x - grid.origin.x) / grid.cell)) + 2;
        grid.height = static_cast<std::int32_t>(std::floor((max.y - grid.origin.y) / grid.cell)) + 2;
        return grid;
    }

    std::int32_t Grid::column(double x) const noexcept
    {
        return static_cast<std::int32_t>(std::clamp((x - origin.x) / cell, 0.0, static_cast<double>(width - 1))); // rounds down, never being negative
    }

    std::int32_t Grid::row(double y) const noexcept
    {
        return static_cast<std::int32_t>(std::clamp((y - origin.y) / cell, 0.0, static_cast<double>(height - 1)));
    }

    void markConvex(const Grid& grid, std::span<const Vec2> polygon, Marks& marks)
    {
        const auto cells = cellsAround(grid, polygon);
        if (!cells)
            return;
        if (cells->firstRow == cells->lastRow || cells->firstColumn == cells->lastColumn)
        {
            markAll(grid, *cells, marks);
            return;
        }
        // Most triangles are small, and part of a wall seen from above: what they cover often is marked already.
        if (cells->lastRow - cells->firstRow <= 2 && cells->lastColumn - cells->firstColumn <= 2 && isMarked(grid, *cells, marks))
            return;

        std::array<Edge, 8>   few{};
        std::vector<Edge>     many(polygon.size() > few.size() ? polygon.size() : 0);
        const std::span<Edge> edges = many.empty() ? std::span<Edge>(few).first(polygon.size()) : std::span<Edge>(many);
        for (std::size_t i = 0; i < edges.size(); ++i)
            edges[i] = Edge::between(polygon[i], polygon[i + 1 < polygon.size() ? i + 1 : 0]);
        for (std::int32_t y = cells->firstRow; y <= cells->lastRow; ++y)
        {
            const double bottom      = grid.origin.y + static_cast<double>(y) * grid.cell;
            const auto [left, right] = extentOf(edges, bottom, bottom + grid.cell);
            if (left > right)
                continue;
            const std::int32_t end = grid.column(right);
            for (std::int32_t x = grid.column(left); x <= end; ++x)
                marks[grid.index(x, y)] = 1;
        }
    }

    void markInside(const Grid& grid, std::span<const OutlineEdge> outline, Marks& marks)
    {
        // Where the outline crosses the middle of each row, and which way.
        std::vector<std::vector<std::pair<double, int>>> crossings(static_cast<std::size_t>(grid.height));
        for (const auto& edge : outline)
        {
            const bool  up = edge.from.y < edge.to.y;
            const Vec2& a  = up ? edge.from : edge.to;
            const Vec2& b  = up ? edge.to : edge.from;
            // Rows whose middle is in [a.y, b.y).
            const auto first = static_cast<std::int32_t>(std::ceil(std::max((a.y - grid.origin.y) / grid.cell - 0.5, 0.0)));
            for (std::int32_t y = first; y < grid.height; ++y)
            {
                const double middle = grid.center(0, y).y;
                if (middle < a.y)
                    continue;
                if (middle >= b.y)
                    break;
                crossings[static_cast<std::size_t>(y)].emplace_back(a.x + (middle - a.y) * (b.x - a.x) / (b.y - a.y), up ? 1 : -1);
            }
        }
        for (std::int32_t y = 0; y < grid.height; ++y)
            markRow(grid, y, crossings[static_cast<std::size_t>(y)], marks);
    }

    std::vector<float> distanceToMarks(const Grid& grid, const Marks& marks, const Monitor& monitor)
    {
        const auto         width  = static_cast<std::size_t>(grid.width);
        const auto         height = static_cast<std::size_t>(grid.height);
        std::vector<float> result(grid.count());

        // Strips of columns, then of rows, small enough for one thread each; one strip on a small grid.
        const std::size_t strips = Blocks(grid.count()).size();
        const auto        across = [&](std::size_t length, const std::function<void(std::size_t, std::size_t)>& body) {
            const occt::Split split{length, std::min(strips, std::max<std::size_t>(length, 1))};
            monitor.forEach(split.parts, [&](std::size_t strip) { body(split.begin(strip), split.begin(strip + 1)); });
        };

        // Along columns, the distance to the nearest mark is a mere count.
        std::vector<double> squared(grid.count());
        across(width, [&](std::size_t left, std::size_t right) {
            std::vector<double> since(right - left, kInfinity);
            for (std::size_t y = 0; y < height; ++y)
                for (std::size_t x = left; x < right; ++x)
                {
                    since[x - left]        = marks[y * width + x] != 0 ? 0.0 : since[x - left] + 1.0;
                    squared[y * width + x] = since[x - left];
                }
            std::ranges::fill(since, kInfinity);
            for (std::size_t y = height; y-- > 0;)
                for (std::size_t x = left; x < right; ++x)
                {
                    since[x - left]        = marks[y * width + x] != 0 ? 0.0 : since[x - left] + 1.0;
                    const double d         = std::min(squared[y * width + x], since[x - left]);
                    squared[y * width + x] = d * d;
                }
        });

        const double halfDiagonal = grid.cell * std::sqrt(0.5);
        across(height, [&](std::size_t bottom, std::size_t top) {
            LineTransform line(width);
            for (std::size_t y = bottom; y < top; ++y)
            {
                double* row = squared.data() + y * width;
                line.run(width, [row](std::size_t x) { return row[x]; }, [row](std::size_t x, double v) { row[x] = v; });
                for (std::size_t x = 0; x < width; ++x)
                    result[y * width + x] = static_cast<float>(std::max(0.0, std::sqrt(row[x]) * grid.cell - halfDiagonal));
            }
        });
        return result;
    }

    std::int32_t labelGroups(const Grid& grid, const Marks& cells, std::vector<std::int32_t>& labels)
    {
        labels.assign(grid.count(), 0);
        std::int32_t             groups = 0;
        std::vector<std::size_t> pending;
        const auto               width = static_cast<std::size_t>(grid.width);
        for (std::size_t start = 0; start < cells.size(); ++start)
        {
            if (cells[start] == 0 || labels[start] != 0)
                continue;
            ++groups;
            labels[start] = groups;
            pending.push_back(start);
            const auto visit = [&](std::size_t i) {
                if (cells[i] != 0 && labels[i] == 0)
                {
                    labels[i] = groups;
                    pending.push_back(i);
                }
            };
            while (!pending.empty())
            {
                const std::size_t i = pending.back();
                pending.pop_back();
                if (i % width > 0)
                    visit(i - 1);
                if (i % width + 1 < width)
                    visit(i + 1);
                if (i >= width)
                    visit(i - width);
                if (i + width < cells.size())
                    visit(i + width);
            }
        }
        return groups;
    }

    double Slice::area() const noexcept
    {
        double sum = 0.0;
        for (std::size_t i = 1; i + 1 < size; ++i)
            sum += cross(points[i] - points[0], points[i + 1] - points[0]);
        return std::abs(sum) * 0.5;
    }

    Slice sliceTriangle(const std::array<Vec2, 3>& flat, const std::array<double, 3>& heights, double low, double high)
    {
        struct Corner
        {
            Vec2   p;
            double z = 0.0;
        };

        std::array<Corner, 7> current{};
        std::size_t           size = 3;
        for (std::size_t i = 0; i < 3; ++i)
            current[i] = {flat[i], heights[i]};

        // Cuts away what is on the wrong side of a height.
        const auto clip = [&](double limit, bool keepAbove) {
            std::array<Corner, 7> kept{};
            std::size_t           count  = 0;
            const auto            inside = [&](const Corner& c) {
                return keepAbove ? c.z >= limit : c.z <= limit;
            };
            for (std::size_t i = 0; i < size; ++i)
            {
                const Corner& a = current[i];
                const Corner& b = current[(i + 1) % size];
                if (inside(a))
                    kept[count++] = a;
                if (inside(a) != inside(b))
                    kept[count++] = {a.p + (b.p - a.p) * ((limit - a.z) / (b.z - a.z)), limit};
            }
            current = kept;
            size    = count;
        };
        clip(low, true);
        clip(high, false);

        Slice slice;
        slice.size = size;
        for (std::size_t i = 0; i < size; ++i)
            slice.points[i] = current[i].p;
        return slice;
    }
} // namespace geometry::section
