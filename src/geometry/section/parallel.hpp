#pragma once

#include "geometry/section/monitor.hpp"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <new>
#include <type_traits>
#include <utility>
#include <vector>

/**
 * @file parallel.hpp
 * @brief Loops over the triangles or vertices of a mesh, in blocks on several
 * threads.
 *
 * How a loop is cut in blocks depends on its length only, never on the number
 * of threads: block results put together in order are the same on every
 * machine, sums of floating-point numbers included.
 */

namespace geometry::section
{
    /** @brief [0, count) cut in contiguous blocks: small loops in one, large ones in enough to keep every core busy. */
    class Blocks
    {
      public:
        static constexpr std::size_t kSmallest = 16'384; // items: less is not worth handing to a thread
        static constexpr std::size_t kMost     = 128;

        /** @param most At most that many blocks; 1 to stay on one thread. */
        explicit Blocks(std::size_t count, std::size_t most = kMost)
            : split_{count, std::clamp<std::size_t>(count / kSmallest, 1, most)}
        { }

        /** @brief How many blocks. */
        [[nodiscard]] std::size_t size() const noexcept
        {
            return split_.parts;
        }

        [[nodiscard]] std::size_t begin(std::size_t block) const noexcept
        {
            return split_.begin(block);
        }

        [[nodiscard]] std::size_t end(std::size_t block) const noexcept
        {
            return split_.begin(block + 1);
        }

        /** @brief body(block, i) for each i of each block; the i of one block in order, on one thread. */
        template <typename Body>
        void forEach(const Monitor& monitor, const Body& body) const
        {
            const auto run = [&](std::size_t block) {
                const std::size_t last = end(block);
                for (std::size_t i = begin(block); i < last; ++i)
                    body(block, i);
            };
            if (size() == 1)
                run(0); // not worth a trip through the thread pool
            else
                monitor.forEach(size(), run);
        }

      private:
        occt::Split split_;
    };

    /** @brief body(i) for each i in [0, count), on several threads if there are many. */
    template <typename Body>
    void forEachItem(const Monitor& monitor, std::size_t count, const Body& body)
    {
        Blocks(count).forEach(monitor, [&](std::size_t /*block*/, std::size_t i) { body(i); });
    }

    /**
     * @brief Gathers something over [0, count): add(value, i) for each item,
     * then join(value, other) to put the blocks together, in order. Each block
     * holds a value: when those are large, `most` limits how many there are.
     */
    template <typename Value, typename Add, typename Join>
    [[nodiscard]] Value gather(const Monitor& monitor, std::size_t count, const Value& start, const Add& add, const Join& join,
                               std::size_t most = Blocks::kMost)
    {
        const Blocks       blocks(count, most);
        std::vector<Value> values(blocks.size(), start);
        const auto         run = [&](std::size_t block) {
            Value             value = start; // its own, off the cache lines other threads write
            const std::size_t last  = blocks.end(block);
            for (std::size_t i = blocks.begin(block); i < last; ++i)
                add(value, i);
            values[block] = std::move(value);
        };
        if (blocks.size() == 1)
            run(0);
        else
            monitor.forEach(blocks.size(), run);
        Value result = std::move(values.front());
        for (std::size_t block = 1; block < values.size(); ++block)
            join(result, values[block]);
        return result;
    }

    /**
     * @brief As many atomics as there are vertices, say, each set to first(i)
     * by the thread that gets it: a std::vector sets them all to 0 on one.
     */
    template <typename T>
    class AtomicArray
    {
      public:
        template <typename First>
        AtomicArray(const Monitor& monitor, std::size_t count, const First& first)
            : items_(std::allocator<std::atomic<T>>().allocate(count), Deleter{count})
        {
            forEachItem(monitor, count, [&](std::size_t i) { ::new (static_cast<void*>(items_.get() + i)) std::atomic<T>(static_cast<T>(first(i))); });
        }

        [[nodiscard]] std::atomic<T>& operator[](std::size_t i) const noexcept
        {
            return items_.get()[i];
        }

      private:
        static_assert(std::is_trivially_destructible_v<std::atomic<T>>);

        struct Deleter
        {
            std::size_t count = 0;

            void operator()(std::atomic<T>* items) const noexcept
            {
                std::allocator<std::atomic<T>>().deallocate(items, count);
            }
        };

        std::unique_ptr<std::atomic<T>, Deleter> items_;
    };

    /** @brief For distribute(): an item that goes in no group. */
    inline constexpr std::uint32_t kNoGroup = std::numeric_limits<std::uint32_t>::max();

    /**
     * @brief Sorts items into groups, each keeping their order. Calls
     * resize(group, how many it gets) for each group, then put(i, group, place
     * in the group) for each item. groupOf(i) is called twice per item.
     */
    template <typename GroupOf, typename Resize, typename Put>
    void distribute(const Monitor& monitor, std::size_t count, std::size_t groups, const GroupOf& groupOf, const Resize& resize, const Put& put)
    {
        constexpr std::size_t kFew = 1024; // more groups: on one thread, or there could be more counters than items
        const Blocks          blocks(count, groups <= kFew ? Blocks::kMost : 1);
        // next[block * groups + g]: how many of g the block has, then where they start.
        std::vector<std::uint32_t> next(blocks.size() * groups, 0);
        blocks.forEach(monitor, [&](std::size_t block, std::size_t i) {
            if (const std::uint32_t g = groupOf(i); g != kNoGroup)
                ++next[block * groups + g];
        });
        for (std::size_t g = 0; g < groups; ++g)
        {
            std::uint32_t total = 0;
            for (std::size_t block = 0; block < blocks.size(); ++block)
                total += std::exchange(next[block * groups + g], total);
            resize(g, static_cast<std::size_t>(total));
        }
        blocks.forEach(monitor, [&](std::size_t block, std::size_t i) {
            if (const std::uint32_t g = groupOf(i); g != kNoGroup)
                put(i, g, next[block * groups + g]++);
        });
    }
} // namespace geometry::section
