#pragma once

#include <condition_variable>
#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

namespace platform::threading
{
    class Dispatcher;

    /**
     * @brief The threads of one operation, shared by all its loops, nested
     * ones included.
     *
     * Dispatcher::parallelFor() gives each slice of a loop a fixed share of
     * the operation's workers, for the loops nested in it. When slices are
     * uneven (a large part of a model beside small ones), the threads of those
     * that are done stay idle while the largest goes on with its own few. In a
     * team, a thread with nothing left to do helps with any loop still open,
     * the outermost first: large pieces of work before small ones.
     *
     * The operation still uses no more workers than the Dispatcher gave it:
     * the team is one Dispatcher::parallelFor() for as long as run() lasts.
     */
    class LoopTeam final
    {
      public:
        /**
         * @brief Calls operation(team) on this thread, the other workers of
         * the current Dispatcher::run() waiting for loops of team.parallelFor().
         * What the operation throws is rethrown.
         */
        static void run(Dispatcher& dispatcher, const std::function<void(LoopTeam&)>& operation);

        LoopTeam(const LoopTeam&)            = delete;
        LoopTeam& operator=(const LoopTeam&) = delete;
        LoopTeam(LoopTeam&&)                 = delete;
        LoopTeam& operator=(LoopTeam&&)      = delete;
        ~LoopTeam();

        /**
         * @brief Calls body(i) once for each i in [first, last), on any thread
         * of the team, and returns when all calls are done. To be called from
         * the operation, or from another loop's body. Once a call throws, those
         * not started yet are dropped and the first exception is rethrown here.
         */
        void parallelFor(std::size_t first, std::size_t last, const std::function<void(std::size_t)>& body);

      private:
        struct Loop;

        explicit LoopTeam(std::size_t threads);

        // Runs slices of open loops until the operation is over.
        void _serve();
        // The first loop opened that has slices left to claim, among those nested in `within` if given. Called with the lock held.
        [[nodiscard]] std::shared_ptr<Loop> _open(const Loop* within) const;
        // Claims slices of a loop until none is left.
        void _claim(const std::shared_ptr<Loop>& loop);

        const std::size_t                  _threads;
        std::mutex                         _mutex;
        std::condition_variable            _changed; // a loop opened or was done, or the operation is over
        std::vector<std::shared_ptr<Loop>> _loops;   // open ones, in the order they were
        bool                               _over = false;
    };
} // namespace platform::threading
