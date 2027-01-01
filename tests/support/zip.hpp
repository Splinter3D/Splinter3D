#pragma once

#include "support/inflate.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>

namespace tests::support
{
    /** @brief The files of a zip archive, by name. Throws if it is not valid, checksums included. */
    inline std::map<std::string, std::string> unzip(std::string_view archive)
    {
        const auto check = [](bool ok, const char* what) {
            if (!ok)
                throw std::runtime_error(what);
        };
        const auto number = [&](std::size_t at, std::size_t size) {
            std::uint32_t value = 0;
            for (std::size_t i = 0; i < size; ++i)
                value |= std::uint32_t{static_cast<unsigned char>(archive.at(at + i))} << (8 * i);
            return value;
        };
        constexpr std::size_t kEnd = 22;
        check(archive.size() >= kEnd && number(archive.size() - kEnd, 4) == 0x06054b50U, "no end of archive");
        const std::size_t end   = archive.size() - kEnd;
        const std::size_t count = number(end + 10, 2);
        std::size_t       at    = number(end + 16, 4);
        check(at + number(end + 12, 4) == end, "the list of files is not before the end");

        std::map<std::string, std::string> files;
        for (std::size_t i = 0; i < count; ++i)
        {
            check(number(at, 4) == 0x02014b50U && number(at + 10, 2) == 8, "not a compressed file");
            const std::size_t length = number(at + 28, 2);
            const std::size_t local  = number(at + 42, 4);
            const auto        name   = archive.substr(at + 46, length);
            check(number(local, 4) == 0x04034b50U && archive.substr(local + 30, length) == name, "not the same file");
            for (const std::size_t field : {std::size_t{0}, std::size_t{4}, std::size_t{8}}) // checksum, sizes
                check(number(at + 16 + field, 4) == number(local + 14 + field, 4), "not the same sizes");
            const std::size_t start = local + 30 + length;
            std::size_t       stop  = start;
            const std::string text  = inflateBlocks(archive, stop);
            check(stop - start == number(at + 20, 4) && text.size() == number(at + 24, 4), "wrong size");
            std::uint32_t sum = ~0U;
            for (const char c : text)
            {
                sum ^= static_cast<unsigned char>(c);
                for (int bit = 0; bit < 8; ++bit)
                    sum = (sum >> 1U) ^ ((sum & 1U) * 0xedb88320U);
            }
            check(~sum == number(at + 16, 4), "wrong checksum");
            files[std::string(name)] = text;
            at += 46 + length;
        }
        check(at == end, "more files than it says");
        return files;
    }
} // namespace tests::support
