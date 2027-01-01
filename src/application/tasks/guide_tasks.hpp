#pragma once

#include "application/service/assembly_guide.hpp"
#include "task.hpp"

#include <filesystem>
#include <memory>
#include <vector>

namespace application::tasks
{
    /**
     * @brief "Assembly guide <file>": writes how to put split models back
     * together as a PDF file (see service::assemblyGuide()). The file is only
     * replaced once the guide is complete.
     *
     * It reads no model of the scene: the parts may have been moved, changed
     * or removed since the split.
     *
     * @param plans SectionReport::assembly of each model.
     * @throws std::invalid_argument if there is none.
     */
    [[nodiscard]] Task assemblyGuideTask(std::vector<std::shared_ptr<const service::AssemblyPlan>> plans, const std::filesystem::path& file);
} // namespace application::tasks
