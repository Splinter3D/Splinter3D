#include "rendering/document/deflate.hpp"
#include "rendering/document/pdf.hpp"
#include "rendering/document/zip.hpp"
#include "support/pdf.hpp"
#include "support/zip.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <random>
#include <sstream>
#include <string>
#include <vector>

using Catch::Approx;
using rendering::Image;
using rendering::document::Align;
using rendering::document::compress;
using rendering::document::Page;
using rendering::document::shortened;
using rendering::document::TextStyle;
using rendering::document::textWidth;
using rendering::document::toPdf;
using rendering::document::wrapped;
using rendering::document::ZipWriter;
using tests::support::inflate;
using tests::support::Pdf;

namespace
{
    std::string roundTrip(const std::string& text)
    {
        const auto compressed = compress(std::vector<std::uint8_t>(text.begin(), text.end()));
        return inflate(std::string(compressed.begin(), compressed.end()));
    }
} // namespace

TEST_CASE("Document: what is compressed comes back", "[rendering][document]")
{
    CHECK(roundTrip("").empty());
    CHECK(roundTrip("a") == "a");
    CHECK(roundTrip("abcabcabcabcabcabcabc") == "abcabcabcabcabcabcabc");

    std::mt19937 random(7); // NOLINT(cert-msc51-cpp): the same every time
    std::string  noise;
    std::string  skewed; // the more frequent, the shorter: some codes would be too long
    for (int i = 0; i < 200'000; ++i)
    {
        noise.push_back(static_cast<char>(static_cast<unsigned char>(random() & 0xffU)));
        unsigned letter = 0;
        while (letter < 40 && (random() & 1U) == 0)
            ++letter;
        skewed.push_back(static_cast<char>(static_cast<unsigned char>(letter * 5)));
    }
    CHECK(roundTrip(noise) == noise);
    CHECK(roundTrip(skewed) == skewed);
    // Repetitions as far back as can be, and further.
    CHECK(roundTrip(noise.substr(0, 32'768) + noise.substr(0, 32'768) + noise.substr(0, 40'000) + noise.substr(0, 300)) ==
          noise.substr(0, 32'768) + noise.substr(0, 32'768) + noise.substr(0, 40'000) + noise.substr(0, 300));

    const std::vector<std::uint8_t> flat(1'000'000, 200);
    const auto                      small = compress(flat);
    CHECK(small.size() < 2000);
    CHECK(inflate(std::string(small.begin(), small.end())) == std::string(flat.begin(), flat.end()));
}

TEST_CASE("Document: a zip archive, its files in pieces", "[rendering][document]")
{
    const auto inOrder = [](std::size_t first, std::size_t last, const std::function<void(std::size_t)>& body) {
        for (std::size_t i = last; i-- > first;) // the last first: the order is not promised
            body(i);
    };
    const auto         piece = [](std::size_t i) { return i % 7 == 3 ? std::string() : std::string(1000 + i, static_cast<char>('a' + i % 26)) + std::to_string(i); };
    std::ostringstream out;
    ZipWriter          zip(out);
    zip.add("empty.txt", "");
    zip.begin("folder/long.txt");
    zip.write("start ");
    zip.write(150, piece, inOrder); // more than are in memory at once
    zip.write("end");
    zip.end();
    zip.add("\u00e9.txt", "last");
    zip.finish();

    std::string expected = "start ";
    for (std::size_t i = 0; i < 150; ++i)
        expected += piece(i);
    expected += "end";
    const auto files = tests::support::unzip(out.str());
    REQUIRE(files.size() == 3);
    CHECK(files.at("empty.txt").empty());
    CHECK(files.at("folder/long.txt") == expected);
    CHECK(files.at("\u00e9.txt") == "last");
    CHECK(out.str().size() < expected.size() / 4);
}

TEST_CASE("Document: text is measured, cut and wrapped", "[rendering][document]")
{
    const TextStyle plain{.size = 10.0};
    const TextStyle bold{.size = 10.0, .bold = true};
    CHECK(textWidth("", plain) == 0.0);
    CHECK(textWidth("0000", plain) == Approx(4 * 0.556 * 10.0 * 25.4 / 72.0));
    CHECK(textWidth("Wide", bold) > textWidth("Wide", plain));
    CHECK(textWidth("\u00e9", plain) == Approx(textWidth("e", plain))); // é

    CHECK(shortened("short", plain, 100.0) == "short");
    const auto cut = shortened("\u00e9\u00e9\u00e9\u00e9\u00e9\u00e9\u00e9\u00e9\u00e9\u00e9", plain, 12.0);
    CHECK(cut.ends_with("\u2026"));
    CHECK(textWidth(cut, plain) <= 12.0);
    CHECK((cut.size() - 3) % 2 == 0); // no letter cut in two

    const auto lines = wrapped("Put a dowel in each hole, then push together.", plain, 40.0);
    CHECK(lines.size() == 2);
    std::string joined;
    for (const auto& line : lines)
    {
        CHECK(textWidth(line, plain) <= 40.0);
        joined += (joined.empty() ? "" : " ") + line;
    }
    CHECK(joined == "Put a dowel in each hole, then push together.");
    CHECK(wrapped("", plain, 40.0).empty());
}

TEST_CASE("Document: pages become a PDF any reader takes", "[rendering][document]")
{
    std::vector<Page> pages(2, Page(297.0, 210.0));
    pages[0].text({10, 20}, "Pi\u00e8ce (1) \\ \u6f22", {.size = 12.0, .bold = true}); // è, and a letter the font has not
    pages[0].rectangle({10, 30, 50, 20}, {.fill = renderer::Color(255, 0, 0), .line = renderer::Color(0, 0, 0)}, 3.0);
    pages[0].circle({100, 100}, 10.0, {.fill = {}, .line = renderer::Color(0, 0, 0)});
    pages[0].line({0, 0}, {297, 210}, {0, 0, 255}, 0.5);
    Image image{4, 3, std::vector<std::uint8_t>(36, 90)};
    image.rgb[5] = 200;
    pages[1].picture({10, 10, 40, 30}, image);
    pages[1].picture({60, 10, 40, 30}, image);
    pages[1].picture({60, 60, 40, 30}, Image{}); // nothing

    const std::string file = toPdf(pages, "Pi\u00e8ce");
    const Pdf         pdf(file);
    REQUIRE(pdf.drawings.size() == 2);
    CHECK(pdf.pictures == 2);
    CHECK(pdf.drawings[0].find("(Pi\xe8"
                               "ce \\(1\\) \\\\ ?) Tj") != std::string::npos);
    CHECK(pdf.drawings[0].find("28.346 538.583 Td") != std::string::npos); // 10 and 210 - 20 mm, in points
    CHECK(pdf.drawings[1].find("/P1 Do") != std::string::npos);
    CHECK(file.find("/MediaBox[0 0 841.89 595.276]") != std::string::npos);
    CHECK(file.find("/Title<FEFF0050006900E800630065>") != std::string::npos);
    CHECK(toPdf(pages, "Pi\u00e8ce") == file); // always the same
}
