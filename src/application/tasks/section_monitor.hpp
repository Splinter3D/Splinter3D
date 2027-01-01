#pragma once

#include "geometry/section/monitor.hpp"
#include "platform/threading/loop_team.hpp"
#include "task.hpp"

#include <cstddef>
#include <functional>

namespace application::tasks
{
    /**
     * @brief How geometry/section reaches the task it runs in: its loops go to
     * the team's threads, its progress to the tasks page, and it stops when the
     * task is cancelled. Both must outlive it.
     */
    [[nodiscard]] inline geometry::section::Monitor monitorOf(TaskContext& context, platform::threading::LoopTeam& team)
    {
        geometry::section::Monitor monitor;
        monitor.parallelFor = [&team](std::size_t first, std::size_t last, const std::function<void(std::size_t)>& body) {
            team.parallelFor(first, last, body);
        };
        monitor.progress  = [&context](double fraction) { context.setProgress(fraction); };
        monitor.cancelled = [&context] { return context.cancelled(); };
        return monitor;
    }
} // namespace application::tasks
