#include "platform/threading/dispatcher.hpp"
#include "platform/threading/execution_context.hpp"
#include "platform/threading/loop_team.hpp"

#include <algorithm>
#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstddef>
#include <functional>
#include <mutex>
#include <set>
#include <stdexcept>
#include <thread>
#include <vector>

using platform::threading::Dispatcher;
using platform::threading::ExecutionContext;
using platform::threading::LoopTeam;

namespace
{
    // Runs an operation in a team of that many threads, if the machine has them.
    void withTeam(std::size_t threads, const std::function<void(LoopTeam&)>& operation)
    {
        Dispatcher&                   dispatcher = Dispatcher::getInstance();
        const ExecutionContext::Scope scope(ExecutionContext{"test.loop_team", std::min(threads, dispatcher.total())});
        LoopTeam::run(dispatcher, operation);
    }
} // namespace

TEST_CASE("LoopTeam: visits every index exactly once, nested loops included", "[platform][threading]")
{
    std::vector<std::atomic<int>> visits(4000);
    withTeam(4, [&](LoopTeam& team) {
        team.parallelFor(0, 40, [&](std::size_t i) { team.parallelFor(i * 100, (i + 1) * 100, [&](std::size_t j) { ++visits[j]; }); });
        team.parallelFor(5, 5, [&](std::size_t j) { ++visits[j]; });
        team.parallelFor(7, 3, [&](std::size_t j) { ++visits[j]; });
    });
    for (const auto& count : visits)
        REQUIRE(count == 1);
}

TEST_CASE("LoopTeam: the operation runs on the calling thread", "[platform][threading]")
{
    std::thread::id thread;
    int             runs = 0;
    withTeam(4, [&](LoopTeam& /*team*/) {
        thread = std::this_thread::get_id();
        ++runs;
    });
    CHECK(thread == std::this_thread::get_id());
    CHECK(runs == 1);
}

TEST_CASE("LoopTeam: threads done with their part help with the largest", "[platform][threading]")
{
    if (Dispatcher::getInstance().total() < 4)
        SKIP("needs 4 threads");
    std::mutex                mutex;
    std::set<std::thread::id> helpers;
    withTeam(4, [&](LoopTeam& team) {
        // Three parts have nothing to do; the last, a loop: it gets every thread, not a quarter of them.
        team.parallelFor(0, 4, [&](std::size_t part) {
            if (part != 3)
                return;
            const auto start = std::chrono::steady_clock::now();
            team.parallelFor(0, 400, [&](std::size_t) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                const std::scoped_lock lock(mutex);
                helpers.insert(std::this_thread::get_id());
            });
            CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(10));
        });
    });
    // All four on an idle machine; at least more than one on any.
    CHECK(helpers.size() > 1);
    CHECK(helpers.size() <= 4);
}

TEST_CASE("LoopTeam: exceptions reach the caller and the team goes on", "[platform][threading]")
{
    std::atomic<int> after  = 0;
    bool             caught = false;
    withTeam(4, [&](LoopTeam& team) {
        try
        {
            team.parallelFor(0, 64, [&](std::size_t i) {
                team.parallelFor(0, 64, [&](std::size_t j) {
                    if (i == 5 && j == 7)
                        throw std::runtime_error("boom");
                });
            });
        }
        catch (const std::runtime_error&)
        {
            caught = true;
        }
        team.parallelFor(0, 64, [&](std::size_t) { ++after; });
    });
    CHECK(caught);
    CHECK(after == 64);

    CHECK_THROWS_AS(withTeam(4, [](LoopTeam&) { throw std::logic_error("the operation itself"); }), std::logic_error);
}

TEST_CASE("LoopTeam: one thread is a plain loop", "[platform][threading]")
{
    std::vector<std::size_t> order;
    withTeam(1, [&](LoopTeam& team) {
        team.parallelFor(0, 3, [&](std::size_t i) { team.parallelFor(0, 2, [&](std::size_t j) { order.push_back(i * 2 + j); }); });
    });
    CHECK(order == std::vector<std::size_t>{0, 1, 2, 3, 4, 5});
}
