#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

/**
 * @file inflate.hpp
 * @brief Decompresses what rendering/document compresses, written on its own
 * from RFC 1951: a mistake would have to be made twice.
 */

namespace tests::support
{
    /** @brief Decompresses deflate data; throws if it is not valid. `start` is the byte it starts at, and then the one after it. */
    inline std::string inflateBlocks(std::string_view bytes, std::size_t& start)
    {
        std::size_t at    = start * 8; // in bits
        const auto  check = [](bool ok, const char* what) {
            if (!ok)
                throw std::runtime_error(what);
        };
        const auto bits = [&](unsigned count) {
            std::uint32_t value = 0;
            for (unsigned i = 0; i < count; ++i, ++at)
            {
                check(at / 8 < bytes.size(), "data ends too soon");
                value |= ((static_cast<unsigned char>(bytes[at / 8]) >> (at % 8)) & 1U) << i;
            }
            return value;
        };

        // Codes by length, then in order: reading one compares it with the first of each length.
        struct Codes
        {
            std::array<std::uint32_t, 16> counts{};
            std::vector<std::size_t>      symbols;

            explicit Codes(const std::vector<std::uint32_t>& lengths)
            {
                for (std::uint32_t length = 1; length < 16; ++length)
                    for (std::size_t s = 0; s < lengths.size(); ++s)
                        if (lengths[s] == length)
                        {
                            ++counts[length];
                            symbols.push_back(s);
                        }
            }
        };

        const auto symbol = [&](const Codes& codes) {
            std::uint32_t code  = 0;
            std::uint32_t first = 0;
            std::size_t   index = 0;
            for (std::size_t length = 1; length < 16; ++length)
            {
                code = (code << 1U) | bits(1);
                if (code < first + codes.counts[length])
                    return codes.symbols[index + (code - first)];
                index += codes.counts[length];
                first = (first + codes.counts[length]) << 1U;
            }
            throw std::runtime_error("unknown code");
        };

        std::string text;
        for (bool last = false; !last;)
        {
            last                     = bits(1) == 1;
            const std::uint32_t kind = bits(2);
            if (kind == 0) // bytes as they are
            {
                at                       = (at + 7) / 8 * 8;
                const std::size_t length = bits(16);
                check(bits(16) == (length ^ 0xffffU), "not the length of a block");
                for (std::size_t i = 0; i < length; ++i)
                    text.push_back(static_cast<char>(static_cast<unsigned char>(bits(8))));
                continue;
            }
            check(kind == 2, "blocks with the usual codes are not expected");
            const std::size_t          literals  = bits(5) + 257;
            const std::size_t          distances = bits(5) + 1;
            const std::size_t          runs      = bits(4) + 4;
            std::vector<std::uint32_t> lengths(19, 0);
            constexpr std::array       kOrder{16U, 17U, 18U, 0U, 8U, 7U, 9U, 6U, 10U, 5U, 11U, 4U, 12U, 3U, 13U, 2U, 14U, 1U, 15U};
            for (std::size_t i = 0; i < runs; ++i)
                lengths[kOrder[i]] = bits(3);
            const Codes runCodes(lengths);
            lengths.clear();
            while (lengths.size() < literals + distances)
            {
                const std::size_t s = symbol(runCodes);
                if (s < 16)
                    lengths.push_back(static_cast<std::uint32_t>(s));
                else
                {
                    const std::uint32_t value = s == 16 ? lengths.at(lengths.size() - 1) : 0;
                    lengths.insert(lengths.end(), s == 16 ? bits(2) + 3 : (s == 17 ? bits(3) + 3 : bits(7) + 11), value);
                }
            }
            check(lengths.size() == literals + distances, "too many code lengths");
            const Codes literalCodes({lengths.begin(), lengths.begin() + static_cast<std::ptrdiff_t>(literals)});
            const Codes distanceCodes({lengths.begin() + static_cast<std::ptrdiff_t>(literals), lengths.end()});
            for (std::size_t s = symbol(literalCodes); s != 256; s = symbol(literalCodes))
            {
                if (s < 256)
                {
                    text.push_back(static_cast<char>(static_cast<unsigned char>(s)));
                    continue;
                }
                std::size_t length = 258;
                if (s < 265)
                    length = s - 254;
                else if (s < 285)
                {
                    const auto more = static_cast<unsigned>((s - 261) / 4);
                    length          = ((4 + (s - 261) % 4) << more) + 3 + bits(more);
                }
                const std::size_t d        = symbol(distanceCodes);
                std::size_t       distance = d + 1;
                if (d >= 4)
                {
                    const auto more = static_cast<unsigned>(d / 2 - 1);
                    distance        = ((2 + d % 2) << more) + 1 + bits(more);
                }
                check(distance <= text.size(), "a repetition of what is before the start");
                for (std::size_t i = 0; i < length; ++i)
                    text.push_back(text[text.size() - distance]);
            }
        }
        start = (at + 7) / 8;
        return text;
    }
} // namespace tests::support
