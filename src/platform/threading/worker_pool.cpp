#include "worker_pool.hpp"

#include "execution_context.hpp"

#include <algorithm>
#include <atomic>
#include <exception>
#include <memory>
#include <optional>
#include <utility>

namespace platform::threading
{
    namespace
    {
        // Shared by one parallelFor() call and its queued claimers; outlives
        // the call if a claimer is still signalling when the caller returns.
        struct Batch
        {
            const std::function<void(std::size_t)>* body = nullptr; // valid until remaining reaches 0
            std::optional<ExecutionContext>         context;        // the caller's
            std::size_t                             first  = 0;
            std::size_t                             blocks = 1; // block k: base (+1 for the first `extra`) indices
            std::size_t                             base   = 0;
            std::size_t                             extra  = 0;
            // Nested work's budget: one block per claimer gives block k share
            // k; otherwise each claimer keeps its own share for every block it
            // runs. Either way the blocks running at once share maxWorkers.
            std::size_t share         = 1;
            std::size_t spare         = 0;
            bool        sharePerBlock = true;

            std::atomic<std::size_t> next{0};     // next block to claim
            std::atomic<std::size_t> claimers{0}; // claimers started so far: each one's index
            std::atomic<std::size_t> remaining{0};
            std::mutex               mutex;
            std::condition_variable  done;
            std::exception_ptr       error;

            // Runs blocks until none is left to claim.
            void claim()
            {
                const std::size_t claimer = claimers++;
                for (std::size_t k = next++; k < blocks; k = next++)
                    runBlock(k, claimer);
            }

            void runBlock(std::size_t k, std::size_t claimer)
            {
                const std::size_t begin = first + k * base + std::min(k, extra);
                const std::size_t end   = begin + base + (k < extra ? 1 : 0);
                try
                {
                    std::optional<ExecutionContext> blockContext = context;
                    const std::size_t               owner        = sharePerBlock ? k : claimer;
                    if (blockContext)
                        blockContext->budget = share + (owner < spare ? 1 : 0);
                    const ExecutionContext::Scope scope(std::move(blockContext));
                    for (std::size_t i = begin; i < end; ++i)
                        (*body)(i);
                }
                catch (...)
                {
                    const std::scoped_lock lock(mutex);
                    if (!error)
                        error = std::current_exception();
                }
                if (--remaining == 0)
                {
                    const std::scoped_lock lock(mutex);
                    done.notify_all();
                }
            }
        };
    } // namespace

    WorkerPool::WorkerPool(std::size_t threads)
    {
        const std::size_t count = std::max<std::size_t>(threads, 1);
        _threads.reserve(count);
        for (std::size_t i = 0; i < count; ++i)
            _threads.emplace_back(&WorkerPool::_workerLoop, this);
    }

    WorkerPool::~WorkerPool()
    {
        {
            const std::scoped_lock lock(_mutex);
            _stopping = true;
        }
        _wake.notify_all();
        for (auto& thread : _threads)
            thread.join();
    }

    std::size_t WorkerPool::size() const noexcept
    {
        return _threads.size();
    }

    void WorkerPool::parallelFor(std::size_t first, std::size_t last, std::size_t maxWorkers,
                                 const std::function<void(std::size_t)>& body)
    {
        if (first >= last)
            return;

        // Up to maxWorkers claimers (the caller and queued tasks) take blocks
        // from a shared counter. With more indices than claimers, the range
        // is cut into several blocks per claimer, so a claimer on a faster
        // core, or one that started earlier, takes more of them: one equal
        // slice per worker left every call waiting for its slowest core
        // (efficiency cores), or, when fewer threads than maxWorkers were
        // free (a call from a pool thread), for a slice no thread could take
        // until another finished.
        const std::size_t count    = last - first;
        const std::size_t budget   = std::max<std::size_t>(maxWorkers, 1);
        const std::size_t claimers = std::min(budget, count);

        auto batch           = std::make_shared<Batch>();
        batch->body          = &body;
        batch->context       = ExecutionContext::current();
        batch->first         = first;
        batch->blocks        = count <= claimers ? count : std::min(count, claimers * kBlocksPerClaimer);
        batch->base          = count / batch->blocks;
        batch->extra         = count % batch->blocks;
        batch->share         = budget / claimers;
        batch->spare         = budget % claimers;
        batch->sharePerBlock = batch->blocks == claimers;
        batch->remaining     = batch->blocks;

        try
        {
            const std::scoped_lock lock(_mutex);
            for (std::size_t k = 1; k < claimers; ++k)
                _queue.emplace_back([batch] { batch->claim(); });
        }
        catch (...) // NOLINT(bugprone-empty-catch): out of memory, see below
        {
            // Out of memory while queueing: fewer workers help, the calling
            // thread claims every slice left over just below.
        }
        if (claimers > 1)
            _wake.notify_all();

        batch->claim();

        {
            std::unique_lock lock(batch->mutex);
            batch->done.wait(lock, [&] { return batch->remaining == 0; });
        }

        if (batch->error)
            std::rethrow_exception(batch->error);
    }

    void WorkerPool::post(std::function<void()> task)
    {
        {
            const std::scoped_lock lock(_mutex);
            _queue.emplace_back([task = std::move(task)] {
                const ExecutionContext::Scope scope(std::optional<ExecutionContext>{});
                task();
            });
        }
        _wake.notify_one();
    }

    void WorkerPool::_workerLoop()
    {
        for (;;)
        {
            Task task;
            {
                std::unique_lock lock(_mutex);
                _wake.wait(lock, [this] { return _stopping || !_queue.empty(); });
                if (_queue.empty())
                    return;
                task = std::move(_queue.front());
                _queue.pop_front();
            }
            task();
        }
    }
} // namespace platform::threading
