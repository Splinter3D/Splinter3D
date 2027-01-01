#include "rendering/document/pdf.hpp"

#include "rendering/document/deflate.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <numbers>
#include <numeric>
#include <optional>
#include <utility>

namespace rendering::document
{
    namespace
    {
        constexpr double kPoint = 25.4 / 72.0; // mm

        // How wide letters are, in thousandths of the size, from the space on: as Adobe publishes them.
        constexpr std::array<std::uint16_t, 224> kPlainWidths{
            278, 278, 355, 556, 556, 889, 667, 191, 333, 333, 389, 584, 278, 333, 278, 278,
            556, 556, 556, 556, 556, 556, 556, 556, 556, 556, 278, 278, 584, 584, 584, 556,
            1015, 667, 667, 722, 722, 667, 611, 778, 722, 278, 500, 667, 556, 833, 722, 778,
            667, 778, 722, 667, 611, 722, 667, 944, 667, 667, 611, 278, 278, 278, 469, 556,
            333, 556, 556, 500, 556, 556, 278, 556, 556, 222, 222, 500, 222, 833, 556, 556,
            556, 556, 333, 500, 278, 556, 500, 722, 500, 500, 500, 334, 260, 334, 584, 350,
            556, 350, 222, 556, 333, 1000, 556, 556, 333, 1000, 667, 333, 1000, 350, 611, 350,
            350, 222, 222, 333, 333, 350, 556, 1000, 333, 1000, 500, 333, 944, 350, 500, 667,
            278, 333, 556, 556, 556, 556, 260, 556, 333, 737, 370, 556, 584, 333, 737, 333,
            400, 584, 333, 333, 333, 556, 537, 278, 333, 333, 365, 556, 834, 834, 834, 611,
            667, 667, 667, 667, 667, 667, 1000, 722, 667, 667, 667, 667, 278, 278, 278, 278,
            722, 722, 778, 778, 778, 778, 778, 584, 778, 722, 722, 722, 722, 667, 667, 611,
            556, 556, 556, 556, 556, 556, 889, 500, 556, 556, 556, 556, 278, 278, 278, 278,
            556, 556, 556, 556, 556, 556, 556, 584, 611, 556, 556, 556, 556, 500, 556, 500};
        constexpr std::array<std::uint16_t, 224> kBoldWidths{
            278, 333, 474, 556, 556, 889, 722, 238, 333, 333, 389, 584, 278, 333, 278, 278,
            556, 556, 556, 556, 556, 556, 556, 556, 556, 556, 333, 333, 584, 584, 584, 611,
            975, 722, 722, 722, 722, 667, 611, 778, 722, 278, 556, 722, 611, 833, 722, 778,
            667, 778, 722, 667, 611, 722, 667, 944, 667, 667, 611, 333, 278, 333, 584, 556,
            333, 556, 611, 556, 611, 556, 333, 611, 611, 278, 278, 556, 278, 889, 611, 611,
            611, 611, 389, 556, 333, 611, 556, 778, 556, 556, 500, 389, 280, 389, 584, 350,
            556, 350, 278, 556, 500, 1000, 556, 556, 333, 1000, 667, 333, 1000, 350, 611, 350,
            350, 278, 278, 500, 500, 350, 556, 1000, 333, 1000, 556, 333, 944, 350, 500, 667,
            278, 333, 556, 556, 556, 556, 280, 556, 333, 737, 370, 556, 584, 333, 737, 333,
            400, 584, 333, 333, 333, 611, 556, 278, 333, 333, 365, 556, 834, 834, 834, 611,
            722, 722, 722, 722, 722, 722, 1000, 722, 667, 667, 667, 667, 278, 278, 278, 278,
            722, 722, 778, 778, 778, 778, 778, 584, 778, 722, 722, 722, 722, 667, 667, 611,
            556, 556, 556, 556, 556, 556, 889, 556, 556, 556, 556, 556, 278, 278, 278, 278,
            611, 611, 611, 611, 611, 611, 611, 584, 611, 611, 611, 611, 611, 556, 611, 556};

        // Where the PDF encoding "WinAnsi" is not Unicode: 0x80 to 0x9f; 0 for none.
        constexpr std::array<char32_t, 32> kWindowsLetters{0x20ac, 0, 0x201a, 0x0192, 0x201e, 0x2026, 0x2020, 0x2021, 0x02c6, 0x2030, 0x0160,
                                                           0x2039, 0x0152, 0, 0x017d, 0, 0, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022,
                                                           0x2013, 0x2014, 0x02dc, 0x2122, 0x0161, 0x203a, 0x0153, 0, 0x017e, 0x0178};

        // Whether it is within a character of UTF-8 text, not its start.
        bool isInCharacter(char c)
        {
            return (static_cast<unsigned char>(c) & 0xc0U) == 0x80;
        }

        // How many more bytes a character that starts with that one takes; nothing if none does.
        std::optional<unsigned> moreAfter(unsigned char first)
        {
            if (first < 0x80)
                return 0;
            if (first >= 0xc0 && first < 0xe0)
                return 1;
            if (first >= 0xe0 && first < 0xf0)
                return 2;
            if (first >= 0xf0 && first < 0xf8)
                return 3;
            return std::nullopt;
        }

        // The characters of UTF-8 text; what is not UTF-8 becomes U+FFFD.
        std::u32string charactersOf(std::string_view text)
        {
            constexpr char32_t kBroken = 0xfffd;
            std::u32string     result;
            for (std::size_t i = 0; i < text.size();)
            {
                const auto first = static_cast<unsigned char>(text[i]);
                const auto more  = moreAfter(first);
                ++i;
                if (!more)
                {
                    result.push_back(kBroken);
                    continue;
                }
                char32_t letter = *more == 0 ? static_cast<char32_t>(first) : static_cast<char32_t>(first & (0x3fU >> *more));
                unsigned read   = 0;
                for (; read < *more && i < text.size() && isInCharacter(text[i]); ++read, ++i)
                    letter = (letter << 6U) | (static_cast<unsigned char>(text[i]) & 0x3fU);
                result.push_back(read == *more ? letter : kBroken);
            }
            return result;
        }

        // In the encoding of the fonts.
        std::string encoded(std::string_view text)
        {
            std::string result;
            for (const char32_t letter : charactersOf(text))
            {
                const auto windows = std::ranges::find(kWindowsLetters, letter);
                if ((letter >= 0x20 && letter < 0x7f) || (letter >= 0xa0 && letter <= 0xff))
                    result.push_back(static_cast<char>(static_cast<unsigned char>(letter)));
                else if (letter != 0 && windows != kWindowsLetters.end())
                    result.push_back(static_cast<char>(static_cast<unsigned char>(0x80 + (windows - kWindowsLetters.begin()))));
                else
                    result.push_back('?');
            }
            return result;
        }

        double widthOf(std::string_view inFont, const TextStyle& style)
        {
            const auto& widths = style.bold ? kBoldWidths : kPlainWidths;
            const auto  sum    = std::accumulate(inFont.begin(), inFont.end(), 0U, [&](unsigned before, char c) { return before + widths[static_cast<std::size_t>(static_cast<unsigned char>(c)) - 32U]; });
            return static_cast<double>(sum) / 1000.0 * style.size * kPoint;
        }

        // Three decimals at most, always with a dot: not as the user's language would have it.
        std::string number(double value)
        {
            const long long thousandths = std::llround(value * 1000.0);
            const long long size        = std::llabs(thousandths);
            std::string     result      = (thousandths < 0 ? "-" : "") + std::to_string(size / 1000);
            if (size % 1000 != 0)
            {
                std::string decimals = std::to_string(1000 + size % 1000).substr(1);
                while (decimals.back() == '0')
                    decimals.pop_back();
                result += "." + decimals;
            }
            return result;
        }

        std::string color(const renderer::Color& c)
        {
            const auto part = [](std::uint8_t v) { return number(static_cast<double>(v) / 255.0); };
            return part(c.r) + " " + part(c.g) + " " + part(c.b);
        }

        // As the PNG format does before compressing: each byte less the one on
        // its left, or above, whichever leaves less to write on that row.
        std::vector<std::uint8_t> filtered(const Image& image)
        {
            constexpr std::size_t     kChannels = 3;
            const std::size_t         stride    = image.width * kChannels;
            std::vector<std::uint8_t> result;
            result.reserve((stride + 1) * image.height);
            std::vector<std::uint8_t> left(stride);
            std::vector<std::uint8_t> above(stride);
            const auto                cost = [](const std::vector<std::uint8_t>& row) {
                return std::accumulate(row.begin(), row.end(), std::size_t{0}, [](std::size_t sum, std::uint8_t byte) { return sum + (byte < 128 ? byte : 256U - byte); });
            };
            for (std::size_t y = 0; y < image.height; ++y)
            {
                const std::uint8_t* row = image.rgb.data() + y * stride;
                for (std::size_t x = 0; x < stride; ++x)
                {
                    left[x]  = static_cast<std::uint8_t>(row[x] - (x >= kChannels ? row[x - kChannels] : 0));
                    above[x] = static_cast<std::uint8_t>(row[x] - (y > 0 ? *(row + x - stride) : 0));
                }
                const bool useLeft = cost(left) < cost(above);
                result.push_back(useLeft ? 1 : 2);
                result.insert(result.end(), useLeft ? left.begin() : above.begin(), useLeft ? left.end() : above.end());
            }
            return result;
        }

        std::vector<std::uint8_t> compressed(std::string_view text)
        {
            const std::vector<std::uint8_t> bytes(text.begin(), text.end());
            return compress(bytes);
        }

        // Text outside pages (the title): in UTF-16, which any reader shows in full.
        std::string metadata(std::string_view text)
        {
            constexpr std::string_view kDigits = "0123456789ABCDEF";
            std::string                result  = "<FEFF";
            const auto                 unit    = [&](std::uint32_t value) {
                for (const unsigned shift : {12U, 8U, 4U, 0U})
                    result.push_back(kDigits[(value >> shift) & 0xfU]);
            };
            for (const char32_t letter : charactersOf(text))
            {
                const auto value = static_cast<std::uint32_t>(letter);
                if (value < 0x10000U)
                    unit(value);
                else
                {
                    unit(0xd800U + ((value - 0x10000U) >> 10U));
                    unit(0xdc00U + ((value - 0x10000U) & 0x3ffU));
                }
            }
            return result + ">";
        }
    } // namespace

    double textWidth(std::string_view text, const TextStyle& style)
    {
        return widthOf(encoded(text), style);
    }

    std::string shortened(std::string_view text, const TextStyle& style, double width)
    {
        if (textWidth(text, style) <= width)
            return std::string(text);
        constexpr std::string_view kEllipsis = "\u2026"; // …
        std::size_t                end       = text.size();
        while (end > 0)
        {
            --end;
            while (end > 0 && isInCharacter(text[end]))
                --end;
            const std::string cut = std::string(text.substr(0, end)).append(kEllipsis);
            if (textWidth(cut, style) <= width)
                return cut;
        }
        return std::string(kEllipsis);
    }

    std::vector<std::string> wrapped(std::string_view text, const TextStyle& style, double width)
    {
        std::vector<std::string> lines;
        std::string              line;
        for (std::size_t i = 0; i < text.size();)
        {
            const std::size_t space = std::min(text.find(' ', i), text.size());
            const std::string word(text.substr(i, space - i));
            std::string       longer = line;
            longer.append(line.empty() ? "" : " ").append(word);
            if (!line.empty() && textWidth(longer, style) > width)
            {
                lines.push_back(std::move(line));
                line = word;
            }
            else
                line = longer;
            i = space + 1;
        }
        if (!line.empty())
            lines.push_back(std::move(line));
        for (auto& one : lines) // a word too long for a line
            one = shortened(one, style, width);
        return lines;
    }

    Page::Page(double width, double height)
        : width_(width)
        , height_(height)
    { }

    std::string Page::place(const Point& p) const
    {
        return number(p.x / kPoint) + " " + number((height_ - p.y) / kPoint);
    }

    void Page::paintPath(const Paint& paint)
    {
        if (paint.fill)
            drawing_ += color(*paint.fill) + " rg ";
        if (paint.line)
            drawing_ += color(*paint.line) + " RG " + number(paint.lineWidth / kPoint) + " w ";
    }

    void Page::rectangle(const Rectangle& where, const Paint& paint, double cornerRadius)
    {
        const double r = std::min({cornerRadius, where.width / 2.0, where.height / 2.0});
        if (r > 0.0)
        {
            std::vector<Point> points;
            constexpr int      kSteps = 8;
            const Rectangle    inner  = where.inside(r);
            const std::array   corners{Point{inner.x + inner.width, inner.y + inner.height}, Point{inner.x, inner.y + inner.height}, Point{inner.x, inner.y},
                                       Point{inner.x + inner.width, inner.y}};
            for (std::size_t corner = 0; corner < corners.size(); ++corner)
                for (int i = 0; i <= kSteps; ++i)
                {
                    const double angle = (static_cast<double>(corner) + static_cast<double>(i) / kSteps) * std::numbers::pi / 2.0;
                    points.push_back(corners[corner] + Point{std::cos(angle), std::sin(angle)} * r);
                }
            polygon(points, paint);
            return;
        }
        polygon(std::array{Point{where.x, where.y}, Point{where.x + where.width, where.y}, Point{where.x + where.width, where.y + where.height},
                           Point{where.x, where.y + where.height}},
                paint);
    }

    void Page::circle(const Point& center, double radius, const Paint& paint)
    {
        constexpr int      kSides = 48;
        std::vector<Point> points;
        for (int i = 0; i < kSides; ++i)
        {
            const double angle = 2.0 * std::numbers::pi * static_cast<double>(i) / kSides;
            points.push_back(center + Point{std::cos(angle), std::sin(angle)} * radius);
        }
        polygon(points, paint);
    }

    void Page::polygon(std::span<const Point> points, const Paint& paint)
    {
        if (points.empty() || (!paint.fill && !paint.line))
            return;
        paintPath(paint);
        for (std::size_t i = 0; i < points.size(); ++i)
            drawing_ += place(points[i]) + (i == 0 ? " m " : " l ");
        if (paint.fill)
            drawing_ += paint.line ? "b\n" : "h f\n";
        else
            drawing_ += "s\n";
    }

    void Page::line(const Point& from, const Point& to, const renderer::Color& ink, double width)
    {
        paintPath({.fill = {}, .line = ink, .lineWidth = width});
        drawing_ += "1 J " + place(from) + " m " + place(to) + " l S\n";
    }

    void Page::text(const Point& at, std::string_view words, const TextStyle& style)
    {
        const std::string letters = encoded(words);
        const double      width   = widthOf(letters, style);
        double            shift   = 0.0;
        if (style.align != Align::Left)
            shift = style.align == Align::Center ? width / 2.0 : width;
        drawing_ += "BT " + color(style.color) + " rg /" + (style.bold ? "Bold " : "Plain ") + number(style.size) + " Tf " + place({at.x - shift, at.y}) + " Td (";
        for (const char c : letters)
        {
            if (c == '(' || c == ')' || c == '\\')
                drawing_.push_back('\\');
            drawing_.push_back(c);
        }
        drawing_ += ") Tj ET\n";
    }

    void Page::picture(const Rectangle& where, const Image& image)
    {
        if (image.width == 0 || image.height == 0)
            return;
        const std::string name = "P" + std::to_string(pictures_.size());
        drawing_ += "q " + number(where.width / kPoint) + " 0 0 " + number(where.height / kPoint) + " " + place({where.x, where.y + where.height}) + " cm /" + name + " Do Q\n";
        pictures_.push_back({image.width, image.height, compress(filtered(image))});
    }

    std::string toPdf(std::span<const Page> pages, std::string_view title)
    {
        // The first objects are always the same; those of each page follow: the page, its drawing, its pictures.
        constexpr std::size_t    kCatalog = 1;
        constexpr std::size_t    kPages   = 2;
        constexpr std::size_t    kPlain   = 3;
        constexpr std::size_t    kBold    = 4;
        constexpr std::size_t    kInfo    = 5;
        std::vector<std::size_t> offsets{0};                                  // of each object in the file; there is no object 0
        std::string              file      = "%PDF-1.4\n%\xe2\xe3\xcf\xd3\n"; // four high bytes: not to be taken for text
        const auto               reference = [](std::size_t object) { return std::to_string(object) + " 0 R"; };
        const auto               begin     = [&] {
            offsets.push_back(file.size());
            file += std::to_string(offsets.size() - 1) + " 0 obj\n";
        };
        const auto add = [&](const std::string& object) {
            begin();
            file += object + "\nendobj\n";
        };
        const auto addStream = [&](const std::string& entries, std::span<const std::uint8_t> bytes) {
            begin();
            file += "<<" + entries + "/Filter/FlateDecode/Length " + std::to_string(bytes.size()) + ">>\nstream\n";
            file.append(bytes.begin(), bytes.end());
            file += "\nendstream\nendobj\n";
        };
        const auto font = [](const char* name) {
            return std::string("<</Type/Font/Subtype/Type1/BaseFont/") + name + "/Encoding/WinAnsiEncoding>>";
        };

        std::string kids;
        std::size_t next = kInfo + 1;
        for (const auto& page : pages)
        {
            kids += reference(next) + " ";
            next += 2 + page.pictures_.size();
        }
        add("<</Type/Catalog/Pages " + reference(kPages) + ">>");
        add("<</Type/Pages/Count " + std::to_string(pages.size()) + "/Kids[" + kids + "]>>");
        add(font("Helvetica"));
        add(font("Helvetica-Bold"));
        add("<</Title" + metadata(title) + "/Creator(Splinter3D)/Producer(Splinter3D)>>");
        for (const auto& page : pages)
        {
            const std::size_t self = offsets.size();
            std::string       pictures;
            for (std::size_t i = 0; i < page.pictures_.size(); ++i)
                pictures.append("/P").append(std::to_string(i)).append(" ").append(reference(self + 2 + i));
            add("<</Type/Page/Parent " + reference(kPages) + "/MediaBox[0 0 " + number(page.width_ / kPoint) + " " + number(page.height_ / kPoint) + "]/Contents " +
                reference(self + 1) + "/Resources<</Font<</Plain " + reference(kPlain) + "/Bold " + reference(kBold) + ">>/XObject<<" + pictures + ">>>>>>");
            addStream("", compressed(page.drawing_));
            for (const auto& picture : page.pictures_)
                addStream("/Type/XObject/Subtype/Image/ColorSpace/DeviceRGB/BitsPerComponent 8/Width " + std::to_string(picture.width) + "/Height " +
                              std::to_string(picture.height) + "/DecodeParms<</Predictor 15/Colors 3/Columns " + std::to_string(picture.width) + ">>",
                          picture.bytes);
        }

        const std::size_t table = file.size();
        file += "xref\n0 " + std::to_string(offsets.size()) + "\n0000000000 65535 f \n";
        for (std::size_t i = 1; i < offsets.size(); ++i)
        {
            const std::string offset = std::to_string(offsets[i]);
            file += std::string(10 - std::min<std::size_t>(offset.size(), 10), '0') + offset + " 00000 n \n";
        }
        file += "trailer\n<</Size " + std::to_string(offsets.size()) + "/Root " + reference(kCatalog) + "/Info " + reference(kInfo) + ">>\nstartxref\n" +
                std::to_string(table) + "\n%%EOF\n";
        return file;
    }
} // namespace rendering::document
