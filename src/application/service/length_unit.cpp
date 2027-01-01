#include "length_unit.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <locale>
#include <sstream>

namespace application::service
{
    namespace
    {
        bool isSameText(std::string_view a, std::string_view b)
        {
            return std::ranges::equal(a, b, [](char x, char y) { return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y)); });
        }
    } // namespace

    const LengthUnitInfo& infoOf(LengthUnit unit)
    {
        return *std::ranges::find(kLengthUnits, unit, &LengthUnitInfo::unit);
    }

    std::optional<LengthUnit> lengthUnitOf(std::string_view symbol)
    {
        const auto found = std::ranges::find_if(kLengthUnits, [&](const LengthUnitInfo& info) { return isSameText(info.symbol, symbol); });
        return found != kLengthUnits.end() ? std::optional(found->unit) : std::nullopt;
    }

    std::optional<double> parseLength(std::string_view text)
    {
        std::istringstream in{std::string(text)};
        in.imbue(std::locale::classic()); // a dot, whatever the language
        double      number = 0.0;
        std::string symbol;
        std::string rest;
        if (!(in >> number) || !std::isfinite(number) || number <= 0.0)
            return std::nullopt;
        in >> symbol;
        if (in >> rest)
            return std::nullopt;
        const auto unit = symbol.empty() ? std::optional(LengthUnit::Millimeter) : lengthUnitOf(symbol);
        return unit ? std::optional(number * infoOf(*unit).millimeters) : std::nullopt;
    }
} // namespace application::service
