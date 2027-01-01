#pragma once

#include <cstddef>
#include <vector>

namespace geometry::section
{
    /** @brief 0, 1, 2 and so on, `count` of them: to sort or join things by their number. */
    template <class Number>
    [[nodiscard]] std::vector<Number> numbered(std::size_t count)
    {
        std::vector<Number> all(count);
        for (std::size_t i = 0; i < count; ++i)
            all[i] = static_cast<Number>(i);
        return all;
    }
} // namespace geometry::section
