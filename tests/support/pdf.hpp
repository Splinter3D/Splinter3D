#pragma once

#include "support/inflate.hpp"

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

/**
 * @file pdf.hpp
 * @brief Reads back what rendering/document writes, written on its own from
 * the formats' specifications: a mistake would have to be made twice.
 */

namespace tests::support
{
    /** @brief Decompresses zlib data; throws if it is not valid, its checksum included. */
    inline std::string inflate(std::string_view bytes)
    {
        const auto check = [](bool ok, const char* what) {
            if (!ok)
                throw std::runtime_error(what);
        };
        const auto at = [&](std::size_t i) { return std::uint32_t{static_cast<unsigned char>(bytes.at(i))}; };
        check(bytes.size() > 6 && (at(0) * 256U + at(1)) % 31U == 0, "not zlib data");
        std::size_t       end  = 2; // past the header
        const std::string text = inflateBlocks(bytes, end);
        std::uint32_t     a    = 1;
        std::uint32_t     b    = 0;
        for (const char c : text)
        {
            a = (a + static_cast<unsigned char>(c)) % 65'521U;
            b = (b + a) % 65'521U;
        }
        std::uint32_t sum = 0;
        for (std::size_t i = 0; i < 4; ++i)
            sum = (sum << 8U) | at(end + i);
        check(sum == ((b << 16U) | a), "wrong checksum");
        check(end + 4 == bytes.size(), "data after the end");
        return text;
    }

    /** @brief What a PDF document holds. */
    struct Pdf
    {
        std::vector<std::string> drawings; // of each page
        std::size_t              pictures = 0;

        /** @brief Reads it, following its table of contents; throws where it is not as it should. */
        explicit Pdf(const std::string& file)
        {
            const auto check = [](bool ok, const std::string& what) {
                if (!ok)
                    throw std::runtime_error(what);
            };
            check(file.starts_with("%PDF-1.4\n") && file.ends_with("%%EOF\n"), "not a PDF");
            const std::size_t table = std::stoul(file.substr(file.rfind("startxref\n") + 10));
            check(file.compare(table, 5, "xref\n") == 0, "the table is not where it should");
            const std::size_t count = std::stoul(file.substr(table + 7)); // "0 N"
            const std::size_t rows  = file.find('\n', table + 5) + 1;
            for (std::size_t object = 1; object < count; ++object)
            {
                const std::size_t start  = std::stoul(file.substr(rows + object * 20, 10));
                const std::string header = std::to_string(object) + " 0 obj\n";
                check(file.compare(start, header.size(), header) == 0, "object " + std::to_string(object) + " is not where it should");
                const std::size_t body   = start + header.size();
                const std::size_t line   = file.find('\n', body);
                const std::string entry  = file.substr(body, line - body);
                const std::size_t length = entry.find("/Length ");
                if (length == std::string::npos)
                    continue;
                const std::size_t size = std::stoul(entry.substr(length + 8));
                const std::size_t data = line + 1 + std::string_view("stream\n").size();
                check(file.compare(data + size, 11, "\nendstream\n") == 0, "wrong length");
                const std::string content = inflate(std::string_view(file).substr(data, size));
                if (entry.find("/Subtype/Image") == std::string::npos)
                {
                    drawings.push_back(content);
                    continue;
                }
                const std::size_t width  = std::stoul(entry.substr(entry.find("/Width ") + 7));
                const std::size_t height = std::stoul(entry.substr(entry.find("/Height ") + 8));
                check(content.size() == (width * 3 + 1) * height, "a picture of another size");
                ++pictures;
            }
        }

        /** @brief How many pages have that text, as written in the fonts' encoding. */
        [[nodiscard]] std::size_t pagesWith(const std::string& text) const
        {
            std::size_t found = 0;
            for (const auto& drawing : drawings)
                found += drawing.find(text) != std::string::npos ? 1U : 0U;
            return found;
        }
    };
} // namespace tests::support
