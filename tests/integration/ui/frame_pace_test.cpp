#include "ui/framework/occt/frame_pace.hpp"

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>

using Catch::Approx;
using ui::framework::occt::FramePace;

TEST_CASE("Frame pace: evens out when pictures are asked for, and keeps to the clock", "[ui][animation]")
{
    constexpr double kUsual = 1.0 / 60.0;
    FramePace        pace;
    double           clock = 0.0;
    double           shown = 0.0;
    double           worst = 0.0;
    double           told  = 0.0;
    for (int i = 0; i < 600; ++i)
    {
        const double passed = kUsual + 0.003 * std::sin(i * 2.4); // trembles by 3 ms
        const double step   = pace.next(passed);
        clock += passed;
        shown += step;
        if (i > 60)
        {
            worst = std::max(worst, std::abs(step - kUsual));
            told  = std::max(told, std::abs(passed - kUsual));
        }
    }
    CHECK(worst < 0.3 * told);
    CHECK(shown == Approx(clock).margin(0.004));
}

TEST_CASE("Frame pace: after something slow, goes straight to where it should be", "[ui][animation]")
{
    FramePace pace;
    double    clock = 0.0;
    double    shown = 0.0;
    for (int i = 0; i < 100; ++i)
    {
        const double passed = i == 50 ? 0.1 : 0.016;
        clock += passed;
        shown += pace.next(passed);
        CHECK(shown == Approx(clock).margin(0.002));
    }
    // A faster screen: soon at its pace.
    for (int i = 0; i < 100; ++i)
        (void) pace.next(0.007);
    CHECK(pace.next(0.007) == Approx(0.007).margin(2e-4));
}
