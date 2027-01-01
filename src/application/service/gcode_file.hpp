#pragma once

#include "application/service/print_file.hpp"
#include "geometry/slicing/toolpaths.hpp"

#include <cstddef>
#include <cstdint>
#include <ostream>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace application::service
{
    /** @brief What printing takes, about. */
    struct PrintEstimate
    {
        std::size_t layers  = 0; ///< of the plate that has the most
        double      seconds = 0.0;
        double      grams   = 0.0;
        double      area    = 0.0; ///< of the models, summed over layers, mm2
        double      lost    = 0.0; ///< of it, what is too thin to be printed

        /** @brief The share of the models too thin to be printed. */
        [[nodiscard]] double lostShare() const noexcept
        {
            return area > 0.0 ? lost / area : 0.0;
        }

        /** @brief Adds another plate. */
        void add(const PrintEstimate& other);
    };

    /// From this share on, what is too thin to print is worth a word.
    inline constexpr double kLostWorthTelling = 0.01;

    /** @brief Why models can't be sliced as asked. */
    class SliceError : public std::runtime_error
    {
      public:
        enum class Reason : std::uint8_t
        {
            LayerTooHigh, ///< for the nozzle
            OffTheBed,    ///< or higher than the printer goes
        };

        explicit SliceError(Reason reason);

        [[nodiscard]] Reason reason() const noexcept
        {
            return reason_;
        }

      private:
        Reason reason_;
    };

    /** @brief What to slice with, for these settings; those of a 0.4 mm nozzle and PLA if they have no machine. */
    [[nodiscard]] geometry::slicing::SliceOptions sliceOptions(const PrintSettings& settings);

    /**
     * @brief Slices a plate, as it lies on the bed of the printer.
     * @throws SliceError, geometry::section::Cancelled
     */
    [[nodiscard]] std::vector<geometry::slicing::Layer> slicePlate(const std::vector<SceneService::Model>& models, const PrintPlate& plate, const PrintSettings& settings,
                                                                   const geometry::section::Monitor& monitor);

    /**
     * @brief Writes layers as the G-code that prints them, for printers with a
     * Marlin, Klipper or RepRap firmware. In one filament: paint is not used.
     */
    PrintEstimate writeGcode(std::ostream& out, const std::vector<geometry::slicing::Layer>& layers, const PrintSettings& settings);
} // namespace application::service
