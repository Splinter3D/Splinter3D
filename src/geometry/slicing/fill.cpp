#include "fill.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <numeric>
#include <utility>

namespace geometry::slicing
{
    namespace
    {
        using section::Vec2;

        struct Piece
        {
            std::int64_t line = 0;
            double       from = 0.0;
            double       to   = 0.0;
        };

        Vec2 turned(const Vec2& p, double cosine, double sine)
        {
            return {p.x * cosine - p.y * sine, p.x * sine + p.y * cosine};
        }

        // The pieces of lines along X in a region turned so, in order; `shift` is that of the lines along Y.
        std::vector<Piece> piecesIn(const Region& region, double cosine, double sine, double spacing, double shift = 0.0)
        {
            std::vector<std::pair<std::int64_t, double>> crossings;
            const auto                                   after = [&](double y) { return static_cast<std::int64_t>(std::ceil(y / spacing - 0.5)); };
            for (const auto& outline : region)
                for (std::size_t i = 0; i < outline.size(); ++i)
                {
                    Vec2 a = turned(toMillimeters(outline[i]), cosine, -sine);
                    Vec2 b = turned(toMillimeters(outline[(i + 1) % outline.size()]), cosine, -sine);
                    a.y -= shift;
                    b.y -= shift;
                    if (a.y > b.y)
                        std::swap(a, b);
                    for (auto line = after(a.y); line < after(b.y); ++line)
                        crossings.emplace_back(line, a.x + (b.x - a.x) * ((static_cast<double>(line) + 0.5) * spacing - a.y) / (b.y - a.y));
                }
            std::ranges::sort(crossings);
            std::vector<Piece> pieces;
            for (std::size_t i = 0; i + 1 < crossings.size(); i += 2)
                pieces.push_back({crossings[i].first, crossings[i].second, crossings[i + 1].second});
            return pieces;
        }

        // Pieces beside each other, on one line after the other.
        using Chain = std::vector<Piece>;

        std::vector<Chain> chainsOf(const std::vector<Piece>& pieces)
        {
            std::vector<Chain>       chains;
            std::vector<std::size_t> growing; // those that reach the line before
            std::vector<std::size_t> reaching;
            std::int64_t             line = std::numeric_limits<std::int64_t>::min();
            for (const auto& piece : pieces)
            {
                if (piece.line != line)
                {
                    std::swap(growing, reaching);
                    reaching.clear();
                    line = piece.line;
                }
                const auto beside = std::ranges::find_if(growing, [&](std::size_t chain) {
                    const Piece& last = chains[chain].back();
                    return last.line == line - 1 && last.from < piece.to && piece.from < last.to;
                });
                if (beside == growing.end())
                {
                    reaching.push_back(chains.size());
                    chains.push_back({piece});
                    continue;
                }
                chains[*beside].push_back(piece);
                reaching.push_back(*beside);
                growing.erase(beside);
            }
            return chains;
        }
    } // namespace

    std::vector<std::vector<Vec2>> linesIn(const Region& region, double angle, double spacing, bool isJoined, double shift)
    {
        const double                   cosine = std::cos(angle);
        const double                   sine   = std::sin(angle);
        std::vector<std::vector<Vec2>> lines;
        for (const auto& chain : chainsOf(piecesIn(region, cosine, sine, spacing, shift)))
        {
            bool isBack = false;
            bool isNew  = true;
            for (const auto& piece : chain)
            {
                const double y     = (static_cast<double>(piece.line) + 0.5) * spacing + shift;
                const Vec2   start = turned({isBack ? piece.to : piece.from, y}, cosine, sine);
                const Vec2   end   = turned({isBack ? piece.from : piece.to, y}, cosine, sine);
                isBack             = !isBack;
                if (isNew || !isJoined || section::length(start - lines.back().back()) > 1.6 * spacing)
                    lines.emplace_back();
                lines.back().insert(lines.back().end(), {start, end});
                isNew = false;
            }
        }
        return lines;
    }

    double shortestWayAcross(const Region& region)
    {
        constexpr int    kAngles  = 12;
        constexpr double kSpacing = 1.0; // mm: enough to tell
        double           best     = 0.0;
        double           shortest = std::numeric_limits<double>::infinity();
        for (int i = 0; i < kAngles; ++i)
        {
            const double angle   = std::numbers::pi * i / kAngles;
            const auto   pieces  = piecesIn(region, std::cos(angle), std::sin(angle), kSpacing);
            const double longest = std::accumulate(pieces.begin(), pieces.end(), 0.0, [](double most, const Piece& piece) { return std::max(most, piece.to - piece.from); });
            if (longest < shortest - 1e-6)
            {
                shortest = longest;
                best     = angle;
            }
        }
        return best;
    }
} // namespace geometry::slicing
