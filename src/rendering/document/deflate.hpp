#pragma once

#include <cstdint>
#include <span>
#include <vector>

namespace rendering::document
{
    /**
     * @brief Compresses bytes in the zlib format (RFC 1950 and 1951), which
     * PDF's FlateDecode reads.
     *
     * The app links to no compression library of its own: those its
     * dependencies bring along are theirs to change.
     */
    [[nodiscard]] std::vector<std::uint8_t> compress(std::span<const std::uint8_t> bytes);

    /**
     * @brief Compresses a piece of a longer stream, without the header and
     * the checksum of compress(), which a zip archive does not want.
     *
     * Each piece only refers to itself, so they can be compressed at the same
     * time; one after the other, up to the one that is last, they are one
     * stream.
     */
    [[nodiscard]] std::vector<std::uint8_t> compressPiece(std::span<const std::uint8_t> bytes, bool isLast);
} // namespace rendering::document
