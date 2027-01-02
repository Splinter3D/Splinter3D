#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace application::service
{
    /** @brief A colour as screens and 3MF files have it: red, green, blue (sRGB). */
    struct Rgb
    {
        std::uint8_t red   = 0;
        std::uint8_t green = 0;
        std::uint8_t blue  = 0;

        friend auto operator<=>(const Rgb&, const Rgb&) = default;
    };

    /** @brief "#RRGGBB". */
    [[nodiscard]] std::string hexOf(const Rgb& colour);
    /** @brief The colour "#RRGGBB" (or without the #) is; nothing if it is anything else. */
    [[nodiscard]] std::optional<Rgb> rgbOf(std::string_view hex);

    /** @brief The place of the colour that looks the most like another, of some. */
    [[nodiscard]] std::size_t nearestOf(const std::vector<Rgb>& colours, const Rgb& colour);

    /// What a model is made of where nothing was painted: the brand's orange.
    inline constexpr Rgb kUnpainted{0xf9, 0xa3, 0x39};

    /// The colours the paint tool offers, as common filaments.
    inline constexpr std::array<Rgb, 10> kPaintColours{{
        {0xf5, 0xf5, 0xf5}, // white
        {0x1e, 0x1e, 0x22}, // black
        {0x8c, 0x92, 0x9c}, // grey
        {0xe5, 0x39, 0x35}, // red
        {0xf9, 0xa3, 0x39}, // orange
        {0xfd, 0xd8, 0x35}, // yellow
        {0x43, 0xa0, 0x47}, // green
        {0x1e, 0x88, 0xe5}, // blue
        {0x8e, 0x24, 0xaa}, // purple
        {0x79, 0x55, 0x48}, // brown
    }};

    /**
     * @brief The colour of each triangle of a mesh. A value: with() gives
     * another and leaves this one as it is, so undo can keep them.
     *
     * Triangles go by chunks shared between copies: a stroke on a model of
     * millions of triangles costs the few chunks it touches.
     */
    class Paint
    {
      public:
        /// At most this many colours on a model (a byte tells them apart, 0 is none).
        static constexpr std::size_t kMostColours = 255;

        /** @brief Nothing painted, on a mesh of that many triangles. */
        explicit Paint(std::size_t triangles);
        /** @brief Every triangle in one colour. */
        Paint(std::size_t triangles, const Rgb& colour);
        /** @brief From the number of a colour for each triangle: 0 for none, else its place in colours, plus one. */
        Paint(const std::vector<std::uint8_t>& numbers, std::vector<Rgb> colours);

        [[nodiscard]] std::size_t size() const noexcept;
        /** @brief Whether no triangle has a colour. */
        [[nodiscard]] bool isEmpty() const noexcept;

        /** @brief The number of a triangle's colour: 0 for none, else its place in colours(), plus one. */
        [[nodiscard]] std::uint8_t            numberAt(std::size_t triangle) const;
        [[nodiscard]] std::optional<Rgb>      at(std::size_t triangle) const;
        [[nodiscard]] const std::vector<Rgb>& colours() const noexcept;
        /** @brief How many triangles have each colour; the first is how many have none. */
        [[nodiscard]] std::vector<std::size_t> counts() const;

        /** @brief What it is painted most, by triangles, if all of it is painted: nothing if any is not. */
        [[nodiscard]] std::optional<Rgb> overall() const;

        /** @brief This, with these triangles in a colour (or none). The nearest there is once there are kMostColours. */
        [[nodiscard]] Paint with(const std::vector<std::uint32_t>& triangles, const std::optional<Rgb>& colour) const;

        /** @brief This, where triangle i is what sources[i] is now: for a mesh whose triangles were split or reordered. */
        [[nodiscard]] Paint following(const std::vector<std::uint32_t>& sources) const;

        /** @brief This, with more triangles at the end: pieces of these ones, in their colours. */
        [[nodiscard]] Paint grown(const std::vector<std::uint32_t>& sources) const;

        /** @brief This, and the other where this has none. They have as many triangles. */
        [[nodiscard]] Paint over(const Paint& other) const;

        friend bool operator==(const Paint& a, const Paint& b);

      private:
        using Chunk = std::vector<std::uint8_t>;

        [[nodiscard]] std::uint8_t numberOf(const Rgb& colour);

        std::size_t                               size_ = 0;
        std::vector<std::shared_ptr<const Chunk>> chunks_; // null: nothing painted in it
        std::vector<Rgb>                          colours_;
    };

    /** @brief What a click of the paint tool colours. */
    enum class PaintReach : std::uint8_t
    {
        Brush, ///< under a round brush, as it is dragged
        Face,  ///< everything up to an edge
        Model, ///< the whole model
    };

    struct PaintTool
    {
        PaintReach         reach    = PaintReach::Brush;
        std::optional<Rgb> colour   = kPaintColours[3]; ///< none: takes the paint off
        double             diameter = 10.0;             ///< of the brush, mm
    };
} // namespace application::service
