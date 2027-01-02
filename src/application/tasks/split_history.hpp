#pragma once

#include "application/service/assembly_guide.hpp"
#include "application/service/assembly_motion.hpp"
#include "application/service/scene_service.hpp"
#include "application/tasks/section_tasks.hpp"

#include <memory>
#include <vector>

namespace application::tasks
{
    using AssemblyPlans = std::vector<std::shared_ptr<const service::AssemblyPlan>>;

    /**
     * @brief The splits whose parts may still be put back together.
     *
     * A part can be cut again: putting the model back together then takes the
     * plans of both splits, that of the part first. And a split can be undone
     * and done again, which brings back the same models: what counts is which
     * are there.
     */
    class SplitHistory
    {
      public:
        /** @brief Remembers a split, unless it cut nothing. */
        void add(const SectionReport& report);

        /** @brief Takes those of another scene whose models come to this one with their ids. */
        void adopt(const SplitHistory& other);

        /**
         * @brief How to put together what was split and is among these models,
         * whole or in parts of parts. Each plan comes after those of its own
         * parts that were cut again; otherwise, the first split comes first.
         */
        [[nodiscard]] AssemblyPlans plans(const std::vector<service::ModelId>& models) const;

        /**
         * @brief The same as parts that move (see service::AssemblyMotion): one
         * for each model that was split, its steps those of its parts first.
         * Models that are gone are left out. A part that was scaled before it
         * was cut again is no longer one of the model: its own parts go together on their own.
         */
        [[nodiscard]] std::vector<service::Assembly> assemblies(const std::vector<service::ModelId>& models) const;

        /** @brief Forgets the splits plans() would not give for these models: all that may ever be there again. */
        void prune(const std::vector<service::ModelId>& models);

      private:
        struct Split
        {
            service::ModelId                             source = 0;
            std::vector<service::ModelId>                parts;
            std::vector<service::ModelId>                dowels;
            std::shared_ptr<const service::AssemblyPlan> plan;
        };

        class Assembler;

        // For each split, whether some of its parts are there, whole or cut again.
        [[nodiscard]] std::vector<char> areThere(const std::vector<service::ModelId>& models) const;

        std::vector<Split> splits_; // in order
    };
} // namespace application::tasks
