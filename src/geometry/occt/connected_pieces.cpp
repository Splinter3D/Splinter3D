#include <TopAbs_ShapeEnum.hxx>
#include <TopExp_Explorer.hxx>
#include <geometry/occt/connected_pieces.hpp>
#include <stdexcept>

namespace geometry::occt
{
    std::vector<Shape> connectedPieces(const Shape& shape)
    {
        if (shape.isNull())
            throw std::invalid_argument("connectedPieces: shape is null");

        std::vector<Shape> pieces;
        for (TopExp_Explorer it(shape.value(), TopAbs_SOLID); it.More(); it.Next())
            pieces.emplace_back(it.Current());

        if (pieces.empty())
            throw std::invalid_argument("connectedPieces: shape has no solid, sew it with sewToSolid() first");

        return pieces;
    }
} // namespace geometry::occt
