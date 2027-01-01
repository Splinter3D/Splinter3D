#pragma once

#include "application/service/paint.hpp"

#include <array>
#include <cstddef>
#include <vector>

namespace application::service
{
    /** @brief What the parts of a split model are drawn in while they go back together. Those of toy bricks: easy to name, and to tell apart. */
    inline constexpr std::array<Rgb, 10> kPartColours{{{0x1f, 0x7a, 0xc4}, {0xf2, 0xb7, 0x05}, {0xd6, 0x3a, 0x2a}, {0x3a, 0xa3, 0x55}, {0xf0, 0x82, 0x28}, //
                                                       {0x5f, 0xc0, 0xe6},
                                                       {0x8a, 0x5a, 0xad},
                                                       {0xa6, 0xc9, 0x3a},
                                                       {0xe8, 0x84, 0xb4},
                                                       {0x12, 0x99, 0x94}}};

    /** @brief Wood, for the dowels between them; and steel, for the magnets. */
    inline constexpr Rgb kDowelColour{0xd9, 0xb3, 0x82};
    inline constexpr Rgb kMagnetColour{0xb9, 0xc0, 0xc9};

    /**
     * @brief Which of them each part is drawn in: not the same as those it
     * touches if that can be helped, and each about as often as the others.
     *
     * @param touching For each part, those it touches.
     */
    [[nodiscard]] std::vector<std::size_t> coloursOf(const std::vector<std::vector<std::size_t>>& touching);
} // namespace application::service
