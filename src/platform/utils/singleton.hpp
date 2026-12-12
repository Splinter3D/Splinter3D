#pragma once

#include "non_copyable.hpp"

#include <type_traits>

namespace platform::utils
{

    /**
     * @brief A template class for creating singletons.
     *
     * @tparam C The class to make a singleton.
     */
    template <class C>
    class Singleton : public NonCopyable
    {
      public:
        /**
         * @brief Gets the singleton instance.
         *
         * @return The singleton instance.
         */
        static C& getInstance() noexcept(std::is_nothrow_default_constructible_v<C>)
        {
            static C instance;
            return instance;
        }

        // Deleted, so they construct nothing: older clang-tidy versions (the one
        // on Linux CI) still count them as public constructors of the CRTP base.
        // NOLINTBEGIN(bugprone-crtp-constructor-accessibility)
        Singleton(const Singleton&)            = delete;
        Singleton& operator=(const Singleton&) = delete;
        Singleton(Singleton&&)                 = delete;
        Singleton& operator=(Singleton&&)      = delete;
        // NOLINTEND(bugprone-crtp-constructor-accessibility)

      private:
        // Only C derives from Singleton<C> (CRTP).
        constexpr explicit Singleton() noexcept = default;
        ~Singleton() noexcept                   = default;

        friend C;
    };

} // namespace platform::utils
