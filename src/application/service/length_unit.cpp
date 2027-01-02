#include "length_unit.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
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
        // Read apart from its unit: some standard libraries take the c of "5cm" or the f of "5ft" for a digit, and then refuse it all.
        const auto         startsUnit = [](char c) { return c != 'e' && c != 'E' && std::isalpha(static_cast<unsigned char>(c)) != 0; }; // e: an exponent
        const auto         split      = static_cast<std::size_t>(std::ranges::find_if(text, startsUnit) - text.begin());
        std::istringstream digits{std::string(text.substr(0, split))};
        std::istringstream letters{std::string(text.substr(split))};
        digits.imbue(std::locale::classic()); // a dot, whatever the language
        double      number = 0.0;
        std::string symbol;
        std::string rest;
        if (!(digits >> number) || !std::isfinite(number) || number <= 0.0)
            return std::nullopt;
        letters >> symbol;
        if (digits >> rest || letters >> rest)
            return std::nullopt;
        const auto unit = symbol.empty() ? std::optional(LengthUnit::Millimeter) : lengthUnitOf(symbol);
        return unit ? std::optional(number * infoOf(*unit).millimeters) : std::nullopt;
    }
} // namespace application::service
