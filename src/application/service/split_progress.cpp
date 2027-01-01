#include "split_progress.hpp"

#include <algorithm>
#include <utility>

namespace application::service
{
    void SplitProgress::entered(SplitStage stage)
    {
        const std::scoped_lock lock(mutex_);
        status_.stage = std::max(status_.stage, stage);
    }

    void SplitProgress::cut(const CutOutline& outline)
    {
        const std::scoped_lock lock(mutex_);
        ++status_.cuts;
        news_.cuts.push_back(outline);
    }

    void SplitProgress::joined(const std::vector<geometry::section::Vec3>& at)
    {
        const std::scoped_lock lock(mutex_);
        status_.joints += at.size();
        news_.joints.insert(news_.joints.end(), at.begin(), at.end());
    }

    SplitProgress::News SplitProgress::takeNews()
    {
        const std::scoped_lock lock(mutex_);
        return std::exchange(news_, {});
    }

    SplitStatus SplitProgress::status() const
    {
        const std::scoped_lock lock(mutex_);
        return status_;
    }
} // namespace application::service
