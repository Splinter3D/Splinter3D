#include "rendering/renderer/illustrator.hpp"
#include "support/meshes.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstddef>
#include <functional>
#include <thread>
#include <vector>

using namespace rendering;
using Catch::Approx;
using geometry::section::Mesh;
using geometry::section::Monitor;
using geometry::section::Placement;
using renderer::Color;
using tests::support::makeBox;
using tests::support::makeSphere;

namespace
{
    constexpr Color kWhite{255, 255, 255};
    constexpr Color kRed{200, 0, 0};
    constexpr Color kBlue{0, 0, 200};

    std::array<int, 3> at(const Image& image, std::size_t x, std::size_t y)
    {
        const std::size_t i = (y * image.width + x) * 3;
        return {image.rgb[i], image.rgb[i + 1], image.rgb[i + 2]};
    }

    // Only of a colour, whatever the light.
    bool isRed(const std::array<int, 3>& c)
    {
        return c[0] > 60 && c[1] == 0 && c[2] == 0;
    }

    bool isBlue(const std::array<int, 3>& c)
    {
        return c[0] == 0 && c[1] == 0 && c[2] > 60;
    }
} // namespace

TEST_CASE("Illustrator: the camera's axes", "[rendering][illustrator]")
{
    const auto map = OrthographicCamera::from(-90, 90);
    CHECK(length(map.right - geometry::section::Vec3{1, 0, 0}) < 1e-9);
    CHECK(length(map.up - geometry::section::Vec3{0, 1, 0}) < 1e-9);
    const auto front = OrthographicCamera::from(-90, 0);
    CHECK(length(front.right - geometry::section::Vec3{1, 0, 0}) < 1e-9);
    CHECK(length(front.up - geometry::section::Vec3{0, 0, 1}) < 1e-9);
    const auto p = front.project({3, -5, 2});
    CHECK(p.x == Approx(3.0));
    CHECK(p.y == Approx(-2.0)); // up is towards the first row
    CHECK(p.z == Approx(5.0));
}

TEST_CASE("Illustrator: draws what is in front, in its colour, with an outline", "[rendering][illustrator]")
{
    const Figure box(makeBox({-10, -10, 0}, {10, 10, 5}));
    const Figure lid(makeBox({-4, -4, 0}, {4, 4, 5}));
    // From above: a small blue box on a red one, listed first all the same.
    const std::vector<Drawn> scene{{&lid, Placement{{}, {0, 0, 5}}, kBlue, true}, {&box, {}, kRed, true}, {&lid, Placement{{}, {0, 0, -20}}, kBlue, true}};
    const auto               camera = fitted(OrthographicCamera::from(-90, 90), scene, 200, 100, 10.0);
    CHECK(camera.scale == Approx(4.0)); // 20 mm in 80 pixels
    const auto picture = draw(scene, {}, camera, {200, 100, kWhite});
    REQUIRE(picture.image.rgb.size() == 200 * 100 * 3);
    CHECK(at(picture.image, 5, 5) == std::array{255, 255, 255});
    CHECK(isBlue(at(picture.image, 100, 50)));
    CHECK(isRed(at(picture.image, 70, 50)));
    // Dark where one ends, and around the whole.
    for (const std::size_t x : {60U, 84U})
    {
        const auto edge = at(picture.image, x, 50);
        CHECK(edge[0] + edge[1] + edge[2] < 200);
    }

    // Where names go: in the middle of what shows.
    REQUIRE(picture.names.size() == 3);
    REQUIRE(picture.names[0]);
    CHECK(length(picture.names[0]->at - geometry::section::Vec2{100, 50}) < 4.0);
    CHECK(picture.names[0]->room == Approx(16.0).margin(4.0));
    REQUIRE(picture.names[1]);
    CHECK(isRed(at(picture.image, static_cast<std::size_t>(picture.names[1]->at.x), static_cast<std::size_t>(picture.names[1]->at.y))));
    CHECK_FALSE(picture.names[2]); // hidden
}

TEST_CASE("Illustrator: lines are hidden behind figures", "[rendering][illustrator]")
{
    const Figure             box(makeBox({-5, -5, -5}, {5, 5, 5}));
    const std::vector<Drawn> scene{{&box, {}, kRed}};
    auto                     camera = OrthographicCamera::from(-90, 90);
    camera.scale                    = 5.0;
    const std::vector<DrawnLine> lines{{{-9, 0, 0}, {9, 0, 0}, 2.0, kBlue}, {{-9, 3, 20}, {9, 3, 20}, 2.0, kBlue}};
    const auto                   picture = draw(scene, lines, camera, {100, 100, kWhite});
    CHECK(isBlue(at(picture.image, 10, 50)));
    CHECK(isRed(at(picture.image, 50, 50)));
    CHECK(isBlue(at(picture.image, 50, 35)));
}

TEST_CASE("Illustrator: large models are drawn from coarser versions of them, alike", "[rendering][illustrator]")
{
    const Mesh   mesh = makeSphere({0, 0, 0}, 50, 7); // 327 680 triangles
    const Figure ball(mesh);
    REQUIRE(ball.levels().size() > 1);
    for (std::size_t i = 1; i < ball.levels().size(); ++i)
    {
        CHECK(ball.levels()[i].triangles.size() < ball.levels()[i - 1].triangles.size());
        CHECK(ball.levels()[i].cell > ball.levels()[i - 1].cell);
    }
    CHECK(&ball.forPixel(1e-6) == &ball.levels().front());
    CHECK(&ball.forPixel(1e6) == &ball.levels().back());

    const std::vector<Drawn> scene{{&ball, {}, kRed}};
    const auto               camera = fitted(OrthographicCamera::from(-60, 28), scene, 120, 120, 4.0);
    const auto               image  = draw(scene, {}, camera, {120, 120, kWhite}).image;
    std::size_t              red    = 0;
    for (std::size_t y = 0; y < 120; ++y)
        for (std::size_t x = 0; x < 120; ++x)
        {
            const double distance = std::hypot(static_cast<double>(x) - 59.5, static_cast<double>(y) - 59.5);
            const auto   color    = at(image, x, y);
            if (distance < 52.0) // no hole, no speck
                CHECK(isRed(color));
            else if (distance > 60.0)
                CHECK(color == std::array{255, 255, 255});
            red += isRed(color) ? 1U : 0U;
        }
    CHECK(red > 8000);
}

TEST_CASE("Illustrator: the same picture on several threads, and it can be stopped", "[rendering][illustrator]")
{
    Monitor threads;
    threads.parallelFor = [](std::size_t first, std::size_t last, const std::function<void(std::size_t)>& body) {
        std::atomic<std::size_t> next{first};
        std::vector<std::thread> workers;
        for (int t = 0; t < 4; ++t)
            workers.emplace_back([&] {
                for (std::size_t i = next++; i < last; i = next++)
                    body(i);
            });
        for (auto& worker : workers)
            worker.join();
    };
    const Mesh               mesh = makeSphere({0, 0, 0}, 50, 6);
    const Figure             alone(mesh);
    const Figure             shared(mesh, threads);
    const std::vector<Drawn> first{{&alone, {}, kRed, true}};
    const std::vector<Drawn> second{{&shared, {}, kRed, true}};
    const auto               camera = fitted(OrthographicCamera::from(-60, 28), first, 300, 200, 4.0);
    CHECK(draw(first, {}, camera, {300, 200, kWhite}).image.rgb == draw(second, {}, camera, {300, 200, kWhite}, threads).image.rgb);

    Monitor stopped;
    stopped.cancelled = [] { return true; };
    CHECK_THROWS_AS(draw(first, {}, camera, {300, 200, kWhite}, stopped), geometry::section::Cancelled);
}
