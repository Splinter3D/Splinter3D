#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

namespace rendering::document
{
    /**
     * @brief Writes a zip archive: the files it holds one after the other,
     * then finish().
     *
     * A large file is given in pieces, which are made and compressed by many
     * threads, a batch in memory at a time. Each file, and the archive, are
     * under 4 GB: the extension for larger ones is not written.
     */
    class ZipWriter
    {
      public:
        /** @brief body(i) for each i of [first, last), in any order, several at once; returns once all are done. */
        using ParallelFor = std::function<void(std::size_t, std::size_t, const std::function<void(std::size_t)>&)>;

        /** @param out Opened in binary mode, at its start; it must be seekable. */
        explicit ZipWriter(std::ostream& out);

        /** @brief Adds a file at once. */
        void add(std::string_view name, std::string_view bytes);

        /** @brief Starts a file; what it holds is what write() gets until end(). */
        void begin(std::string_view name);
        void write(std::string_view bytes);
        /** @brief Writes piece(0), piece(1)… up to `pieces`. */
        void write(std::size_t pieces, const std::function<std::string(std::size_t)>& piece, const ParallelFor& parallelFor);
        /** @throws std::length_error if the file, or the archive so far, is too large. */
        void end();

        /** @brief Writes the list of files, which ends the archive. */
        void finish();

      private:
        struct Entry
        {
            std::string   name;
            std::uint64_t at         = 0; // from the start of the archive
            std::uint64_t size       = 0;
            std::uint64_t compressed = 0;
            std::uint32_t checksum   = 0;
        };

        struct Piece
        {
            std::vector<std::uint8_t> bytes;
            std::uint64_t             size     = 0;
            std::uint32_t             checksum = 0;
        };

        [[nodiscard]] static Piece pieceOf(std::string_view bytes, bool isLast);
        void                       append(const Piece& piece);
        void                       put(const std::string& bytes);

        std::ostream*      out_;
        std::uint64_t      at_ = 0; // how much is written
        std::vector<Entry> entries_;
    };
} // namespace rendering::document
