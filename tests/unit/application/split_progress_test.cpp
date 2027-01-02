#include "application/service/split_progress.hpp"

#include <catch2/catch_test_macros.hpp>

using application::service::SplitProgress;
using application::service::SplitStage;

TEST_CASE("SplitProgress: keeps what came since it was last asked", "[unit][application][section]")
{
    SplitProgress progress;
    CHECK(progress.status().stage == SplitStage::Reading);
    progress.entered(SplitStage::Cutting);
    progress.cut({{{0, 0, 0}, {1, 0, 0}}});
    progress.cut({{{0, 0, 1}, {1, 0, 1}}});
    CHECK(progress.takeNews().cuts.size() == 2);
    CHECK(progress.takeNews().cuts.empty());
    progress.entered(SplitStage::Joining);
    progress.joined({{1, 2, 3}, {4, 5, 6}, {7, 8, 9}});
    CHECK(progress.takeNews().joints.size() == 3);
    const auto status = progress.status();
    CHECK(status.stage == SplitStage::Joining);
    CHECK(status.cuts == 2);
    CHECK(status.joints == 3);
}
