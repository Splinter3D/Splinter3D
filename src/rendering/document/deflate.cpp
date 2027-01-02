#include "rendering/document/deflate.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <functional>
#include <queue>
#include <utility>

namespace rendering::document
{
    namespace
    {
        constexpr std::size_t kWindow    = 32'768; // how far back a repetition may be
        constexpr std::size_t kShortest  = 3;
        constexpr std::size_t kLongest   = 258;
        constexpr std::size_t kTries     = 24;     // earlier places looked at for each repetition
        constexpr std::size_t kBlock     = 60'000; // symbols that share a set of codes
        constexpr std::size_t kEnd       = 256;    // the symbol that closes a block
        constexpr std::size_t kLiterals  = 286;
        constexpr std::size_t kDistances = 30;

        // A repetition is written as a symbol for a range of lengths, or of distances, and which one it is in a few bits.
        struct Range
        {
            std::uint16_t first;
            std::uint8_t  bits;
        };

        constexpr std::array<Range, 29>         kLengths{{{3, 0}, {4, 0}, {5, 0}, {6, 0}, {7, 0}, {8, 0}, {9, 0}, {10, 0}, {11, 1}, {13, 1}, {15, 1}, {17, 1}, {19, 2}, {23, 2}, {27, 2}, {31, 2}, {35, 3}, {43, 3}, {51, 3}, {59, 3}, {67, 4}, {83, 4}, {99, 4}, {115, 4}, {131, 5}, {163, 5}, {195, 5}, {227, 5}, {258, 0}}};
        constexpr std::array<Range, kDistances> kDistanceRanges{{{1, 0}, {2, 0}, {3, 0}, {4, 0}, {5, 1}, {7, 1}, {9, 2}, {13, 2}, {17, 3}, {25, 3}, {33, 4}, {49, 4}, {65, 5}, {97, 5}, {129, 6}, {193, 6}, {257, 7}, {385, 7}, {513, 8}, {769, 8}, {1025, 9}, {1537, 9}, {2049, 10}, {3073, 10}, {4097, 11}, {6145, 11}, {8193, 12}, {12289, 12}, {16385, 13}, {24577, 13}}};

        template <std::size_t N>
        std::size_t rangeOf(const std::array<Range, N>& ranges, std::size_t value)
        {
            const auto after = std::ranges::upper_bound(ranges, value, {}, [](const Range& r) { return static_cast<std::size_t>(r.first); });
            return static_cast<std::size_t>(after - ranges.begin()) - 1;
        }

        class BitWriter
        {
          public:
            explicit BitWriter(std::vector<std::uint8_t>& out)
                : out_(&out)
            { }

            void put(std::uint32_t value, unsigned bits)
            {
                held_ |= static_cast<std::uint64_t>(value) << count_;
                count_ += bits;
                for (; count_ >= 8; count_ -= 8)
                {
                    out_->push_back(static_cast<std::uint8_t>(held_ & 0xffU));
                    held_ >>= 8U;
                }
            }

            void finishByte()
            {
                if (count_ > 0)
                    put(0, 8 - count_);
            }

          private:
            std::vector<std::uint8_t>* out_;
            std::uint64_t              held_  = 0;
            unsigned                   count_ = 0;
        };

        // A code for each symbol: the more frequent, the shorter.
        struct Codes
        {
            std::vector<std::uint8_t>  lengths; // 0: not used
            std::vector<std::uint16_t> codes;   // first bit lowest

            void put(BitWriter& bits, std::size_t symbol) const
            {
                bits.put(codes[symbol], lengths[symbol]);
            }
        };

        // Huffman's: the two rarest are joined until one is left. Returns the longest code.
        unsigned lengthsOf(const std::vector<std::uint32_t>& counts, std::vector<std::uint8_t>& lengths)
        {
            using Entry = std::pair<std::uint64_t, std::size_t>; // count, node
            std::priority_queue<Entry, std::vector<Entry>, std::greater<>> rarest;
            std::vector<std::size_t>                                       parent(counts.size(), 0);
            for (std::size_t s = 0; s < counts.size(); ++s)
                if (counts[s] > 0)
                    rarest.emplace(counts[s], s);
            lengths.assign(counts.size(), 0);
            if (rarest.empty())
                return 0;
            if (rarest.size() == 1)
            {
                lengths[rarest.top().second] = 1;
                return 1;
            }
            while (rarest.size() > 1)
            {
                const Entry a = rarest.top();
                rarest.pop();
                const Entry b = rarest.top();
                rarest.pop();
                parent[a.second] = parent[b.second] = parent.size();
                rarest.emplace(a.first + b.first, parent.size());
                parent.push_back(0);
            }
            const std::size_t     root = parent.size() - 1;
            std::vector<unsigned> depth(parent.size(), 0);
            unsigned              longest = 0;
            for (std::size_t node = root; node-- > 0;)
                if (node >= counts.size() || counts[node] > 0)
                {
                    depth[node] = depth[parent[node]] + 1;
                    if (node < counts.size())
                    {
                        lengths[node] = static_cast<std::uint8_t>(std::min(depth[node], 255U));
                        longest       = std::max(longest, depth[node]);
                    }
                }
            return longest;
        }

        Codes codesFor(std::vector<std::uint32_t> counts, unsigned limit)
        {
            Codes result;
            while (lengthsOf(counts, result.lengths) > limit) // evens the counts out until codes are short enough
                std::ranges::transform(counts, counts.begin(), [](std::uint32_t count) { return count > 0 ? count / 2 + 1 : 0U; });

            // Codes of one length follow each other, in the order of the symbols.
            std::vector<std::uint32_t> next(limit + 2, 0);
            for (const auto length : result.lengths)
                if (length > 0)
                    ++next[length + 1U];
            for (std::size_t length = 1; length < next.size(); ++length)
                next[length] = (next[length] + next[length - 1]) << 1U;
            result.codes.assign(result.lengths.size(), 0);
            for (std::size_t s = 0; s < result.lengths.size(); ++s)
            {
                std::uint32_t code = result.lengths[s] > 0 ? next[result.lengths[s]]++ : 0;
                for (unsigned bit = 0; bit < result.lengths[s]; ++bit, code >>= 1U)
                    result.codes[s] = static_cast<std::uint16_t>((static_cast<std::uint32_t>(result.codes[s]) << 1U) | (code & 1U));
            }
            return result;
        }

        // A byte (length 0), or a repetition.
        struct Token
        {
            std::uint16_t length   = 0;
            std::uint16_t distance = 0; // 1 less: 32768 fits
            std::uint8_t  byte     = 0;
        };

        struct Run
        {
            std::uint8_t symbol = 0; // a length; or 16: the last one 3 to 6 times more, 17: 3 to 10 zeros, 18: 11 to 138
            std::uint8_t more   = 0;
            std::uint8_t bits   = 0;
        };

        // The lengths of codes, runs of the same one shortened.
        std::vector<Run> runsOf(std::span<const std::uint8_t> lengths)
        {
            std::vector<Run> runs;
            for (std::size_t i = 0; i < lengths.size();)
            {
                std::size_t same = 1;
                while (i + same < lengths.size() && lengths[i + same] == lengths[i])
                    ++same;
                if (lengths[i] == 0 && same >= 3)
                {
                    same = std::min<std::size_t>(same, 138);
                    runs.push_back(same <= 10 ? Run{17, static_cast<std::uint8_t>(same - 3), 3} : Run{18, static_cast<std::uint8_t>(same - 11), 7});
                }
                else if (same >= 4)
                {
                    same = std::min<std::size_t>(same, 7);
                    runs.push_back({lengths[i]});
                    runs.push_back({16, static_cast<std::uint8_t>(same - 4), 2});
                }
                else
                {
                    same = 1;
                    runs.push_back({lengths[i]});
                }
                i += same;
            }
            return runs;
        }

        // The two sets of codes of a block: their lengths are enough to tell them.
        void writeCodes(BitWriter& bits, const Codes& literals, const Codes& distances)
        {
            std::vector<std::uint8_t> lengths = literals.lengths;
            lengths.insert(lengths.end(), distances.lengths.begin(), distances.lengths.end());
            const auto                 runs = runsOf(lengths);
            std::vector<std::uint32_t> runCounts(19, 0);
            for (const auto& run : runs)
                ++runCounts[run.symbol];
            const Codes runCodes = codesFor(std::move(runCounts), 7);

            constexpr std::array<std::uint8_t, 19> kOrder{16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
            bits.put(static_cast<std::uint32_t>(kLiterals - 257), 5);
            bits.put(static_cast<std::uint32_t>(kDistances - 1), 5);
            bits.put(static_cast<std::uint32_t>(kOrder.size() - 4), 4);
            for (const auto symbol : kOrder)
                bits.put(runCodes.lengths[symbol], 3);
            for (const auto& run : runs)
            {
                runCodes.put(bits, run.symbol);
                bits.put(run.more, run.bits);
            }
        }

        void writeToken(BitWriter& bits, const Token& token, const Codes& literals, const Codes& distances)
        {
            if (token.length == 0)
            {
                literals.put(bits, token.byte);
                return;
            }
            const std::size_t length = rangeOf(kLengths, token.length);
            literals.put(bits, kEnd + 1 + length);
            bits.put(static_cast<std::uint32_t>(token.length - kLengths[length].first), kLengths[length].bits);
            const std::size_t distance = rangeOf(kDistanceRanges, token.distance + 1U);
            distances.put(bits, distance);
            bits.put(static_cast<std::uint32_t>(token.distance + 1 - kDistanceRanges[distance].first), kDistanceRanges[distance].bits);
        }

        void writeBlock(BitWriter& bits, std::span<const Token> tokens, bool last)
        {
            std::vector<std::uint32_t> literalCounts(kLiterals, 0);
            std::vector<std::uint32_t> distanceCounts(kDistances, 0);
            literalCounts[kEnd] = 1;
            for (const auto& token : tokens)
                if (token.length == 0)
                    ++literalCounts[token.byte];
                else
                {
                    ++literalCounts[kEnd + 1 + rangeOf(kLengths, token.length)];
                    ++distanceCounts[rangeOf(kDistanceRanges, token.distance + 1U)];
                }
            const Codes literals  = codesFor(std::move(literalCounts), 15);
            const Codes distances = codesFor(std::move(distanceCounts), 15);

            bits.put(last ? 1 : 0, 1);
            bits.put(2, 2); // with its own codes
            writeCodes(bits, literals, distances);
            for (const auto& token : tokens)
                writeToken(bits, token, literals, distances);
            literals.put(bits, kEnd);
        }

        // What was seen of some bytes up to a place, and where.
        class Window
        {
          public:
            struct Match
            {
                std::size_t length   = 0;
                std::size_t distance = 0;
            };

            explicit Window(std::span<const std::uint8_t> bytes)
                : bytes_(bytes)
                , latest_(kHashes, kNowhere)
                , before_(kWindow, kNowhere)
            { }

            // The longest repetition found of what starts at i.
            [[nodiscard]] Match longestAt(std::size_t i) const
            {
                Match             best;
                const std::size_t most = std::min(kLongest, bytes_.size() - i);
                if (most < kShortest)
                    return best;
                std::size_t from = latest_[hashAt(i)];
                for (std::size_t tried = 0; tried < kTries && from != kNowhere && i - from <= kWindow && best.length < most; ++tried)
                {
                    std::size_t same = 0;
                    while (same < most && bytes_[from + same] == bytes_[i + same])
                        ++same;
                    if (same > best.length)
                        best = {same, i - from};
                    const std::size_t earlier = before_[from % kWindow];
                    if (earlier != kNowhere && earlier >= from)
                        break; // written over since
                    from = earlier;
                }
                return best;
            }

            void remember(std::size_t i)
            {
                if (i + kShortest > bytes_.size())
                    return;
                auto& last           = latest_[hashAt(i)];
                before_[i % kWindow] = last;
                last                 = i;
            }

          private:
            static constexpr auto        kNowhere = static_cast<std::size_t>(-1);
            static constexpr std::size_t kHashes  = 32'768;

            [[nodiscard]] std::size_t hashAt(std::size_t i) const
            {
                return ((static_cast<std::size_t>(bytes_[i]) << 10U) ^ (static_cast<std::size_t>(bytes_[i + 1]) << 5U) ^ static_cast<std::size_t>(bytes_[i + 2])) % kHashes;
            }

            std::span<const std::uint8_t> bytes_;
            std::vector<std::size_t>      latest_; // where three bytes were last seen
            std::vector<std::size_t>      before_; // and the time before that, by position
        };

        // Bytes that were already seen in the window become repetitions.
        std::vector<Token> tokensOf(std::span<const std::uint8_t> bytes)
        {
            Window             window(bytes);
            std::vector<Token> tokens;
            for (std::size_t i = 0; i < bytes.size();)
            {
                auto [length, distance] = window.longestAt(i);
                if (length < kShortest)
                {
                    tokens.push_back({.length = 0, .distance = 0, .byte = bytes[i]});
                    length = 1;
                }
                else
                    tokens.push_back({static_cast<std::uint16_t>(length), static_cast<std::uint16_t>(distance - 1), 0});
                for (const std::size_t end = i + length; i < end; ++i)
                    window.remember(i);
            }
            return tokens;
        }

        void writeBlocks(BitWriter& bits, std::span<const std::uint8_t> bytes, bool isLast)
        {
            const auto  tokens = tokensOf(bytes);
            std::size_t first  = 0;
            for (bool isDone = false; !isDone;) // a block even if there is nothing
            {
                const std::size_t count = std::min(kBlock, tokens.size() - first);
                isDone                  = first + count == tokens.size();
                writeBlock(bits, std::span(tokens).subspan(first, count), isLast && isDone);
                first += count;
            }
        }

        std::uint32_t checksum(std::span<const std::uint8_t> bytes)
        {
            std::uint32_t a = 1;
            std::uint32_t b = 0;
            for (std::size_t i = 0; i < bytes.size();)
            {
                for (const std::size_t end = std::min(i + 5552, bytes.size()); i < end; ++i) // as many as can't overflow
                {
                    a += bytes[i];
                    b += a;
                }
                a %= 65'521U;
                b %= 65'521U;
            }
            return (b << 16U) | a;
        }
    } // namespace

    std::vector<std::uint8_t> compress(std::span<const std::uint8_t> bytes)
    {
        std::vector<std::uint8_t> result{0x78, 0x9c};
        BitWriter                 bits(result);
        writeBlocks(bits, bytes, true);
        bits.finishByte();
        const std::uint32_t sum = checksum(bytes);
        for (const unsigned shift : {24U, 16U, 8U, 0U})
            result.push_back(static_cast<std::uint8_t>((sum >> shift) & 0xffU));
        return result;
    }

    std::vector<std::uint8_t> compressPiece(std::span<const std::uint8_t> bytes, bool isLast)
    {
        std::vector<std::uint8_t> result;
        BitWriter                 bits(result);
        writeBlocks(bits, bytes, isLast);
        if (isLast)
        {
            bits.finishByte();
            return result;
        }
        // An empty block of bytes as they are, which start at a whole byte: so does what follows.
        bits.put(0, 3);
        bits.finishByte();
        result.insert(result.end(), {0x00, 0x00, 0xff, 0xff});
        return result;
    }
} // namespace rendering::document
