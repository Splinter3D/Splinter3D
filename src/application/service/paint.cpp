#include "paint.hpp"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <limits>
#include <numeric>
#include <utility>

namespace application::service
{
    namespace
    {
        constexpr std::size_t kChunk = 1U << 14U;

        std::size_t chunksOf(std::size_t triangles)
        {
            return (triangles + kChunk - 1) / kChunk;
        }

        int apart(const Rgb& a, const Rgb& b)
        {
            const auto square = [](int value) { return value * value; };
            return square(a.red - b.red) + square(a.green - b.green) + square(a.blue - b.blue);
        }
    } // namespace

    std::string hexOf(const Rgb& colour)
    {
        std::array<char, 8> text{};
        (void) std::snprintf(text.data(), text.size(), "#%02X%02X%02X", colour.red, colour.green, colour.blue);
        return text.data();
    }

    std::size_t nearestOf(const std::vector<Rgb>& colours, const Rgb& colour)
    {
        const auto nearest = std::ranges::min_element(colours, {}, [&](const Rgb& known) { return apart(known, colour); });
        return static_cast<std::size_t>(nearest - colours.begin());
    }

    std::optional<Rgb> rgbOf(std::string_view hex)
    {
        if (hex.starts_with('#'))
            hex.remove_prefix(1);
        unsigned value            = 0;
        const auto [last, failed] = std::from_chars(hex.data(), hex.data() + hex.size(), value, 16);
        if (hex.size() != 6 || failed != std::errc() || last != hex.data() + hex.size())
            return std::nullopt;
        return Rgb{static_cast<std::uint8_t>(value >> 16U), static_cast<std::uint8_t>((value >> 8U) & 0xffU), static_cast<std::uint8_t>(value & 0xffU)};
    }

    Paint::Paint(std::size_t triangles)
        : size_(triangles), chunks_(chunksOf(triangles))
    { }

    Paint::Paint(std::size_t triangles, const Rgb& colour)
        : size_(triangles), chunks_(chunksOf(triangles), std::make_shared<const Chunk>(kChunk, std::uint8_t{1})), colours_{colour}
    { }

    Paint::Paint(const std::vector<std::uint8_t>& numbers, std::vector<Rgb> colours)
        : size_(numbers.size()), chunks_(chunksOf(numbers.size())), colours_(std::move(colours))
    {
        for (std::size_t i = 0; i < chunks_.size(); ++i)
        {
            const auto from = numbers.begin() + static_cast<std::ptrdiff_t>(i * kChunk);
            const auto to   = numbers.begin() + static_cast<std::ptrdiff_t>(std::min(size_, (i + 1) * kChunk));
            if (std::any_of(from, to, [](std::uint8_t number) { return number != 0; }))
            {
                auto chunk = std::make_shared<Chunk>(from, to);
                chunk->resize(kChunk);
                chunks_[i] = std::move(chunk);
            }
        }
    }

    std::size_t Paint::size() const noexcept
    {
        return size_;
    }

    bool Paint::isEmpty() const noexcept
    {
        return std::ranges::all_of(chunks_, [](const auto& chunk) { return chunk == nullptr; });
    }

    std::uint8_t Paint::numberAt(std::size_t triangle) const
    {
        const auto& chunk = chunks_[triangle / kChunk];
        return chunk != nullptr ? (*chunk)[triangle % kChunk] : std::uint8_t{0};
    }

    std::optional<Rgb> Paint::at(std::size_t triangle) const
    {
        const std::uint8_t number = numberAt(triangle);
        return number != 0 ? std::optional(colours_[number - 1U]) : std::nullopt;
    }

    const std::vector<Rgb>& Paint::colours() const noexcept
    {
        return colours_;
    }

    std::vector<std::size_t> Paint::counts() const
    {
        std::vector<std::size_t> counts(colours_.size() + 1);
        for (std::size_t i = 0; i < chunks_.size(); ++i)
        {
            const std::size_t count = std::min(size_, (i + 1) * kChunk) - i * kChunk;
            if (chunks_[i] == nullptr)
                counts[0] += count;
            else
                std::for_each_n(chunks_[i]->begin(), count, [&](std::uint8_t number) { ++counts[number]; });
        }
        return counts;
    }

    std::uint8_t Paint::numberOf(const Rgb& colour)
    {
        auto found = std::ranges::find(colours_, colour);
        if (found == colours_.end() && colours_.size() < kMostColours)
            found = colours_.insert(colours_.end(), colour);
        else if (found == colours_.end())
            return static_cast<std::uint8_t>(nearestOf(colours_, colour) + 1);
        return static_cast<std::uint8_t>(found - colours_.begin() + 1);
    }

    std::optional<Rgb> Paint::overall() const
    {
        const auto count = counts();
        if (count.front() > 0 || colours_.empty())
            return std::nullopt;
        return colours_[static_cast<std::size_t>(std::ranges::max_element(count) - count.begin()) - 1];
    }

    Paint Paint::with(const std::vector<std::uint32_t>& triangles, const std::optional<Rgb>& colour) const
    {
        Paint                               painted = *this;
        const std::uint8_t                  number  = colour ? painted.numberOf(*colour) : std::uint8_t{0};
        std::vector<std::shared_ptr<Chunk>> changed(chunks_.size());
        for (const std::uint32_t triangle : triangles)
        {
            auto& chunk = changed[triangle / kChunk];
            if (chunk == nullptr)
            {
                const auto& before = chunks_[triangle / kChunk];
                chunk              = before != nullptr ? std::make_shared<Chunk>(*before) : std::make_shared<Chunk>(kChunk);
            }
            (*chunk)[triangle % kChunk] = number;
        }
        for (std::size_t i = 0; i < changed.size(); ++i)
            if (changed[i] != nullptr)
            {
                const bool isBlank = std::ranges::all_of(*changed[i], [](std::uint8_t each) { return each == 0; });
                painted.chunks_[i] = isBlank ? nullptr : std::shared_ptr<const Chunk>(std::move(changed[i]));
            }
        return painted;
    }

    Paint Paint::following(const std::vector<std::uint32_t>& sources) const
    {
        std::vector<std::uint8_t> numbers(sources.size());
        std::ranges::transform(sources, numbers.begin(), [this](std::uint32_t source) { return source < size_ ? numberAt(source) : std::uint8_t{0}; });
        return {numbers, colours_};
    }

    Paint Paint::grown(const std::vector<std::uint32_t>& sources) const
    {
        if (sources.empty())
            return *this;
        Paint grown = *this;
        grown.size_ = size_ + sources.size();
        grown.chunks_.resize(chunksOf(grown.size_));
        std::shared_ptr<Chunk> chunk; // the one being written
        std::size_t            place = grown.chunks_.size();
        for (std::size_t i = 0; i < sources.size(); ++i)
        {
            const std::uint8_t number = numberAt(sources[i]);
            const std::size_t  piece  = size_ + i;
            if (number == 0)
                continue; // what is past the end has none
            if (piece / kChunk != place)
            {
                place       = piece / kChunk;
                auto& there = grown.chunks_[place];
                chunk       = there != nullptr ? std::make_shared<Chunk>(*there) : std::make_shared<Chunk>(kChunk);
                there       = chunk;
            }
            (*chunk)[piece % kChunk] = number;
        }
        return grown;
    }

    Paint Paint::over(const Paint& other) const
    {
        if (isEmpty())
            return other;
        Paint both = *this;
        for (std::size_t i = 0; i < chunks_.size(); ++i)
        {
            if (other.chunks_[i] == nullptr)
                continue;
            auto chunk = chunks_[i] != nullptr ? std::make_shared<Chunk>(*chunks_[i]) : std::make_shared<Chunk>(kChunk);
            for (std::size_t each = 0; each < kChunk; ++each)
                if (const std::uint8_t number = (*other.chunks_[i])[each]; (*chunk)[each] == 0 && number != 0)
                    (*chunk)[each] = both.numberOf(other.colours_[number - 1U]);
            both.chunks_[i] = std::move(chunk);
        }
        return both;
    }

    bool operator==(const Paint& a, const Paint& b)
    {
        if (a.size_ != b.size_)
            return false;
        for (std::size_t triangle = 0; triangle < a.size_; ++triangle)
            if (a.at(triangle) != b.at(triangle))
                return false;
        return true;
    }
} // namespace application::service
