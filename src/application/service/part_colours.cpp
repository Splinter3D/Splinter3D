#include "part_colours.hpp"

#include <algorithm>
#include <utility>

namespace application::service
{
    std::vector<std::size_t> coloursOf(const std::vector<std::vector<std::size_t>>& touching)
    {
        constexpr std::size_t          kNone = kPartColours.size();
        std::array<std::size_t, kNone> used{};
        std::vector<std::size_t>       colours(touching.size(), kNone);
        for (std::size_t part = 0; part < colours.size(); ++part)
        {
            std::array<std::size_t, kNone> clashes{};
            for (const auto other : touching[part])
                if (colours[other] != kNone)
                    ++clashes.at(colours[other]);
            std::size_t best = 0;
            for (std::size_t colour = 1; colour < kNone; ++colour)
                if (std::pair(clashes.at(colour), used.at(colour)) < std::pair(clashes.at(best), used.at(best)))
                    best = colour;
            colours[part] = best;
            ++used.at(best);
        }
        return colours;
    }
} // namespace application::service
