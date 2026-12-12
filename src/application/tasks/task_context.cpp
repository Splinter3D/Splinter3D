#include "task_context.hpp"

#include "platform/logger/logger.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace application::tasks
{
    TaskContext::TaskContext()  = default;
    TaskContext::~TaskContext() = default;

    void TaskContext::setOnChange(std::function<void()> callback)
    {
        _onChange = std::move(callback);
    }

    void TaskContext::setProgress(double fraction) noexcept
    {
        {
            const std::scoped_lock lock(_mutex);
            _progress = std::clamp(fraction, 0.0, 1.0);
        }
        _changed();
    }

    void TaskContext::setIndeterminate(std::string message)
    {
        {
            const std::scoped_lock lock(_mutex);
            _progress.reset();
            _status = std::move(message);
        }
        _changed();
    }

    void TaskContext::_changed() noexcept
    {
        if (!_onChange)
            return;
        try
        {
            _onChange();
        }
        catch (...)
        {
            // A lost progress notification only delays the bar; never let it
            // unwind through the OCCT algorithm that reported progress.
            platform::logger::reportIgnored("[tasks] progress notification");
        }
    }

    bool TaskContext::cancelled() const noexcept
    {
        return _cancelled;
    }

    void TaskContext::cancel() noexcept
    {
        _cancelled = true;
    }

    geometry::occt::ProgressRange TaskContext::progressRange()
    {
        if (_reporter)
            throw std::logic_error("TaskContext::progressRange() can only be called once");
        _reporter = std::make_unique<geometry::occt::ProgressReporter>(
            [this](double fraction) { setProgress(fraction); }, [this] { return cancelled(); });
        return _reporter->start();
    }

    std::optional<double> TaskContext::progress() const
    {
        const std::scoped_lock lock(_mutex);
        return _progress;
    }

    std::string TaskContext::status() const
    {
        const std::scoped_lock lock(_mutex);
        return _status;
    }
} // namespace application::tasks
