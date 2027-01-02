#include "region.hpp"

#include <cmath>

namespace geometry::slicing
{
    namespace
    {
        using namespace Clipper2Lib;

        Region cut(const Region& lines, const Region& region, ClipType type)
        {
            Clipper64 clipper;
            clipper.AddOpenSubject(lines);
            clipper.AddClip(region);
            Region closed;
            Region open;
            clipper.Execute(type, FillRule::NonZero, closed, open);
            return open;
        }

        void addPieces(const PolyPath64& node, std::vector<Region>& pieces)
        {
            // Outlines and holes take turns, from the outside in: a stack, as they may be nested deep.
            std::vector<const PolyPath64*> waiting{&node};
            while (!waiting.empty())
            {
                const PolyPath64& around = *waiting.back();
                waiting.pop_back();
                for (const auto& outline : around)
                {
                    Region piece{outline->Polygon()};
                    for (const auto& hole : *outline)
                    {
                        piece.push_back(hole->Polygon());
                        waiting.push_back(hole.get());
                    }
                    pieces.push_back(std::move(piece));
                }
            }
        }
    } // namespace

    Point64 toUnits(const section::Vec2& point)
    {
        return {std::llround(point.x * kUnits), std::llround(point.y * kUnits)};
    }

    section::Vec2 toMillimeters(const Point64& point)
    {
        return {static_cast<double>(point.x) / kUnits, static_cast<double>(point.y) / kUnits};
    }

    Region grown(const Region& region, double by)
    {
        return InflatePaths(region, by * kUnits, JoinType::Miter, EndType::Polygon);
    }

    Region opened(const Region& region, double width)
    {
        return shared(grown(grown(region, -width / 2.0), width / 2.0), region);
    }

    Region united(const Region& a, const Region& b)
    {
        return Union(a, b, FillRule::NonZero);
    }

    Region without(const Region& region, const Region& removed)
    {
        return Difference(region, removed, FillRule::NonZero);
    }

    Region shared(const Region& a, const Region& b)
    {
        return Intersect(a, b, FillRule::NonZero);
    }

    double areaOf(const Region& region)
    {
        return Area(region) / (kUnits * kUnits);
    }

    std::vector<Region> piecesOf(const Region& region)
    {
        Clipper64 clipper;
        clipper.AddSubject(region);
        PolyTree64 tree;
        clipper.Execute(ClipType::Union, FillRule::NonZero, tree);
        std::vector<Region> pieces;
        addPieces(tree, pieces);
        return pieces;
    }

    Region within(const Region& lines, const Region& region)
    {
        return cut(lines, region, ClipType::Intersection);
    }

    CutLines cutLines(const Region& lines, const Region& region)
    {
        return {within(lines, region), cut(lines, region, ClipType::Difference)};
    }
} // namespace geometry::slicing
