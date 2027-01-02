#include "printer_catalog.hpp"

#include "geometry/occt/path.hpp"
#include "platform/logger/logger.hpp"

#include <algorithm>
#include <cmath>
#include <exception>
#include <fstream>
#include <nlohmann/json.hpp>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace application::service
{
    namespace
    {
        using nlohmann::json;

        constexpr double kLargestSide = 10000.0; // mm: beyond it, a mistake

        std::string text(const json& entry, const char* key)
        {
            const auto found = entry.find(key);
            if (found == entry.end() || !found->is_string() || found->get<std::string>().empty())
                throw std::runtime_error(std::string("\"") + key + "\" must be a non-empty string");
            return found->get<std::string>();
        }

        double millimeters(const json& entry, const char* key)
        {
            const auto   found = entry.find(key);
            const double value = found != entry.end() && found->is_number() ? found->get<double>() : 0.0;
            const bool   fits  = value > 0.0 && value <= kLargestSide;
            if (!fits)
                throw std::runtime_error(std::string("\"") + key + "\" must be a number of millimeters");
            return value;
        }

        Printer readPrinter(const json& entry)
        {
            Printer printer;
            printer.id           = text(entry, "id");
            printer.manufacturer = text(entry, "manufacturer");
            printer.name         = text(entry, "name");
            printer.source       = text(entry, "source");

            const std::string technology = text(entry, "technology");
            if (technology != "fdm" && technology != "resin")
                throw std::runtime_error(R"("technology" must be "fdm" or "resin")");
            printer.technology = technology == "fdm" ? PrinterTechnology::Fdm : PrinterTechnology::Resin;

            const std::string bed = text(entry, "bed");
            if (bed != "rectangular" && bed != "round")
                throw std::runtime_error(R"("bed" must be "rectangular" or "round")");
            printer.volume.shape  = bed == "round" ? BedShape::Round : BedShape::Rectangular;
            printer.volume.width  = millimeters(entry, "width");
            printer.volume.depth  = millimeters(entry, "depth");
            printer.volume.height = millimeters(entry, "height");
            if (printer.volume.shape == BedShape::Round && std::abs(printer.volume.width - printer.volume.depth) > 1e-9)
                throw std::runtime_error(R"("width" and "depth" of a round bed are both its diameter)");
            return printer;
        }
    } // namespace

    std::string Printer::fullName() const
    {
        return manufacturer + " " + name;
    }

    double defaultClearance(PrinterTechnology technology) noexcept
    {
        return technology == PrinterTechnology::Resin ? 0.1 : 0.2;
    }

    GcodeObstacle gcodeObstacle(const ChosenPrinter& printer) noexcept
    {
        if (!printer.known)
            return GcodeObstacle::None;
        if (printer.known->technology == PrinterTechnology::Resin)
            return GcodeObstacle::Resin;
        const std::string& maker = printer.known->manufacturer;
        return maker == "Bambu Lab" || maker == "UltiMaker" ? GcodeObstacle::OwnFiles : GcodeObstacle::None;
    }

    PrinterCatalog PrinterCatalog::parse(std::string_view text)
    {
        json document;
        try
        {
            document = json::parse(text);
        }
        catch (const json::parse_error& error)
        {
            throw std::runtime_error(std::string("invalid JSON: ") + error.what());
        }
        if (!document.is_object() || document.value("format", 0) != kFormat)
            throw std::runtime_error("not a printer catalog of format " + std::to_string(kFormat));
        const auto printers = document.find("printers");
        if (printers == document.end() || !printers->is_array())
            throw std::runtime_error("\"printers\" must be an array");

        PrinterCatalog catalog;
        for (const auto& entry : *printers)
        {
            const std::string where = "printer " + std::to_string(catalog.printers_.size() + 1);
            if (!entry.is_object())
                throw std::runtime_error(where + ": not an object");
            const auto id = entry.find("id");
            try
            {
                Printer printer = readPrinter(entry);
                if (catalog.find(printer.id) != nullptr)
                    throw std::runtime_error("another printer has the same id");
                catalog.printers_.push_back(std::move(printer));
            }
            catch (const std::runtime_error& error)
            {
                throw std::runtime_error(where + (id != entry.end() && id->is_string() ? " (" + id->get<std::string>() + ")" : "") + ": " + error.what());
            }
        }
        std::ranges::sort(catalog.printers_, [](const Printer& a, const Printer& b) {
            return std::tie(a.manufacturer, a.name) < std::tie(b.manufacturer, b.name);
        });
        return catalog;
    }

    PrinterCatalog PrinterCatalog::load(const std::filesystem::path& file)
    {
        const std::ifstream stream(file, std::ios::binary);
        if (!stream)
            throw std::runtime_error("cannot read " + geometry::occt::toUtf8(file));
        std::ostringstream content;
        content << stream.rdbuf();
        return parse(content.str());
    }

    PrinterCatalog PrinterCatalog::loadOrEmpty(const std::filesystem::path& file) noexcept
    {
        try
        {
            if (!file.empty())
                return load(file);
            platform::logger::clog("[printers] no catalog found: only custom build volumes are available");
        }
        catch (const std::exception& error)
        {
            try
            {
                platform::logger::clog("[printers] catalog ignored: ", error.what());
            }
            catch (...) // NOLINT(bugprone-empty-catch): nothing left to tell it with
            {
            }
        }
        return {};
    }

    const std::vector<Printer>& PrinterCatalog::printers() const noexcept
    {
        return printers_;
    }

    const Printer* PrinterCatalog::find(std::string_view id) const noexcept
    {
        const auto found = std::ranges::find(printers_, id, &Printer::id);
        return found != printers_.end() ? &*found : nullptr;
    }
} // namespace application::service
