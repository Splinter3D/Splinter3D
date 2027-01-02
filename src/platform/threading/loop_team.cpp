#include "loop_team.hpp"

#include "dispatcher.hpp"

#include <algorithm>
#include <atomic>
#include <exception>
#include <thread>
#include <utility>

namespace platform::threading
{
    struct LoopTeam::Loop
    {
        const std::function<void(std::size_t)>* body   = nullptr; // valid until remaining reaches 0
        const Loop*                             parent = nullptr; // the loop it is nested in: alive for as long as this one is open
        std::size_t                             first  = 0;
        std::size_t                             count  = 0;
        std::size_t                             slice  = 1; // indices claimed at once
        std::size_t                             slices = 0;

        std::atomic<std::size_t> next{0}; // slice to claim
        std::atomic<std::size_t> remaining{0};
        std::atomic<bool>        failed{false};
        std::exception_ptr       error; // guarded by the team's mutex
    };

    namespace
    {
        // Slices per thread when the range has enough indices: as in WorkerPool.
        constexpr std::size_t kSlicesPerThread = 16;

        // The loop whose body this thread is in.
        thread_local const void* currentLoop = nullptr;
    } // namespace

    LoopTeam::LoopTeam(std::size_t threads)
        : _threads(threads)
    { }

    LoopTeam::~LoopTeam() = default;

    void LoopTeam::run(Dispatcher& dispatcher, const std::function<void(LoopTeam&)>& operation)
    {
        const std::size_t threads = std::max<std::size_t>(Dispatcher::nproc(), 1);
        LoopTeam          team(threads);
        const auto        caller = std::this_thread::get_id();
        // One slice per worker, each of which keeps it until the operation is over: there always is one for the caller.
        dispatcher.parallelFor(0, threads, [&](std::size_t /*worker*/) {
            if (std::this_thread::get_id() != caller || team._over)
            {
                team._serve();
                return;
            }
            // However the operation ends, the others are let go.
            struct Release
            {
                LoopTeam& team;

                explicit Release(LoopTeam& of)
                    : team(of)
                { }
                Release(const Release&)            = delete;
                Release& operator=(const Release&) = delete;
                Release(Release&&)                 = delete;
                Release& operator=(Release&&)      = delete;

                ~Release()
                {
                    {
                        const std::scoped_lock lock(team._mutex);
                        team._over = true;
                    }
                    team._changed.notify_all();
                }
            };
            const Release release(team);
            const void*   outer = std::exchange(currentLoop, nullptr); // of another team, if any
            try
            {
                operation(team);
            }
            catch (...)
            {
                currentLoop = outer;
                throw;
            }
            currentLoop = outer;
        });
    }

    void LoopTeam::parallelFor(std::size_t first, std::size_t last, const std::function<void(std::size_t)>& body)
    {
        if (first >= last)
            return;
        if (_threads == 1 || last - first == 1)
        {
            for (std::size_t i = first; i < last; ++i)
                body(i);
            return;
        }

        const auto loop = std::make_shared<Loop>();
        loop->body      = &body;
        loop->parent    = static_cast<const Loop*>(currentLoop);
        loop->first     = first;
        loop->count     = last - first;
        loop->slice     = std::max<std::size_t>(loop->count / (_threads * kSlicesPerThread), 1);
        loop->slices    = (loop->count + loop->slice - 1) / loop->slice;
        loop->remaining = loop->slices;
        {
            const std::scoped_lock lock(_mutex);
            _loops.push_back(loop);
        }
        _changed.notify_all();
        _claim(loop);

        // Until the others are done with their slices, help with the loops nested in them.
        std::unique_lock lock(_mutex);
        while (loop->remaining != 0)
        {
            if (const auto nested = _open(loop.get()))
            {
                lock.unlock();
                _claim(nested);
                lock.lock();
            }
            else
                _changed.wait(lock);
        }
        std::erase(_loops, loop);
        if (loop->error)
            std::rethrow_exception(loop->error);
    }

    void LoopTeam::_serve()
    {
        std::unique_lock lock(_mutex);
        for (;;)
        {
            if (const auto loop = _open(nullptr))
            {
                lock.unlock();
                _claim(loop);
                lock.lock();
            }
            else if (_over)
                return;
            else
                _changed.wait(lock);
        }
    }

    std::shared_ptr<LoopTeam::Loop> LoopTeam::_open(const Loop* within) const
    {
        for (const auto& loop : _loops)
        {
            if (loop->next >= loop->slices)
                continue;
            const Loop* ancestor = loop->parent;
            while (within != nullptr && ancestor != nullptr && ancestor != within)
                ancestor = ancestor->parent;
            if (ancestor == within || within == nullptr)
                return loop;
        }
        return nullptr;
    }

    void LoopTeam::_claim(const std::shared_ptr<Loop>& loop)
    {
        const void* outer = std::exchange(currentLoop, loop.get());
        for (std::size_t k = loop->next++; k < loop->slices; k = loop->next++)
        {
            try
            {
                const std::size_t end = std::min((k + 1) * loop->slice, loop->count);
                for (std::size_t i = k * loop->slice; i < end && !loop->failed; ++i)
                    (*loop->body)(loop->first + i);
            }
            catch (...)
            {
                const std::scoped_lock lock(_mutex);
                if (!loop->error)
                    loop->error = std::current_exception();
                loop->failed = true;
            }
            if (--loop->remaining == 0)
            {
                {
                    const std::scoped_lock lock(_mutex); // not between the caller's check and its wait
                }
                _changed.notify_all();
            }
        }
        currentLoop = outer;
    }
} // namespace platform::threading
