#pragma once

#include <cstddef>
#include <functional>
#include <memory>
#include <new>
#include <type_traits>
#include <utility>
#include <vector>

namespace geometry::occt
{
    /**
     * @brief Runs body(i) for every i in [first, last), possibly on several
     * threads; returns when all calls are done. Empty: a plain loop.
     *
     * geometry/ depends on no other layer, so the caller passes its own (the
     * import and export tasks pass platform::threading::Dispatcher::parallelFor).
     */
    using ParallelFor = std::function<void(std::size_t first, std::size_t last, const std::function<void(std::size_t)>& body)>;

    /** @brief Calls parallelFor, or runs the loop on this thread when it is empty. */
    inline void runParallel(const ParallelFor& parallelFor, std::size_t first, std::size_t last, const std::function<void(std::size_t)>& body)
    {
        if (parallelFor)
            parallelFor(first, last, body);
        else
            for (std::size_t i = first; i < last; ++i)
                body(i);
    }

    /** @brief Splits [0, count) into `parts` contiguous ranges; part p is [begin(p), begin(p + 1)). */
    struct Split
    {
        std::size_t count = 0;
        std::size_t parts = 1;

        [[nodiscard]] std::size_t begin(std::size_t part) const noexcept
        {
            return count / parts * part + (part < count % parts ? part : count % parts);
        }
    };

    /**
     * @brief An allocator whose value-construction leaves trivial types
     * uninitialised: a vector of it does not zero-fill on one thread memory
     * the workers are about to write anyway (hundreds of MB on large meshes).
     */
    template <typename T>
    struct DefaultInitAllocator : std::allocator<T>
    {
        DefaultInitAllocator() = default;

        // Rebinding (the allocator requirements construct it directly).
        template <typename U>
        explicit DefaultInitAllocator(const DefaultInitAllocator<U>& /*other*/) noexcept
        { }

        template <typename U>
        void construct(U* at) noexcept(std::is_nothrow_default_constructible_v<U>)
        {
            ::new (static_cast<void*>(at)) U; // default-, not value-initialised
        }

        template <typename U, typename... Args>
        void construct(U* at, Args&&... args)
        {
            ::new (static_cast<void*>(at)) U(std::forward<Args>(args)...);
        }
    };

    /** @brief A vector whose new elements start uninitialised (see DefaultInitAllocator): write every one before reading it. */
    template <typename T>
    using UninitializedVector = std::vector<T, DefaultInitAllocator<T>>;

    /**
     * @brief DefaultInitAllocator for types whose members have default
     * values: elements a resize() adds don't get them.
     */
    template <typename T>
    struct RawAllocator : DefaultInitAllocator<T>
    {
        static_assert(std::is_trivially_copyable_v<T> && std::is_aggregate_v<T>, "allocating memory must be enough to create one");

        RawAllocator() = default;

        template <typename U>
        explicit RawAllocator(const RawAllocator<U>& /*other*/) noexcept
        { }

        template <typename U>
        static void construct(U* /*at*/) noexcept
        { }

        template <typename U, typename... Args>
        static void construct(U* at, Args&&... args)
        {
            ::new (static_cast<void*>(at)) U(std::forward<Args>(args)...);
        }
    };

    /** @brief UninitializedVector for those types. */
    template <typename T>
    using RawVector = std::vector<T, RawAllocator<T>>;
} // namespace geometry::occt
