#pragma once

#include "application/service/gcode_file.hpp"
#include "application/service/layer_preview.hpp"
#include "application/service/print_file.hpp"
#include "application/service/scene_service.hpp"
#include "application/tasks/task.hpp"

#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace application::tasks
{
    /// Operation id of printTask().
    inline constexpr const char* kPrintOperation = "model.export_print";

    /// Operation id of sliceTask().
    inline constexpr const char* kSliceOperation = "model.slice";

    /** @brief What printTask() wrote. */
    struct PrintReport
    {
        std::vector<std::filesystem::path>    files; ///< One for each plate.
        std::size_t                           models   = 0;
        std::optional<service::PrintEstimate> estimate = std::nullopt; ///< If it was sliced: of all plates.
    };

    /** @brief How models are spread over the plates of a printer, as they are now (see service::platesFor()). */
    [[nodiscard]] std::vector<service::PrintPlate> printPlates(const service::SceneService& scene, const std::vector<service::ModelId>& ids, const service::PrintSettings& settings);

    /** @brief Where each plate goes: `file` if there is one, else beside it, "name - plate 1.3mf" and so on. */
    [[nodiscard]] std::vector<std::filesystem::path> plateFiles(const std::filesystem::path& file, std::size_t plates);

    /**
     * @brief Writes models as 3MF files ready to slice: with their colours and
     * the settings to print them with, a file for each plate. Or slices them, and
     * writes G-code, if settings.slicer is Splinter3D.
     *
     * As exportTask(), files only replace those there were once all are written.
     */
    [[nodiscard]] Task printTask(const service::SceneService& scene, const std::vector<service::ModelId>& ids, const service::PrintSettings& settings,
                                 const std::filesystem::path& file, std::function<void(const PrintReport&)> done = {});

    /** @brief Told what slicing models gave; null if it could not be done, with the reason in the user's language, or was cancelled, without any. */
    using SliceCallback = std::function<void(const std::shared_ptr<const service::SlicedPrint>& print, const std::string& why)>;

    /** @brief Slices models as printTask() does, and writes nothing: to look at what would be printed. */
    [[nodiscard]] Task sliceTask(const service::SceneService& scene, const std::vector<service::ModelId>& ids, const service::PrintSettings& settings,
                                 const SliceCallback& done);

    /** @brief Writes what sliceTask() gave as G-code, a file for each plate. */
    [[nodiscard]] Task gcodeTask(std::shared_ptr<const service::SlicedPrint> print, const std::filesystem::path& file, std::function<void(const PrintReport&)> done = {});
} // namespace application::tasks
