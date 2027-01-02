#pragma once

#include "application/service/paint.hpp"
#include "application/service/scene_geometry.hpp"
#include "geometry/section/loads.hpp"
#include "geometry/slicing/toolpaths.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace application::service
{
    /** @brief Whom a print is prepared for: slicers each have their own words for colours and settings. */
    enum class Slicer : std::uint8_t
    {
        PrusaSlicer,
        BambuStudio, ///< and OrcaSlicer, which came from it
        Any,         ///< what the 3MF standard has: shapes, names and colours, without settings
        Splinter3D,  ///< none: sliced here, to G-code (see gcode_file.hpp)
    };

    /// As "print" steps and settings name them, in the order of Slicer.
    inline constexpr std::array<std::string_view, 4> kSlicerIds{"prusaslicer", "bambustudio", "any", "splinter3d"};

    /** @brief A kind of filament, and the temperatures it usually prints at, °C. */
    struct PrintMaterial
    {
        std::string_view id; ///< as slicers name it
        int              nozzle = 0;
        int              bed    = 0;

        friend bool operator==(const PrintMaterial&, const PrintMaterial&) = default;
    };

    inline constexpr std::array<PrintMaterial, 5> kPrintMaterials{{
        {"PLA", 215, 60},
        {"PETG", 240, 80},
        {"ABS", 250, 100},
        {"ASA", 260, 100},
        {"TPU", 230, 50},
    }};

    using InfillPattern = geometry::slicing::Pattern;

    /// What slicers call them, in the order they are declared.
    inline constexpr std::array<std::string_view, 7> kInfillPatternIds{"line", "grid", "triangles", "cubic", "honeycomb", "gyroid", "concentric"};

    /** @brief How to print something. */
    struct PrintSettings
    {
        /** @brief What replaces the printer and the filament the slicer is set to. */
        struct Machine
        {
            double        nozzle   = 0.4; ///< mm
            PrintMaterial material = kPrintMaterials[0];

            friend bool operator==(const Machine&, const Machine&) = default;
        };

        Slicer        slicer = Slicer::PrusaSlicer;
        BuildVolume   volume;         ///< of the printer: models are put on plates of that size
        double        layer    = 0.2; ///< mm
        int           walls    = 3;
        int           infill   = 20; ///< %
        bool          supports = false;
        bool          brim     = false;
        InfillPattern pattern  = InfillPattern::Lines; ///< of the infill
        /// None: the slicer keeps its own, and the start code that goes with them.
        std::optional<Machine> machine = std::nullopt;

        friend bool operator==(const PrintSettings&, const PrintSettings&) = default;
    };

    /** @brief What is inside of what is printed so, to work out how much it bears (see docs/SECTIONING.md). */
    [[nodiscard]] geometry::section::Core coreOf(const PrintSettings& settings);

    /// The most filaments a slicer takes: more colours become the nearest of these.
    inline constexpr std::size_t kMostFilaments = 16;
    /// How far lines of plastic are from each other, in nozzles.
    inline constexpr double kLineWidth = 1.125;
    /// How wide a brim is, mm.
    inline constexpr double kBrimWidth = 5.0;

    /** @brief A setting, by the name and in the form a slicer has it. */
    struct SlicerSetting
    {
        std::string key;
        std::string value;
    };

    /** @brief The settings each object carries: they apply whatever printer and filament the slicer is set to. */
    [[nodiscard]] std::vector<SlicerSetting> objectSettings(const PrintSettings& settings);

    /** @brief A file of a 3MF. */
    struct ProjectFile
    {
        std::string name;
        std::string content;
    };

    /**
     * @brief The printer and the filaments, as the slicer reads them from a project.
     *
     * @param colours Of each filament.
     * @return nothing if there is no machine to set up, or no slicer to do it for.
     */
    [[nodiscard]] std::optional<ProjectFile> projectSettings(const PrintSettings& settings, const std::vector<Rgb>& colours);
} // namespace application::service
