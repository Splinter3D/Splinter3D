#include "guide_tasks.hpp"

#include "application/service/scene_service.hpp"
#include "application/tasks/section_monitor.hpp"
#include "geometry/occt/path.hpp"
#include "platform/locale/locale_manager.hpp"
#include "platform/telemetry/sample.hpp"
#include "platform/threading/dispatcher.hpp"
#include "platform/threading/loop_team.hpp"

#include <fstream>
#include <numeric>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>

namespace application::tasks
{
    namespace
    {
        using platform::locale::tr;

        constexpr const char* kGuideOperation = "model.guide";

        struct Guide
        {
            std::vector<std::shared_ptr<const service::AssemblyPlan>> plans;
            std::filesystem::path                                     file;
            std::optional<service::GuideTexts>                        texts;
            std::filesystem::path                                     temporary; // written, and not renamed to file yet
        };

        std::runtime_error failedToWrite(const std::filesystem::path& file)
        {
            return std::runtime_error(tr("tasks.error.export_failed", {{"path", geometry::occt::toUtf8(file)}}));
        }
    } // namespace

    Task assemblyGuideTask(std::vector<std::shared_ptr<const service::AssemblyPlan>> plans, const std::filesystem::path& file)
    {
        if (plans.empty())
            throw std::invalid_argument("no split model to make a guide for");
        const auto state = std::make_shared<Guide>();
        state->plans     = std::move(plans);
        state->file      = file;

        Task task;
        task.name      = tr("tasks.name.guide", {{"name", geometry::occt::toUtf8(file.filename())}});
        task.operation = kGuideOperation;
        task.prepare   = [state] {
            state->texts.emplace();
            return std::optional<std::string>();
        };
        // As exports: written beside its destination, which it only replaces in apply().
        task.work = [state](TaskContext& context) {
            double triangles = 0.0;
            for (const auto& plan : state->plans)
                triangles = std::accumulate(plan->parts.begin(), plan->parts.end(), triangles, [](double sum, const auto& part) { return sum + static_cast<double>(part.shape.triangleCount()); });
            platform::telemetry::annotate("triangles", triangles);

            std::string bytes;
            platform::threading::LoopTeam::run(platform::threading::Dispatcher::getInstance(), [&](platform::threading::LoopTeam& team) {
                bytes = service::assemblyGuide(state->plans, *state->texts, monitorOf(context, team));
            });

            std::error_code ec;
            if (state->file.has_parent_path())
                std::filesystem::create_directories(state->file.parent_path(), ec); // if it fails, so does writing below
            state->temporary = state->file;
            state->temporary += "." + std::to_string(std::random_device{}()) + ".tmp";
            std::ofstream out(state->temporary, std::ios::binary);
            out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            out.close();
            if (!out)
                throw failedToWrite(state->file);
        };
        task.apply = [state] {
            if (!service::commitSTLTemporary(std::exchange(state->temporary, {}), state->file))
                throw failedToWrite(state->file);
        };
        task.discard = [state] {
            if (std::error_code ec; !state->temporary.empty())
                std::filesystem::remove(state->temporary, ec);
        };
        return task;
    }
} // namespace application::tasks
