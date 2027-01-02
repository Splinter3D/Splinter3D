#pragma once

#include "geometry/section/watcher.hpp"

#include <cstddef>
#include <mutex>
#include <vector>

namespace application::service
{
    using SplitStage = geometry::section::Stage;
    using CutOutline = std::vector<geometry::section::Segment>;

    /** @brief How far the models being split are, all together. */
    struct SplitStatus
    {
        SplitStage  stage  = SplitStage::Reading; // of the one furthest behind
        double      done   = 0.0;                 // from 0 to 1
        std::size_t cuts   = 0;                   // so far
        std::size_t joints = 0;
    };

    /**
     * @brief What a split did so far, in the scene: written by the threads
     * that split, read by the one that shows it.
     */
    class SplitProgress final : public geometry::section::Watcher
    {
      public:
        void entered(SplitStage stage) override;
        void cut(const CutOutline& outline) override;
        void joined(const std::vector<geometry::section::Vec3>& at) override;

        /** @brief What came since this was last called. */
        struct News
        {
            std::vector<CutOutline>              cuts;
            std::vector<geometry::section::Vec3> joints;
        };

        [[nodiscard]] News takeNews();

        /** @brief All of it, but for how much is done. */
        [[nodiscard]] SplitStatus status() const;

      private:
        mutable std::mutex mutex_;
        SplitStatus        status_;
        News               news_;
    };
} // namespace application::service
