#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace application::service
{
    /** @brief What a length is given in. Models are always in millimeters, as STL files are taken to be. */
    enum class LengthUnit : std::uint8_t
    {
        Millimeter,
        Centimeter,
        Meter,
        Inch,
        Foot,
    };

    struct LengthUnitInfo
    {
        LengthUnit  unit;
        const char* symbol;      ///< as it is written, and saved: "mm"
        double      millimeters; ///< in one of it
        int         digits;      ///< after the point, to tell hundredths of a millimeter
        double      step;        ///< a handy amount to add, in it
    };

    /// Every unit, in the order they are listed.
    inline constexpr std::array<LengthUnitInfo, 5> kLengthUnits{{
        {LengthUnit::Millimeter, "mm", 1.0, 2, 1.0},
        {LengthUnit::Centimeter, "cm", 10.0, 3, 0.1},
        {LengthUnit::Meter, "m", 1000.0, 5, 0.01},
        {LengthUnit::Inch, "in", 25.4, 4, 0.05},
        {LengthUnit::Foot, "ft", 304.8, 5, 0.01},
    }};

    [[nodiscard]] const LengthUnitInfo& infoOf(LengthUnit unit);

    /** @brief The unit with that symbol, whatever the case; nothing if there is none. */
    [[nodiscard]] std::optional<LengthUnit> lengthUnitOf(std::string_view symbol);

    /**
     * @brief The length a text gives, in millimeters: a positive number, with
     * a dot, and a unit ("12.5cm", "3 in"); millimeters without one. Nothing
     * if it is anything else.
     */
    [[nodiscard]] std::optional<double> parseLength(std::string_view text);
} // namespace application::service
