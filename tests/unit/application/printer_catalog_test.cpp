#include "application/service/printer_catalog.hpp"
#include "support/temp_dir.hpp"

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_exception.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <filesystem>
#include <fstream>
#include <set>
#include <stdexcept>
#include <string>

using application::service::BedShape;
using application::service::defaultClearance;
using application::service::PrinterCatalog;
using application::service::PrinterTechnology;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::MessageMatches;

namespace
{
    const std::filesystem::path kCatalog = std::filesystem::path(SPLINTER3D_TEST_ASSETS_DIR) / "printers" / "catalog.json";

    std::string printer(const std::string& id, const std::string& name, const std::string& extra = R"("bed": "rectangular", "width": 200, "depth": 190, "height": 180)")
    {
        return R"({"id": ")" + id + R"(", "manufacturer": "Acme", "name": ")" + name + R"(", "technology": "fdm", "source": "https://acme.test", )" + extra + "}";
    }

    std::string catalog(const std::string& printers)
    {
        return R"({"format": 1, "printers": [)" + printers + "]}";
    }
} // namespace

TEST_CASE("Printer catalog: the one shipped is valid", "[application][printers]")
{
    const auto shipped = PrinterCatalog::load(kCatalog);
    CHECK(shipped.printers().size() >= 50);
    std::set<std::string> names;
    for (const auto& printer : shipped.printers())
    {
        INFO(printer.id);
        CHECK(std::ranges::all_of(printer.id, [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'; }));
        CHECK(printer.source.starts_with("https://"));
        CHECK(names.insert(printer.fullName()).second);
        // Typing mistakes: no desktop printer is that small or large.
        for (const double side : {printer.volume.width, printer.volume.depth, printer.volume.height})
        {
            CHECK(side >= 70.0);
            CHECK(side <= 600.0);
        }
    }

    const auto* mk4s = shipped.find("prusa-mk4s");
    REQUIRE(mk4s != nullptr);
    CHECK(mk4s->fullName() == "Prusa MK4S");
    CHECK(mk4s->technology == PrinterTechnology::Fdm);
    CHECK(mk4s->volume.width == Catch::Approx(250.0));
    CHECK(mk4s->volume.depth == Catch::Approx(210.0));
    CHECK(mk4s->volume.height == Catch::Approx(220.0));
    REQUIRE(shipped.find("flsun-t1") != nullptr);
    CHECK(shipped.find("flsun-t1")->volume.shape == BedShape::Round);
    CHECK(shipped.find("nothing") == nullptr);
}

TEST_CASE("Printer catalog: sorted by manufacturer and name", "[application][printers]")
{
    const auto parsed = PrinterCatalog::parse(catalog(printer("b", "Two") + "," + printer("a", "One")));
    REQUIRE(parsed.printers().size() == 2);
    CHECK(parsed.printers()[0].id == "a");
    CHECK(parsed.printers()[1].id == "b");
}

TEST_CASE("Printer catalog: tells what is wrong", "[application][printers]")
{
    struct Case
    {
        std::string text;
        const char* error;
    };

    const Case cases[] = {
        {"oops", "invalid JSON"},
        {"[]", "not a printer catalog of format 1"},
        {R"({"format": 2, "printers": []})", "not a printer catalog of format 1"},
        {R"({"format": 1})", "\"printers\" must be an array"},
        {catalog("3"), "printer 1: not an object"},
        {catalog(printer("a", "One") + "," + printer("a", "Two")), "printer 2 (a): another printer has the same id"},
        {catalog(printer("a", "")), "printer 1 (a): \"name\" must be a non-empty string"},
        {catalog(printer("a", "One", R"("bed": "square", "width": 1, "depth": 1, "height": 1)")), "\"bed\" must be"},
        {catalog(printer("a", "One", R"("bed": "rectangular", "width": 0, "depth": 1, "height": 1)")), "\"width\" must be a number of millimeters"},
        {catalog(printer("a", "One", R"("bed": "rectangular", "width": 1, "depth": "1", "height": 1)")), "\"depth\" must be a number of millimeters"},
        {catalog(printer("a", "One", R"("bed": "round", "width": 100, "depth": 90, "height": 100)")), "are both its diameter"},
    };
    for (const auto& [text, error] : cases)
    {
        CAPTURE(text);
        CHECK_THROWS_MATCHES(PrinterCatalog::parse(text), std::runtime_error, MessageMatches(ContainsSubstring(error)));
    }
}

TEST_CASE("Printer catalog: the application does without one that can't be read", "[application][printers]")
{
    const tests::support::TempDir dir;
    CHECK_THROWS_AS(PrinterCatalog::load(dir.path() / "missing.json"), std::runtime_error);
    CHECK(PrinterCatalog::loadOrEmpty(dir.path() / "missing.json").printers().empty());
    CHECK(PrinterCatalog::loadOrEmpty({}).printers().empty());
    std::ofstream(dir.path() / "broken.json") << "{";
    CHECK(PrinterCatalog::loadOrEmpty(dir.path() / "broken.json").printers().empty());
    CHECK_FALSE(PrinterCatalog::loadOrEmpty(kCatalog).printers().empty());
}

TEST_CASE("Printer catalog: resin printers need smaller gaps", "[application][printers]")
{
    CHECK(defaultClearance(PrinterTechnology::Resin) < defaultClearance(PrinterTechnology::Fdm));
}
