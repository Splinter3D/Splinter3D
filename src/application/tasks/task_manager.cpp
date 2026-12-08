#include "task_manager.hpp"

#include "platform/locale/locale_manager.hpp"
#include "platform/logger/logger.hpp"
#include "platform/threading/dispatcher.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <exception>
#include <functional>
#include <optional>
#include <string>
#include <utility>

namespace application::tasks
{
    namespace
    {
        bool overlaps(const std::vector<service::ModelId>& lhs, const std::vector<service::ModelId>& rhs)
        {
            return std::ranges::any_of(lhs, [&](service::ModelId id) {
                return std::ranges::find(rhs, id) != rhs.end();
            });
        }

        std::int64_t nowMs() noexcept
        {
            return std::chrono::duration_cast<std::chrono::milliseconds>(
                       std::chrono::steady_clock::now().time_since_epoch())
                .count();
        }

        // Sets a flag for its lifetime: reset even if a step throws.
        class ScopedFlag
        {
          public:
            explicit ScopedFlag(bool& flag) noexcept : flag_(&flag)
            {
                *flag_ = true;
            }

            ~ScopedFlag()
            {
                *flag_ = false;
            }

            ScopedFlag(const ScopedFlag&)            = delete;
            ScopedFlag& operator=(const ScopedFlag&) = delete;
            ScopedFlag(ScopedFlag&&)                 = delete;
            ScopedFlag& operator=(ScopedFlag&&)      = delete;

          private:
            bool* flag_;
        };

        // Posts fn; out of memory, it is dropped (the caller says what then).
        void tryPost(const TaskManager::Poster& poster, std::function<void()> fn) noexcept
        {
            try
            {
                poster(std::move(fn));
            }
            catch (...) // NOLINT(bugprone-empty-catch): out of memory, see the callers
            {
            }
        }

        // Runs a task's work; its error, if it throws.
        std::optional<std::string> runWork(const std::function<void(TaskContext&)>& work, TaskContext& context)
        {
            try
            {
                work(context);
                return std::nullopt;
            }
            catch (const std::exception& exception)
            {
                return exception.what();
            }
            catch (...)
            {
                return "unknown error";
            }
        }
    } // namespace

    TaskManager::TaskManager(Poster poster)
        : _poster(std::move(poster))
    {
        if (!_poster)
            return; // synchronous: nothing ever waits for workers
        // Called on the releasing (worker) thread: only post a reschedule.
        _capacityToken = platform::threading::Dispatcher::getInstance().onCapacityFreed(
            [this, shared = _shared, poster = _poster] {
                if (shared->rescheduleQueued.exchange(true))
                    return;
                poster([this, shared] {
                    shared->rescheduleQueued = false;
                    if (!shared->stopped)
                        _schedule();
                });
            });
    }

    TaskManager::~TaskManager()
    {
        cancelAllAndWait();
    }

    TaskId TaskManager::submit(Task task)
    {
        if (_shared->stopped)
            return 0; // after cancelAllAndWait(): refused
        const TaskId id = _nextId++;

        Entry entry;
        entry.id   = id;
        entry.task = std::move(task);
        _entries.push_back(std::move(entry));

        if (!_poster)
        {
            _runInline(_entries.back());
            return id;
        }

        // An instant edit on free models: no card, applied right away.
        if (!_entries.back().task.work && _blocker(_entries.back()) == nullptr)
        {
            const Task edit  = _entries.back().task; // apply() may submit more tasks
            auto       error = edit.prepare ? _guarded(edit.prepare) : std::nullopt;
            if (!error && edit.apply)
                error = _guarded([&] {
                    edit.apply();
                    return std::optional<std::string>();
                });
            if (error)
                _fail(*_find(id), std::move(*error)); // a card, so the user sees why
            else
                std::erase_if(_entries, [id](const Entry& other) { return other.id == id; });
            return id;
        }

        _notify(_entries.back());
        _schedule();
        return id;
    }

    void TaskManager::cancel(TaskId id)
    {
        Entry* entry = _find(id);
        if (entry == nullptr)
            return;
        if (entry->state == TaskState::Queued)
        {
            _discard(*entry);
            _remove(id);
            _schedule();
        }
        else if (entry->state == TaskState::Running)
        {
            entry->state = TaskState::Cancelling;
            entry->context->cancel();
            _notify(*entry);
        }
    }

    void TaskManager::dismiss(TaskId id)
    {
        const Entry* entry = _find(id);
        if (entry != nullptr && entry->state == TaskState::Failed)
            _remove(id);
    }

    void TaskManager::cancelAllAndWait()
    {
        // First: once this returns, the listener neither runs nor posts again.
        if (_capacityToken != 0)
        {
            platform::threading::Dispatcher::getInstance().unsubscribe(_capacityToken);
            _capacityToken = 0;
        }
        for (const auto& entry : _entries)
            if (entry.context)
                entry.context->cancel();

        {
            std::unique_lock lock(_shared->mutex);
            _shared->settled.wait(lock, [this] { return _shared->inFlight == 0; });
            _shared->stopped = true;
        }
        for (auto& entry : _entries)
            _discard(entry); // none of them will apply now
        _entries.clear();
    }

    std::size_t TaskManager::pending() const
    {
        return static_cast<std::size_t>(std::count_if(_entries.begin(), _entries.end(), [](const Entry& entry) {
            return entry.state != TaskState::Failed;
        }));
    }

    bool TaskManager::idle() const
    {
        return pending() == 0;
    }

    bool TaskManager::wouldWait(service::ModelId id) const
    {
        const auto mentions = [id](const std::vector<service::ModelId>& ids) {
            return std::ranges::find(ids, id) != ids.end();
        };
        return std::ranges::any_of(_entries, [&](const Entry& entry) {
            return (entry.state != TaskState::Failed && mentions(entry.task.writes)) ||
                   (entry.state == TaskState::Queued && mentions(entry.task.reads));
        });
    }

    bool TaskManager::hasPending(std::string_view operation, service::ModelId id) const
    {
        return std::ranges::any_of(_entries, [&](const Entry& entry) {
            // A cancelling task won't produce anything: it doesn't count.
            return (entry.state == TaskState::Queued || entry.state == TaskState::Running) &&
                   entry.task.operation == operation &&
                   std::ranges::find(entry.task.writes, id) != entry.task.writes.end();
        });
    }

    std::optional<TaskSnapshot> TaskManager::snapshot(TaskId id) const
    {
        const Entry* entry = _find(id);
        if (entry == nullptr)
            return std::nullopt;
        return _snapshot(*entry);
    }

    std::vector<TaskSnapshot> TaskManager::snapshots() const
    {
        std::vector<TaskSnapshot> result(_entries.size());
        std::ranges::transform(_entries, result.begin(), &TaskManager::_snapshot);
        return result;
    }

    void TaskManager::setListener(Listener listener)
    {
        _listener = std::move(listener);
    }

    TaskManager::Entry* TaskManager::_find(TaskId id)
    {
        const auto found =
            std::ranges::find_if(_entries, [id](const Entry& entry) { return entry.id == id; });
        return found == _entries.end() ? nullptr : &*found;
    }

    const TaskManager::Entry* TaskManager::_find(TaskId id) const
    {
        const auto found =
            std::ranges::find_if(_entries, [id](const Entry& entry) { return entry.id == id; });
        return found == _entries.end() ? nullptr : &*found;
    }

    // The earliest unfinished task before `entry` that writes a model `entry` reads or writes.
    const TaskManager::Entry* TaskManager::_blocker(const Entry& entry) const
    {
        for (const auto& earlier : _entries)
        {
            if (earlier.id == entry.id)
                break;
            if (earlier.state == TaskState::Failed)
                continue;
            if (overlaps(earlier.task.writes, entry.task.writes) || overlaps(earlier.task.writes, entry.task.reads))
                return &earlier;
            // A read takes its snapshot when it starts: until then, later
            // writes to what it reads must wait, or it would see them.
            if (earlier.state == TaskState::Queued && overlaps(earlier.task.reads, entry.task.writes))
                return &earlier;
        }
        return nullptr;
    }

    TaskSnapshot TaskManager::_snapshot(const Entry& entry)
    {
        TaskSnapshot result;
        result.id    = entry.id;
        result.name  = entry.task.name;
        result.state = entry.state;
        switch (entry.state)
        {
            case TaskState::Queued:
                result.status = entry.waitingFor.empty() ? platform::locale::tr("tasks.status.queued")
                                                         : platform::locale::tr("tasks.status.queued_waiting", {{"reason", entry.waitingFor}});
                break;
            case TaskState::Running:
                if (entry.context)
                {
                    result.progress = entry.context->progress();
                    result.status   = entry.context->status();
                }
                break;
            case TaskState::Cancelling:
                result.status = platform::locale::tr("tasks.status.cancelling");
                break;
            case TaskState::Failed:
                result.error = entry.error;
                break;
            default:
                break;
        }
        return result;
    }

    // Why a queued task cannot start yet; empty if it can.
    std::string TaskManager::_waitReason(const Entry& entry) const
    {
        if (const Entry* blocker = _blocker(entry))
            return platform::locale::tr("tasks.status.waiting_for_task", {{"name", blocker->task.name}});
        // Until a launched task holds its workers, freeWorkers() still
        // counts them: wait for it (it reschedules once it has them).
        if (entry.task.work &&
            (_shared->launching.load() > 0 || platform::threading::Dispatcher::getInstance().freeWorkers() == 0))
            return platform::locale::tr("tasks.status.waiting_for_workers");
        return {};
    }

    void TaskManager::_schedule()
    {
        if (_scheduling || _shared->stopped)
            return;
        const ScopedFlag scheduling(_scheduling);

        // Starting a task can change _entries (an instant edit is removed), so
        // rescan from the top after each start.
        while (_startNext())
        {
        }
    }

    bool TaskManager::_startNext()
    {
        for (auto& entry : _entries)
        {
            if (entry.state != TaskState::Queued || !_ready(entry))
                continue;
            _start(entry);
            return true;
        }
        return false;
    }

    bool TaskManager::_ready(Entry& entry)
    {
        std::string waitingFor = _waitReason(entry);
        if (waitingFor.empty())
            return true;
        if (waitingFor != entry.waitingFor)
        {
            entry.waitingFor = std::move(waitingFor);
            _notify(entry);
        }
        return false;
    }

    void TaskManager::_start(Entry& entry)
    {
        const TaskId id      = entry.id;
        const auto   prepare = entry.task.prepare; // steps may submit more tasks and move entries
        const auto   apply   = entry.task.apply;
        const bool   hasWork = static_cast<bool>(entry.task.work);
        entry.state          = TaskState::Running;
        entry.waitingFor.clear();

        if (prepare)
        {
            if (auto error = _guarded(prepare))
            {
                _fail(*_find(id), std::move(*error));
                return;
            }
        }
        if (hasWork)
        {
            _launch(*_find(id));
            return;
        }
        if (apply)
        {
            if (auto error = _guarded([&] {
                    apply();
                    return std::optional<std::string>();
                }))
            {
                _fail(*_find(id), std::move(*error));
                return;
            }
        }
        _remove(id);
    }

    void TaskManager::_watchProgress(Entry& entry)
    {
        // At most one notification per kProgressInterval.
        const auto lastPost = std::make_shared<std::atomic<std::int64_t>>(0);
        entry.context->setOnChange([this, shared = _shared, poster = _poster, id = entry.id, lastPost] {
            const std::int64_t now = nowMs();
            if (now - lastPost->load() < kProgressInterval.count())
                return;
            lastPost->store(now);
            poster([this, shared, id] {
                if (!shared->stopped)
                    _progressed(id);
            });
        });
    }

    void TaskManager::_launch(Entry& entry)
    {
        const TaskId id = entry.id;
        entry.context   = std::make_shared<TaskContext>();
        _watchProgress(entry);

        const auto shared  = _shared;
        const auto poster  = _poster;
        const auto error   = std::make_shared<std::optional<std::string>>();
        const auto began   = std::make_shared<std::atomic<bool>>(false);
        const auto work    = entry.task.work;
        const auto context = entry.context;
        _notify(entry); // before the counters: nothing can leak them from here
        {
            const std::scoped_lock lock(shared->mutex);
            ++shared->inFlight;
        }
        ++shared->launching;

        // Out of memory, a reschedule is not posted (the next finish
        // reschedules), nor a finish (the card stays until cancelAllAndWait()).
        const auto run = [this, shared, poster, work, context, error, began] {
            *began = true;
            --shared->launching; // the run holds its workers now: let the next one launch
            tryPost(poster, [this, shared] {
                if (!shared->stopped)
                    _schedule();
            });
            *error = runWork(work, *context);
        };
        // After the budget is released, so _finish() sees the freed workers.
        const auto done = [this, shared, poster, id, error, began] {
            if (!*began) // run() failed before calling us
                --shared->launching;
            // Posted before inFlight drops: cancelAllAndWait() can't return
            // (and the poster's owner go away) before this.
            tryPost(poster, [this, shared, id, error] {
                if (!shared->stopped)
                    _finish(id, *error);
            });
            {
                const std::scoped_lock lock(shared->mutex);
                --shared->inFlight;
            }
            shared->settled.notify_all();
        };
        try
        {
            platform::threading::Dispatcher::getInstance().submit(entry.task.operation, run, done);
        }
        catch (const std::exception& exception)
        {
            {
                const std::scoped_lock lock(shared->mutex);
                --shared->inFlight;
            }
            --shared->launching;
            _fail(*_find(id), exception.what());
        }
    }

    void TaskManager::_finish(TaskId id, std::optional<std::string> error)
    {
        Entry* entry = _find(id);
        if (entry != nullptr)
        {
            if (entry->state == TaskState::Cancelling)
            {
                _discard(*entry);
                _remove(id);
            }
            else if (error)
                _fail(*entry, std::move(*error));
            else
            {
                const auto apply = entry->task.apply;
                try
                {
                    if (apply)
                        apply();
                    _remove(id);
                }
                catch (const std::exception& exception)
                {
                    if (Entry* failed = _find(id))
                        _fail(*failed, exception.what());
                }
            }
        }
        _schedule();
    }

    void TaskManager::_progressed(TaskId id)
    {
        const Entry* entry = _find(id);
        if (entry != nullptr && entry->state == TaskState::Running)
            _notify(*entry);
    }

    void TaskManager::_fail(Entry& entry, std::string error)
    {
        _discard(entry);
        entry.state = TaskState::Failed;
        entry.error = std::move(error);
        entry.waitingFor.clear();
        _notify(entry);
    }

    void TaskManager::_remove(TaskId id)
    {
        const auto found =
            std::ranges::find_if(_entries, [id](const Entry& entry) { return entry.id == id; });
        if (found == _entries.end())
            return;
        const TaskSnapshot last = _snapshot(*found);
        _entries.erase(found);
        if (_poster && _listener)
            _tell(last, true);
    }

    void TaskManager::_notify(const Entry& entry, bool removed)
    {
        if (_poster && _listener)
            _tell(_snapshot(entry), removed);
    }

    void TaskManager::_tell(const TaskSnapshot& shown, bool removed) noexcept
    {
        try
        {
            _listener(shown, removed);
        }
        catch (...)
        {
            // A listener failing to show a card must not break the scheduling.
            platform::logger::reportIgnored("[tasks] task listener");
        }
    }

    void TaskManager::_discard(Entry& entry) noexcept
    {
        const auto discard = std::exchange(entry.task.discard, {}); // once
        if (!discard)
            return;
        try
        {
            discard();
        }
        catch (...)
        {
            // Best effort: a leftover (e.g. a temporary file) is all that is lost.
            platform::logger::reportIgnored("[tasks] discarding a cancelled task's result");
        }
    }

    std::optional<std::string> TaskManager::_guarded(const std::function<std::optional<std::string>()>& step)
    {
        try
        {
            return step();
        }
        catch (const std::exception& exception)
        {
            return std::string(exception.what());
        }
        catch (...)
        {
            return platform::locale::tr("tasks.error.unknown");
        }
    }

    void TaskManager::_runInline(const Entry& entry)
    {
        const TaskId id   = entry.id;
        const Task   task = entry.task; // callbacks may submit more tasks and move entries

        if (task.prepare)
        {
            if (auto error = task.prepare())
            {
                _fail(*_find(id), std::move(*error));
                return;
            }
        }
        try
        {
            if (task.work)
            {
                TaskContext context;
                platform::threading::Dispatcher::getInstance().run(task.operation, [&] { task.work(context); });
            }
            if (task.apply)
                task.apply();
        }
        catch (const std::exception& exception)
        {
            _fail(*_find(id), exception.what());
            return;
        }
        catch (...)
        {
            _fail(*_find(id), platform::locale::tr("tasks.error.unknown"));
            return;
        }
        _remove(id);
    }
} // namespace application::tasks
