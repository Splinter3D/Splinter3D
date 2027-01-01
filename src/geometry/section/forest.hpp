#pragma once

#include "geometry/section/monitor.hpp"
#include "geometry/section/parallel.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace geometry::section
{
    /**
     * @brief A disjoint-set forest: which elements are connected to which.
     *
     * join() and root() can be called from several threads at once; the root
     * of a set is always its smallest element, whatever their order.
     */
    class Forest
    {
      public:
        /** @brief That many elements, each on its own. */
        Forest(std::size_t count, const Monitor& monitor)
            : parent_(monitor, count, [](std::size_t i) { return i; })
        { }

        std::uint32_t root(std::uint32_t i)
        {
            while (true)
            {
                std::uint32_t parent = parent_[i].load(std::memory_order_relaxed);
                if (parent == i)
                    return i;
                const std::uint32_t above = parent_[parent].load(std::memory_order_relaxed);
                if (above != parent) // shorten the way for the next ones; if another thread did, so much the better
                    parent_[i].compare_exchange_weak(parent, above, std::memory_order_relaxed);
                i = above;
            }
        }

        void join(std::uint32_t a, std::uint32_t b)
        {
            while (true)
            {
                a = root(a);
                b = root(b);
                if (a == b)
                    return;
                if (a < b)
                    std::swap(a, b);
                std::uint32_t expected = a; // unless another thread joined it to something meanwhile
                if (parent_[a].compare_exchange_strong(expected, b, std::memory_order_relaxed))
                    return;
            }
        }

      private:
        AtomicArray<std::uint32_t> parent_;
    };
} // namespace geometry::section
