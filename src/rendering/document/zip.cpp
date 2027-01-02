#include "rendering/document/zip.hpp"

#include "rendering/document/deflate.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <numeric>
#include <span>
#include <stdexcept>
#include <utility>

namespace rendering::document
{
    namespace
    {
        constexpr std::uint32_t kPolynomial = 0xedb88320U; // of CRC-32, its highest power first
        constexpr std::uint32_t kOne        = 0x80000000U; // 1, and not x^31: the first bit is the lowest power
        constexpr std::size_t   kBatch      = 64;          // pieces in memory at once
        constexpr std::uint16_t kVersion    = 20;          // 2.0: compressed files
        constexpr std::uint16_t kUtf8Names  = 0x0800;
        constexpr std::uint16_t kDeflate    = 8;
        constexpr std::uint16_t kDate       = 0x21; // 1980-01-01, the first there is: the same file each time

        constexpr std::array<std::uint32_t, 256> checksumTable()
        {
            std::array<std::uint32_t, 256> table{};
            for (std::uint32_t i = 0; i < table.size(); ++i)
            {
                std::uint32_t value = i;
                for (int bit = 0; bit < 8; ++bit)
                    value = (value >> 1U) ^ ((value & 1U) != 0 ? kPolynomial : 0U);
                table.at(i) = value;
            }
            return table;
        }

        constexpr std::array<std::uint32_t, 256> kChecksums = checksumTable();

        std::uint32_t checksumOf(std::string_view bytes)
        {
            return ~std::accumulate(bytes.begin(), bytes.end(), ~0U, [](std::uint32_t sum, char c) { return kChecksums.at((sum ^ static_cast<unsigned char>(c)) & 0xffU) ^ (sum >> 8U); });
        }

        // The product of two polynomials, less the multiples of CRC-32's.
        std::uint32_t product(std::uint32_t a, std::uint32_t b)
        {
            std::uint32_t result = 0;
            for (std::uint32_t power = kOne; power != 0; power >>= 1U)
            {
                if ((a & power) != 0)
                    result ^= b;
                b = (b >> 1U) ^ ((b & 1U) != 0 ? kPolynomial : 0U);
            }
            return result;
        }

        // The checksum of one piece followed by another: that of the first, moved by the size of the second.
        std::uint32_t joined(std::uint32_t first, std::uint32_t second, std::uint64_t size)
        {
            std::uint32_t moved = kOne;
            std::uint32_t step  = kOne >> 8U; // x^8: a byte
            for (; size > 0; size >>= 1U)
            {
                if ((size & 1U) != 0)
                    moved = product(moved, step);
                step = product(step, step);
            }
            return product(moved, first) ^ second;
        }

        // Numbers as zip has them: the lowest byte first.
        class Record
        {
          public:
            explicit Record(std::uint32_t signature)
            {
                number32(signature);
            }

            Record& number16(std::size_t value)
            {
                return number(value, 2);
            }

            Record& number32(std::uint64_t value)
            {
                return number(value, 4);
            }

            Record& text(std::string_view value)
            {
                bytes_ += value;
                return *this;
            }

            [[nodiscard]] const std::string& bytes() const noexcept
            {
                return bytes_;
            }

          private:
            Record& number(std::uint64_t value, unsigned size)
            {
                for (unsigned i = 0; i < size; ++i)
                    bytes_.push_back(static_cast<char>(static_cast<unsigned char>((value >> (8U * i)) & 0xffU)));
                return *this;
            }

            std::string bytes_;
        };
    } // namespace

    ZipWriter::ZipWriter(std::ostream& out)
        : out_(&out)
    { }

    void ZipWriter::add(std::string_view name, std::string_view bytes)
    {
        begin(name);
        write(bytes);
        end();
    }

    void ZipWriter::begin(std::string_view name)
    {
        entries_.push_back({std::string(name), at_});
        // The sizes are only known at the end, which comes back to write them.
        put(Record(0x04034b50U).number16(kVersion).number16(kUtf8Names).number16(kDeflate).number16(0).number16(kDate).number32(0).number32(0).number32(0).number16(name.size()).number16(0).text(name).bytes());
    }

    void ZipWriter::write(std::string_view bytes)
    {
        append(pieceOf(bytes, false));
    }

    void ZipWriter::write(std::size_t pieces, const std::function<std::string(std::size_t)>& piece, const ParallelFor& parallelFor)
    {
        for (std::size_t first = 0; first < pieces; first += kBatch)
        {
            std::vector<Piece> batch(std::min(kBatch, pieces - first));
            parallelFor(0, batch.size(), [&](std::size_t i) { batch[i] = pieceOf(piece(first + i), false); });
            for (const auto& each : batch)
                append(each);
        }
    }

    void ZipWriter::end()
    {
        constexpr std::uint64_t kLargest = std::numeric_limits<std::uint32_t>::max();
        append(pieceOf({}, true));
        const Entry& entry = entries_.back();
        if (entry.size > kLargest || at_ > kLargest)
            throw std::length_error("a zip archive holds no more than 4 GB");
        constexpr std::uint64_t kSizes = 14; // where they are in what begin() wrote
        out_->seekp(static_cast<std::streamoff>(entry.at + kSizes));
        const std::string sizes = Record(entry.checksum).number32(entry.compressed).number32(entry.size).bytes();
        out_->write(sizes.data(), static_cast<std::streamsize>(sizes.size()));
        out_->seekp(static_cast<std::streamoff>(at_));
    }

    void ZipWriter::finish()
    {
        const std::uint64_t start = at_;
        for (const auto& entry : entries_)
            put(Record(0x02014b50U).number16(kVersion).number16(kVersion).number16(kUtf8Names).number16(kDeflate).number16(0).number16(kDate).number32(entry.checksum).number32(entry.compressed).number32(entry.size).number16(entry.name.size()).number16(0).number16(0).number16(0).number16(0).number32(0).number32(entry.at).text(entry.name).bytes());
        put(Record(0x06054b50U).number16(0).number16(0).number16(entries_.size()).number16(entries_.size()).number32(at_ - start).number32(start).number16(0).bytes());
    }

    ZipWriter::Piece ZipWriter::pieceOf(std::string_view bytes, bool isLast)
    {
        const std::vector<std::uint8_t> copied(bytes.begin(), bytes.end());
        return {compressPiece(copied, isLast), bytes.size(), checksumOf(bytes)};
    }

    void ZipWriter::append(const Piece& piece)
    {
        Entry& entry   = entries_.back();
        entry.checksum = joined(entry.checksum, piece.checksum, piece.size);
        entry.size += piece.size;
        entry.compressed += piece.bytes.size();
        put(std::string(piece.bytes.begin(), piece.bytes.end()));
    }

    void ZipWriter::put(const std::string& bytes)
    {
        out_->write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        at_ += bytes.size();
    }
} // namespace rendering::document
