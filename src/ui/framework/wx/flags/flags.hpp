#pragma once

namespace ui::framework::wx
{
    /**
     * @brief Combines wxWidgets flags (sizer flags, window styles, accelerator
     * modifiers...) without bitwise operations on signed integers.
     *
     * wxWidgets declares its flags as plain (signed) enums and takes them as
     * `int` or `long`: the bits are combined here on an unsigned type, then
     * converted back to what wxWidgets expects.
     *
     * @code{.cpp}
     * sizer->Add(child, 1, combineFlags(wxEXPAND, wxLEFT, wxRIGHT), 8);
     * long style = combineFlags<long>(wxSL_HORIZONTAL, wxSL_LABELS);
     * @endcode
     *
     * @tparam Result The type wxWidgets expects (`int` by default, `long` for styles).
     * @param flags The flags to combine.
     * @return Every bit set in any of the flags.
     */
    template <typename Result = int, typename... Flags>
        requires(sizeof...(Flags) > 0)
    [[nodiscard]] constexpr Result combineFlags(Flags... flags) noexcept
    {
        return static_cast<Result>((static_cast<unsigned long>(flags) | ...));
    }

    /**
     * @brief Whether a wxWidgets flag value has a given flag set.
     * @param value The combined flags, as wxWidgets returns them.
     * @param flag The flag to look for.
     * @return True if every bit of the flag is set in the value.
     */
    template <typename Value, typename Flag>
    [[nodiscard]] constexpr bool hasFlag(Value value, Flag flag) noexcept
    {
        const auto bits = static_cast<unsigned long>(flag);
        return (static_cast<unsigned long>(value) & bits) == bits;
    }
} // namespace ui::framework::wx
