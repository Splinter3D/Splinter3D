#pragma once

#include "geometry/section/math.hpp"
#include "rendering/renderer/color.hpp"
#include "rendering/renderer/illustrator.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

/**
 * @file pdf.hpp
 * @brief Writes PDF documents: shapes, pictures and text on pages.
 *
 * Text uses two of the fonts every PDF reader has (Helvetica, plain and
 * bold), so documents carry none. They have the letters of western European
 * languages: any other is shown as "?".
 */

namespace rendering::document
{
    /** @brief A place on a page, mm from its top left corner. */
    using Point = geometry::section::Vec2;

    struct Rectangle
    {
        double x      = 0.0;
        double y      = 0.0;
        double width  = 0.0;
        double height = 0.0;

        [[nodiscard]] constexpr Point center() const noexcept
        {
            return {x + width / 2.0, y + height / 2.0};
        }

        /** @brief The same, smaller by that much on every side. */
        [[nodiscard]] constexpr Rectangle inside(double margin) const noexcept
        {
            return {x + margin, y + margin, width - 2.0 * margin, height - 2.0 * margin};
        }
    };

    /** @brief How a shape is painted. */
    struct Paint
    {
        std::optional<renderer::Color> fill;
        std::optional<renderer::Color> line;
        double                         lineWidth = 0.3; // mm
    };

    enum class Align : std::uint8_t
    {
        Left,
        Center,
        Right,
    };

    struct TextStyle
    {
        double          size = 10.0; // points
        bool            bold = false;
        renderer::Color color{0, 0, 0};
        Align           align = Align::Left; // what the place given is of the text
    };

    /** @brief How wide a line of UTF-8 text is, mm. */
    [[nodiscard]] double textWidth(std::string_view text, const TextStyle& style);

    /** @brief The text, cut and ended with an ellipsis if it is wider than that. */
    [[nodiscard]] std::string shortened(std::string_view text, const TextStyle& style, double width);

    /** @brief The text in lines no wider than that, cut between words where it can. */
    [[nodiscard]] std::vector<std::string> wrapped(std::string_view text, const TextStyle& style, double width);

    /** @brief One page. Pages are independent: they can be drawn at the same time on several threads. */
    class Page
    {
      public:
        Page(double width, double height); // mm

        void rectangle(const Rectangle& where, const Paint& paint, double cornerRadius = 0.0);
        void circle(const Point& center, double radius, const Paint& paint);
        void polygon(std::span<const Point> points, const Paint& paint);
        void line(const Point& from, const Point& to, const renderer::Color& ink, double width);
        /** @brief One line of UTF-8 text; `at` is on its baseline. */
        void text(const Point& at, std::string_view words, const TextStyle& style);
        /** @brief A picture, stretched to that place. */
        void picture(const Rectangle& where, const Image& image);

      private:
        struct Embedded
        {
            std::size_t               width  = 0;
            std::size_t               height = 0;
            std::vector<std::uint8_t> bytes; // compressed
        };

        void paintPath(const Paint& paint);
        // The page is drawn from its bottom left corner, in points.
        [[nodiscard]] std::string place(const Point& p) const;

        double                width_;
        double                height_;
        std::string           drawing_;
        std::vector<Embedded> pictures_;

        friend std::string toPdf(std::span<const Page> pages, std::string_view title);
    };

    /**
     * @brief The document, as the bytes of a PDF file. The same pages always
     * give the same file: it has no date in it.
     */
    [[nodiscard]] std::string toPdf(std::span<const Page> pages, std::string_view title);
} // namespace rendering::document
