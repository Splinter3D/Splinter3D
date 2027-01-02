#pragma once

#include "application/service/scene_geometry.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace application::service
{
    /** @brief How a printer makes parts: melted filament, or resin hardened by light. */
    enum class PrinterTechnology : std::uint8_t
    {
        Fdm,
        Resin,
    };

    struct Printer
    {
        std::string       id; ///< Never changes: scripts and settings refer to it, e.g. "prusa-mk4s".
        std::string       manufacturer;
        std::string       name; ///< Without the manufacturer.
        PrinterTechnology technology = PrinterTechnology::Fdm;
        BuildVolume       volume;
        std::string       source; ///< Web page the build volume was taken from.

        /** @brief Manufacturer and name. */
        [[nodiscard]] std::string fullName() const;
    };

    /** @brief The printer things are made for. */
    struct ChosenPrinter
    {
        BuildVolume            volume;
        std::optional<Printer> known = std::nullopt; ///< None: only a size, given by the user.
    };

    /** @brief What keeps a printer from printing the G-code written here (see gcode_file.hpp). */
    enum class GcodeObstacle : std::uint8_t
    {
        None,
        Resin,    ///< It draws no lines.
        OwnFiles, ///< It expects files as only its maker's software writes them.
    };

    /** @brief None for what is not in the catalog: only the user knows. */
    [[nodiscard]] GcodeObstacle gcodeObstacle(const ChosenPrinter& printer) noexcept;

    /** @brief The gap to leave around joints for a printer of that kind, mm: resin printers are more precise. */
    [[nodiscard]] double defaultClearance(PrinterTechnology technology) noexcept;

    /**
     * @brief The 3D printers models can be split for, with their build volume.
     *
     * Read from assets/printers/catalog.json; docs/SECTIONING.md describes the
     * format and how to add a printer.
     */
    class PrinterCatalog
    {
      public:
        /** @brief The catalog's path under the assets folder. */
        static constexpr const char* kAsset = "printers/catalog.json";
        /** @brief Version of the file format read by parse(). */
        static constexpr int kFormat = 1;

        PrinterCatalog() = default;

        /**
         * @brief Reads a catalog given as JSON text.
         *
         * @throws std::runtime_error naming the printer and what is wrong with it.
         */
        [[nodiscard]] static PrinterCatalog parse(std::string_view text);

        /** @brief Reads a catalog file. @throws std::runtime_error if it can't be read, or as parse() does. */
        [[nodiscard]] static PrinterCatalog load(const std::filesystem::path& file);

        /** @brief Like load(), but logs what is wrong and returns an empty catalog: the application works without one. */
        [[nodiscard]] static PrinterCatalog loadOrEmpty(const std::filesystem::path& file) noexcept;

        /** @brief Every printer, by manufacturer then name. */
        [[nodiscard]] const std::vector<Printer>& printers() const noexcept;

        /** @brief The printer with this id, or nullptr. */
        [[nodiscard]] const Printer* find(std::string_view id) const noexcept;

      private:
        std::vector<Printer> printers_;
    };
} // namespace application::service
