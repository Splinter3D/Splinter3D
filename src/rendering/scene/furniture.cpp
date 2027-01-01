#include "furniture.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <vector>

namespace rendering::scene
{
    namespace
    {
        constexpr double kDeskTop = 40.0; // how thick it is

        // A bar between two points, as a box that stops light.
        void post(const Builder& at, const Vec3& base, double width, double depth, double height, const Material& material)
        {
            at.box(base, {width, depth, height}, material, 2.0);
        }

        // Drawn flat on a wall: X to the right, Y up, Z out of it.
        Builder onWall(const Builder& wall, const Vec3& at)
        {
            return wall.at(at, 0.0, 90.0);
        }

        void addHammer(const Builder& wall)
        {
            wall.box({0.0, -40.0, 6.0}, {26.0, 200.0, 18.0}, materials::wood(), 7.0);
            wall.box({0.0, -95.0, 4.0}, {32.0, 110.0, 24.0}, materials::orange(), 9.0);
            wall.box({-8.0, 74.0, 2.0}, {92.0, 28.0, 27.0}, materials::steel(), 4.0);
            wall.at({38.0, 74.0, 15.5}, 90.0, -90.0).cylinder({0.0, 0.0, 0.0}, 17.0, 26.0, materials::steel(), 2.0);
        }

        void addWrench(const Builder& wall, double length)
        {
            const double s = length / 200.0;
            // An open jaw on top, a ring at the foot.
            const std::array<Vec2, 20> outline{{{-7 * s, -70 * s}, {7 * s, -70 * s}, {8 * s, 62 * s}, {20 * s, 74 * s}, {23 * s, 92 * s}, {17 * s, 106 * s}, {10 * s, 110 * s}, {9 * s, 88 * s}, {3 * s, 82 * s}, {-6 * s, 84 * s}, {-9 * s, 92 * s}, {-5 * s, 112 * s}, {-13 * s, 108 * s}, {-21 * s, 96 * s}, {-22 * s, 80 * s}, {-15 * s, 68 * s}, {-8 * s, 60 * s}, {-7.5 * s, 20 * s}, {-7.2 * s, -20 * s}, {-7.1 * s, -50 * s}}};
            wall.plate({0.0, 0.0, 6.0}, outline, 7.0 * s, materials::steel());
            const std::array<Vec2, 5> ring{{{11 * s, 0.0}, {17 * s, 0.0}, {17 * s, 9 * s}, {11 * s, 9 * s}, {11 * s, 0.0}}};
            wall.lathe({0.0, -82 * s, 5.0}, ring, materials::steel());
        }

        void addScrewdriver(const Builder& wall, std::uint32_t rgb, double shaft)
        {
            const Builder             up = wall.at({0.0, -60.0, 20.0}, 0.0, -90.0);
            const std::array<Vec2, 8> handle{{{0, 0}, {12, 1}, {15, 8}, {14, 60}, {10, 78}, {12, 90}, {7, 98}, {0, 99}}};
            up.lathe({0.0, 0.0, 0.0}, handle, materials::plastic(rgb, 0.6), 18);
            up.cylinder({0.0, 0.0, 98.0}, 3.0, shaft, materials::steel(), 0.5, 10);
        }

        void addPliers(const Builder& wall, std::uint32_t rgb)
        {
            for (const double side : {-1.0, 1.0})
            {
                const std::array<Vec3, 6> handle{{{side * 4, 18, 14}, {side * 15, 2, 14}, {side * 23, -28, 14}, {side * 25, -62, 14}, {side * 21, -94, 14}, {side * 16, -112, 14}}};
                wall.bar(rounded(handle), 6.5, materials::plastic(rgb, 0.4), 10);
            }
            const std::array<Vec2, 9> jaws{{{-9, 14}, {9, 14}, {15, 28}, {13, 44}, {5, 72}, {2, 78}, {-5, 72}, {-13, 44}, {-15, 28}}};
            wall.plate({0.0, 0.0, 7.0}, jaws, 13.0, materials::steel());
            wall.cylinder({0.0, 27.0, 6.0}, 8.0, 16.0, materials::charcoal(), 1.0, 16);
        }

        void addSaw(const Builder& wall)
        {
            const std::array<Vec2, 5> blade{{{-150, -45}, {250, -28}, {250, 18}, {-150, 62}, {-162, 20}}};
            wall.plate({0.0, 0.0, 14.0}, blade, 2.0, materials::steel());
            const std::array<Vec2, 9> grip{{{-150, -62}, {-132, -20}, {-136, 40}, {-150, 78}, {-196, 74}, {-226, 44}, {-236, -10}, {-226, -56}, {-190, -74}}};
            wall.plate({0.0, 0.0, 6.0}, grip, 20.0, materials::wood());
        }

        void addTape(const Builder& wall, std::uint32_t rgb)
        {
            const std::array<Vec2, 5> ring{{{38, 0}, {55, 0}, {55, 48}, {38, 48}, {38, 0}}};
            wall.lathe({0.0, 0.0, 4.0}, ring, materials::plastic(rgb, 0.5));
        }

        void addSquare(const Builder& wall)
        {
            wall.box({0.0, 0.0, 6.0}, {28.0, 130.0, 16.0}, materials::wood(), 2.0);
            wall.box({125.0, 52.0, 12.0}, {230.0, 42.0, 2.5}, {materials::steel().colour, Finish::Ruler, 0.6}, 0.4);
        }

        void addBin(const Builder& at, const Vec3& base, const Vec3& size, const Material& material)
        {
            at.box(base, size, material, 6.0);
            at.box(base + Vec3{0.0, -size.y / 2.0 - 1.0, size.z * 0.28}, {size.x * 0.5, 4.0, size.z * 0.3}, materials::plastic(0xF2F1EC, 0.1), 1.0);
            at.box(base + Vec3{0.0, -size.y / 2.0 - 6.0, size.z * 0.82}, {size.x * 0.4, 16.0, 7.0}, material, 3.0);
        }
    } // namespace

    Vec3 light(std::uint32_t rgb)
    {
        const auto channel = [rgb](unsigned shift) {
            const double value = ((rgb >> shift) & 0xFFU) / 255.0;
            return value <= 0.04045 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
        };
        return {channel(16), channel(8), channel(0)};
    }

    namespace materials
    {
        Material wood()
        {
            return {light(0xC79A63), Finish::Wood, 0.35};
        }

        Material steel()
        {
            return {light(0xC6CACE), Finish::Metal, 0.75};
        }

        Material black()
        {
            return {light(0x202327), Finish::Plain, 0.35};
        }

        Material charcoal()
        {
            return {light(0x353C46), Finish::Plain, 0.4};
        }

        Material orange()
        {
            return {light(0xF0922B), Finish::Plain, 0.4};
        }

        Material plastic(std::uint32_t rgb, double gloss)
        {
            return {light(rgb), Finish::Plain, gloss};
        }
    } // namespace materials

    void addDesk(const Builder& floor)
    {
        const double height = kDesk.z - kDeskTop;
        floor.box({0.0, 0.0, height}, {kDesk.x, kDesk.y, kDeskTop}, materials::wood(), 4.0, 22.0);
        for (const double x : {-kDesk.x / 2.0 + 90.0, kDesk.x / 2.0 - 90.0})
        {
            for (const double y : {-kDesk.y / 2.0 + 70.0, kDesk.y / 2.0 - 70.0})
                post(floor, {x, y, 0.0}, 50.0, 50.0, height, materials::black());
            floor.box({x, 0.0, height - 50.0}, {50.0, kDesk.y - 190.0, 50.0}, materials::black(), 2.0);
            floor.box({x, 0.0, 90.0}, {50.0, kDesk.y - 190.0, 50.0}, materials::black(), 2.0);
        }
        floor.box({0.0, kDesk.y / 2.0 - 70.0, height - 90.0}, {kDesk.x - 230.0, 30.0, 90.0}, materials::black(), 2.0);

        const Builder drawers = floor.at({760.0, 10.0, 0.0});
        for (const double x : {-170.0, 170.0})
            for (const double y : {-240.0, 240.0})
                drawers.cylinder({x, y, 0.0}, 24.0, 50.0, materials::black(), 6.0, 14);
        drawers.box({0.0, 0.0, 50.0}, {430.0, 600.0, 590.0}, materials::charcoal(), 5.0, 120.0);
        double z = 66.0;
        for (const double front : {250.0, 150.0, 150.0})
        {
            drawers.box({0.0, -305.0, z}, {412.0, 18.0, front - 8.0}, materials::charcoal(), 3.0, 120.0);
            drawers.box({0.0, -322.0, z + front - 44.0}, {150.0, 18.0, 10.0}, materials::steel(), 4.0);
            z += front;
        }
    }

    void addPrintPlate(const Builder& top, const Vec2& size, bool isRound)
    {
        const Material plate{light(0x3B3F45), Finish::Plate, 0.3};
        if (isRound)
        {
            const double r = size.x / 2.0;
            top.cylinder({0.0, 0.0, -14.0}, r + 8.0, 11.0, materials::black(), 2.0, 64);
            // Rings, for the light to change from the middle to the edge.
            const std::array<Vec2, 9> rings{{{0.0, -2.5}, {r, -2.5}, {r, 0.0}, {r * 0.85, 0.0}, {r * 0.7, 0.0}, {r * 0.5, 0.0}, {r * 0.3, 0.0}, {r * 0.1, 0.0}, {0.0, 0.0}}};
            top.lathe({0.0, 0.0, 0.0}, rings, plate, 64);
            return;
        }
        top.box({0.0, 0.0, -14.0}, {size.x + 14.0, size.y + 14.0, 11.0}, materials::black(), 2.0);
        top.box({0.0, 0.0, -2.5}, {size.x, size.y, 2.5}, plate, 0.4, std::max(size.x, size.y) / 14.0);
        // What it is lifted off by.
        top.box({0.0, -size.y / 2.0 - 11.0, -2.5}, {std::min(size.x * 0.4, 90.0), 24.0, 2.5}, plate, 0.4);
        for (const double x : {-1.0, 1.0})
            for (const double y : {-1.0, 1.0})
                top.cylinder({x * (size.x / 2.0 + 1.0), y * (size.y / 2.0 + 1.0), -3.0}, 4.0, 1.6, materials::steel(), 0.5, 14);
    }

    void addPedestal(const Builder& floor, const Vec2& top, double height)
    {
        constexpr double kFoot = 50.0;
        floor.box({0.0, 0.0, 0.0}, {top.x - 80.0, top.y - 80.0, kFoot}, materials::black(), 2.0);
        floor.box({0.0, 0.0, kFoot}, {top.x, top.y, height - kFoot}, {light(0xEDEBE6), Finish::Plaster, 0.25}, 3.0, 55.0);
    }

    void addPrinter(const Builder& desk)
    {
        for (const double x : {-160.0, 160.0})
            for (const double y : {-170.0, 170.0})
                desk.cylinder({x, y, 0.0}, 16.0, 14.0, materials::black(), 3.0, 14);
        desk.box({0.0, 0.0, 14.0}, {380.0, 410.0, 46.0}, materials::charcoal(), 8.0, 60.0);
        desk.box({0.0, -206.0, 24.0}, {120.0, 8.0, 28.0}, materials::black(), 2.0);
        const Material screen{{0.35, 0.95, 1.5}, Finish::Light, 0.0};
        desk.box({0.0, -209.0, 29.0}, {64.0, 4.0, 18.0}, screen, 0.5);

        // The bed, a print on it.
        desk.box({0.0, -10.0, 66.0}, {240.0, 240.0, 8.0}, materials::black(), 2.0);
        desk.box({0.0, -10.0, 74.0}, {230.0, 230.0, 2.0}, {light(0x3B3F45), Finish::Plate, 0.3}, 0.4, 40.0);
        const std::array<Vec2, 11> vase{{{0, 0}, {24, 0}, {33, 16}, {37, 36}, {33, 58}, {22, 78}, {18, 90}, {16, 90}, {20, 76}, {30, 56}, {0, 50}}};
        desk.lathe({-20.0, 0.0, 76.0}, vase, {materials::orange().colour, Finish::Strands, 0.5}, 32);

        // The frame, and what moves on it.
        for (const double x : {-185.0, 185.0})
            post(desk, {x, 60.0, 40.0}, 32.0, 42.0, 420.0, materials::charcoal());
        desk.box({0.0, 60.0, 460.0}, {402.0, 42.0, 30.0}, materials::charcoal(), 4.0);
        desk.box({0.0, 34.0, 214.0}, {380.0, 22.0, 24.0}, materials::steel(), 2.0);
        for (const double x : {-152.0, 152.0})
            desk.cylinder({x, 60.0, 50.0}, 4.0, 410.0, materials::steel(), 0.5, 10);
        desk.box({-20.0, 8.0, 186.0}, {62.0, 56.0, 78.0}, materials::orange(), 6.0);
        desk.at({-20.0, -20.0, 226.0}, 0.0, 90.0).cylinder({0.0, 0.0, 0.0}, 20.0, 6.0, materials::black(), 1.5, 20);
        const std::array<Vec2, 5> nozzle{{{0, 0}, {1.5, 0}, {6, 8}, {6, 20}, {0, 20}}};
        desk.lathe({-20.0, 6.0, 168.0}, nozzle, {light(0xC99A3C), Finish::Metal, 0.7}, 14);
        addSpool(desk.at({0.0, 60.0, 590.0}, 90.0, 90.0).at({0.0, 0.0, -34.0}), 0x2E86DE);
        desk.box({0.0, 60.0, 490.0}, {24.0, 24.0, 100.0}, materials::charcoal(), 3.0);
        const std::array<Vec3, 7> cable{{{-20, 36, 262}, {-24, 62, 330}, {10, 96, 380}, {80, 112, 360}, {140, 112, 260}, {160, 112, 150}, {160, 112, 62}}};
        desk.bar(cable, 5.0, materials::black());
    }

    lights::Lamp addDeskLamp(const Builder& desk, const Vec3& brightness)
    {
        desk.cylinder({0.0, 0.0, 0.0}, 85.0, 18.0, materials::black(), 5.0, 32);
        const std::array<Vec3, 2> low{{{0, 0, 16}, {-60, 30, 330}}};
        const std::array<Vec3, 2> high{{{-60, 30, 330}, {150, -60, 560}}};
        desk.bar(low, 7.0, materials::black(), 12);
        desk.bar(high, 7.0, materials::black(), 12);
        desk.at({-60.0, 42.0, 330.0}, 0.0, 90.0).cylinder({0.0, 0.0, 0.0}, 15.0, 24.0, materials::steel(), 2.0, 18);

        const Builder             head = desk.at({165.0, -66.0, 500.0}, 20.0, 18.0);
        const std::array<Vec2, 9> shade{{{72, 0}, {75, 2}, {70, 24}, {46, 58}, {26, 72}, {24, 92}, {0, 94}, {0, 60}, {40, 52}}};
        head.lathe({0.0, 0.0, 0.0}, std::span(shade).first(7), materials::orange(), 32);
        const Vec3 tone = brightness * (1.0 / std::max(brightness.x, 1e-9));
        head.cylinder({0.0, 0.0, 1.0}, 66.0, 3.0, {tone * 3.0, Finish::Light, 0.0}, 0.5, 32);
        // Just under it: nothing of the lamp itself stops its light.
        const Vec3 corner = head.place({-50.0, 50.0, -3.0});
        return {corner, head.place({50.0, 50.0, -3.0}) - corner, head.place({-50.0, -50.0, -3.0}) - corner, brightness};
    }

    void addMug(const Builder& desk)
    {
        const Material             glaze = materials::plastic(0xF3F1EA, 0.7);
        const std::array<Vec2, 10> wall{{{0, 0}, {34, 0}, {39, 3}, {41, 10}, {41, 92}, {39, 95}, {37, 92}, {37, 74}, {0, 74}, {0, 74}}};
        desk.lathe({0.0, 0.0, 0.0}, std::span(wall).first(8), glaze, 36);
        desk.cylinder({0.0, 0.0, 70.0}, 37.5, 4.0, materials::plastic(0x2B1A10, 0.9), 0.2, 36);
        const std::array<Vec3, 7> handle{{{38, 0, 78}, {58, 0, 80}, {70, 0, 68}, {72, 0, 50}, {66, 0, 32}, {54, 0, 22}, {38, 0, 20}}};
        desk.bar(rounded(handle), 5.5, glaze, 12);
    }

    void addPencils(const Builder& desk)
    {
        const std::array<Vec2, 6> cup{{{0, 0}, {38, 0}, {40, 3}, {40, 100}, {37, 100}, {37, 20}}};
        desk.lathe({0.0, 0.0, 0.0}, cup, materials::charcoal(), 32);
        constexpr std::array<std::uint32_t, 5> kColours{0xF0922B, 0x2E86DE, 0xD94A3A, 0xE8C33A, 0x3C9D5B};
        for (std::size_t i = 0; i < kColours.size(); ++i)
        {
            const double              angle = static_cast<double>(i) * 1.257;
            const Vec3                lean{std::cos(angle), std::sin(angle), 0.0};
            const std::array<Vec3, 2> stick{lean * 8.0 + Vec3{0.0, 0.0, 8.0}, lean * 42.0 + Vec3{0.0, 0.0, 168.0 + static_cast<double>(i % 3) * 9.0}};
            desk.bar(stick, 3.8, materials::plastic(kColours.at(i), 0.4), 6);
        }
    }

    void addRuler(const Builder& desk)
    {
        desk.box({0.0, 0.0, 0.0}, {310.0, 30.0, 1.2}, {materials::steel().colour, Finish::Ruler, 0.6}, 0.3, 60.0);
    }

    void addCaliper(const Builder& desk)
    {
        desk.box({0.0, 0.0, 2.0}, {236.0, 16.0, 3.5}, {materials::steel().colour, Finish::Ruler, 0.6}, 0.4);
        const std::array<Vec2, 5> fixed{{{-118, 8}, {-118, -24}, {-112, -48}, {-106, -24}, {-104, 8}}};
        desk.plate({0.0, 0.0, 2.0}, fixed, 3.5, materials::steel());
        const std::array<Vec2, 5> sliding{{{-96, 8}, {-94, -24}, {-88, -48}, {-82, -24}, {-82, 8}}};
        desk.plate({0.0, 0.0, 2.0}, sliding, 3.5, materials::steel());
        desk.box({-50.0, 0.0, 1.0}, {76.0, 36.0, 11.0}, materials::charcoal(), 3.0);
        desk.box({-54.0, 3.0, 11.6}, {48.0, 16.0, 0.8}, materials::plastic(0xA9B7A0, 0.8), 0.2);
    }

    void addSpool(const Builder& base, std::uint32_t rgb)
    {
        base.cylinder({0.0, 0.0, 0.0}, 100.0, 4.0, materials::charcoal(), 1.0, 40);
        base.cylinder({0.0, 0.0, 4.0}, 84.0, 58.0, {light(rgb), Finish::Strands, 0.5}, 1.0, 40);
        base.cylinder({0.0, 0.0, 62.0}, 100.0, 4.0, materials::charcoal(), 1.0, 40);
        base.cylinder({0.0, 0.0, 65.8}, 28.0, 0.6, materials::black(), 0.1, 24);
    }

    void addPegboard(const Builder& wall)
    {
        wall.box({0.0, -14.0, -420.0}, {1900.0, 16.0, 840.0}, {light(0xD5D3CC), Finish::Pegboard, 0.2}, 2.0, 60.0);
        for (const double z : {-426.0, 410.0})
            wall.box({0.0, -16.0, z}, {1916.0, 24.0, 16.0}, materials::black(), 2.0);

        const auto tool = [&](double x, double z) { return onWall(wall, {x, -24.0, z}); };
        addHammer(tool(-820.0, 190.0));
        addHammer(tool(-690.0, 190.0));
        double x = -570.0;
        for (const double length : {270.0, 230.0, 195.0, 165.0, 140.0})
        {
            addWrench(tool(x, 220.0), length);
            x += 74.0;
        }
        constexpr std::array<std::uint32_t, 6> kGrips{0xF0922B, 0xF0922B, 0x2E86DE, 0x2E86DE, 0xD94A3A, 0xD94A3A};
        for (std::size_t i = 0; i < kGrips.size(); ++i)
            addScrewdriver(tool(-120.0 + static_cast<double>(i) * 62.0, 210.0), kGrips.at(i), 130.0 - static_cast<double>(i) * 11.0);
        addPliers(tool(330.0, 230.0), 0xD94A3A);
        addPliers(tool(430.0, 230.0), 0x2E86DE);
        addPliers(tool(530.0, 230.0), 0xF0922B);
        addSquare(tool(620.0, 220.0));
        addSaw(tool(-560.0, -190.0));
        addTape(tool(-180.0, -170.0), 0x4A4F57);
        addTape(tool(-40.0, -170.0), 0xE8C33A);
        addTape(tool(100.0, -170.0), 0x2E86DE);
        // Small drawers, for screws.
        const Builder drawers = wall.at({560.0, -90.0, -330.0});
        drawers.box({0.0, 0.0, 0.0}, {560.0, 130.0, 300.0}, materials::charcoal(), 4.0);
        for (int row = 0; row < 4; ++row)
            for (int column = 0; column < 6; ++column)
                drawers.box({-225.0 + column * 90.0, -66.0, 14.0 + row * 70.0}, {78.0, 10.0, 58.0}, materials::plastic((row + column) % 3 == 0 ? 0xF0922B : 0xC9CDD2, 0.6), 3.0);
    }

    void addShelves(const Builder& floor)
    {
        constexpr double kWidth = 1300.0;
        constexpr double kDepth = 420.0;
        for (const double x : {-kWidth / 2.0, kWidth / 2.0})
            for (const double y : {-kDepth / 2.0, kDepth / 2.0})
                post(floor, {x, y, 0.0}, 36.0, 36.0, 2000.0, materials::black());
        constexpr std::array<double, 5> kShelves{120.0, 560.0, 980.0, 1400.0, 1820.0};
        for (const double z : kShelves)
            floor.box({0.0, 0.0, z}, {kWidth - 30.0, kDepth - 10.0, 26.0}, materials::wood(), 2.0, 110.0);

        const auto shelf = [&](std::size_t row) { return kShelves.at(row) + 26.0; };
        addBin(floor, {-400.0, -10.0, shelf(0)}, {400.0, 360.0, 300.0}, materials::charcoal());
        addBin(floor, {30.0, -10.0, shelf(0)}, {400.0, 360.0, 300.0}, materials::orange());
        addBin(floor, {430.0, -10.0, shelf(0)}, {320.0, 360.0, 240.0}, materials::plastic(0xC9CDD2));
        constexpr std::array<std::uint32_t, 15> kSpools{0xF0922B, 0xF3F1EA, 0x2E86DE, 0x23262B, 0xD94A3A, 0x3C9D5B, 0xE8C33A, 0x8E5BC0, 0xF0922B, 0xA7B0BA, 0x23262B, 0x2E86DE, 0xF3F1EA, 0xD94A3A, 0x38B6A8};
        for (std::size_t i = 0; i < kSpools.size(); ++i)
        {
            const double x = -570.0 + static_cast<double>(i % 8) * 76.0 + (i >= 8 ? 40.0 : 0.0);
            addSpool(floor.at({x, -60.0, shelf(i < 8 ? 1 : 2) + 101.0}, 90.0, 90.0), kSpools.at(i));
        }
        addBin(floor, {330.0, -20.0, shelf(1)}, {420.0, 340.0, 230.0}, materials::plastic(0xC9CDD2));
        addBin(floor, {300.0, -20.0, shelf(2)}, {440.0, 340.0, 260.0}, materials::charcoal());
        const Material cardboard = materials::plastic(0xB48A5A, 0.05);
        floor.box({-380.0, 0.0, shelf(3)}, {420.0, 330.0, 280.0}, cardboard, 3.0);
        floor.box({40.0, 20.0, shelf(3)}, {330.0, 300.0, 200.0}, cardboard, 3.0);
        addBin(floor, {420.0, -10.0, shelf(3)}, {340.0, 330.0, 240.0}, materials::orange());
        floor.box({-250.0, 0.0, shelf(4)}, {560.0, 340.0, 220.0}, cardboard, 3.0);
    }

    void addToolChest(const Builder& floor)
    {
        for (const double x : {-300.0, 300.0})
            for (const double y : {-170.0, 170.0})
                floor.at({x, y, 55.0}, 90.0, 90.0).cylinder({0.0, 0.0, -18.0}, 55.0, 36.0, materials::black(), 6.0, 24);
        floor.box({0.0, 0.0, 110.0}, {740.0, 460.0, 760.0}, materials::orange(), 8.0, 120.0);
        floor.box({0.0, 0.0, 870.0}, {760.0, 480.0, 26.0}, materials::black(), 5.0, 120.0);
        double z = 126.0;
        for (const double front : {220.0, 150.0, 120.0, 120.0, 120.0})
        {
            floor.box({0.0, -234.0, z}, {690.0, 14.0, front - 8.0}, materials::orange(), 3.0, 120.0);
            floor.box({0.0, -246.0, z + front - 34.0}, {660.0, 14.0, 12.0}, materials::steel(), 3.0);
            z += front;
        }
        // A box on top, and its handle.
        const Builder top = floor.at({-120.0, 20.0, 896.0}, 8.0);
        top.box({0.0, 0.0, 0.0}, {430.0, 210.0, 170.0}, materials::charcoal(), 10.0);
        const std::array<Vec3, 4> handle{{{-90, 0, 168}, {-80, 0, 204}, {80, 0, 204}, {90, 0, 168}}};
        top.bar(handle, 9.0, materials::black(), 12);
        for (const double x : {-120.0, 120.0})
            top.box({x, -106.0, 92.0}, {44.0, 8.0, 46.0}, materials::orange(), 3.0);
    }

    void addStool(const Builder& floor)
    {
        constexpr double kHeight = 620.0;
        floor.cylinder({0.0, 0.0, kHeight}, 170.0, 36.0, materials::wood(), 8.0, 40);
        for (int leg = 0; leg < 4; ++leg)
        {
            const double              angle = std::numbers::pi * (0.25 + 0.5 * leg);
            const Vec3                way{std::cos(angle), std::sin(angle), 0.0};
            const std::array<Vec3, 2> path{way * 200.0 + Vec3{0.0, 0.0, 6.0}, way * 115.0 + Vec3{0.0, 0.0, kHeight}};
            floor.bar(path, 13.0, materials::black(), 12);
        }
        std::vector<Vec3> ring;
        for (int i = 0; i <= 32; ++i)
        {
            const double angle = std::numbers::pi * i / 16.0;
            ring.push_back({178.0 * std::cos(angle), 178.0 * std::sin(angle), 190.0});
        }
        floor.bar(ring, 8.0, materials::black(), 8);
    }

    void addPlant(const Builder& floor)
    {
        const std::array<Vec2, 8> pot{{{0, 0}, {130, 0}, {138, 8}, {165, 300}, {165, 308}, {152, 308}, {150, 270}, {0, 270}}};
        floor.lathe({0.0, 0.0, 0.0}, pot, materials::plastic(0xE9E6DF, 0.35), 36);
        floor.cylinder({0.0, 0.0, 262.0}, 149.0, 10.0, materials::plastic(0x2A1E16, 0.02), 1.0, 28);
        constexpr int                          kLeaves = 15;
        constexpr std::array<std::uint32_t, 3> kGreens{0x5F8F4E, 0x3F7442, 0x4D8147};
        for (int leaf = 0; leaf < kLeaves; ++leaf)
        {
            const double              angle  = leaf * 137.5;
            const double              reach  = 20.0 + 5.2 * leaf;
            const double              length = 760.0 - 24.0 * leaf + 46.0 * (leaf % 3);
            const double              wide   = 30.0 + 2.0 * (leaf % 4);
            const Builder             blade  = floor.at({0.0, 0.0, 268.0}, angle).at({0.0, -reach, 0.0}, 0.0, 90.0 - 5.0 - 1.1 * leaf);
            const std::array<Vec2, 9> outline{{{-wide * 0.5, 0.0}, {wide * 0.5, 0.0}, {wide * 0.95, length * 0.35}, {wide, length * 0.6}, {wide * 0.6, length * 0.85}, {0.0, length}, {-wide * 0.6, length * 0.85}, {-wide, length * 0.6}, {-wide * 0.95, length * 0.35}}};
            blade.plate({0.0, 0.0, 0.0}, outline, 3.0, materials::plastic(kGreens.at(static_cast<std::size_t>(leaf % 3)), 0.45));
        }
    }

    void addDoor(const Builder& floor)
    {
        const Material frame = materials::charcoal();
        for (const double x : {-490.0, 490.0})
            floor.box({x, -20.0, 0.0}, {70.0, 50.0, 2120.0}, frame, 3.0, 150.0);
        floor.box({0.0, -20.0, 2120.0}, {1050.0, 50.0, 70.0}, frame, 3.0);
        floor.box({0.0, -12.0, 6.0}, {910.0, 40.0, 2110.0}, materials::plastic(0xB9BEC4, 0.35), 3.0, 120.0);
        floor.box({0.0, -34.0, 1260.0}, {420.0, 6.0, 620.0}, {{0.5, 0.62, 0.75}, Finish::Light, 0.0}, 1.0);
        floor.box({380.0, -36.0, 1030.0}, {36.0, 12.0, 160.0}, materials::steel(), 3.0);
        floor.box({340.0, -66.0, 1100.0}, {130.0, 20.0, 20.0}, materials::steel(), 7.0);
    }

    void addExtinguisher(const Builder& wall)
    {
        const std::array<Vec2, 8> bottle{{{0, 0}, {70, 0}, {76, 8}, {76, 360}, {62, 400}, {26, 420}, {22, 446}, {0, 446}}};
        wall.lathe({0.0, -90.0, 0.0}, bottle, materials::plastic(0xC8281E, 0.7), 32);
        wall.box({0.0, -92.0, 446.0}, {26.0, 80.0, 26.0}, materials::black(), 4.0);
        wall.box({0.0, -100.0, 478.0}, {18.0, 110.0, 10.0}, materials::steel(), 3.0);
        const std::array<Vec3, 6> hose{{{0, -130, 452}, {40, -160, 420}, {72, -168, 330}, {80, -160, 220}, {78, -150, 120}, {76, -146, 60}}};
        wall.bar(rounded(hose), 9.0, materials::black(), 10);
        wall.box({0.0, -166.0, 130.0}, {90.0, 3.0, 130.0}, materials::plastic(0xF3F1EA, 0.3), 1.0);
    }
} // namespace rendering::scene
