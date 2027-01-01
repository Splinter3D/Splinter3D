#include "platform/gpu/device.hpp"

#include <algorithm>
#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <string>
#include <vector>

using platform::gpu::Device;
using platform::gpu::Error;
using platform::gpu::findDevices;

// These run on every GPU of the machine, and are skipped where there is none (as on most build servers).

TEST_CASE("GPU: devices are described, discrete ones first", "[platform][gpu]")
{
    const auto devices = findDevices();
    if (devices.empty())
        SKIP("no GPU");
    for (const auto& info : devices)
    {
        INFO(info.name);
        CHECK_FALSE(info.name.empty());
        CHECK(info.memory > 0);
        CHECK(info.largestBuffer > 0);
        CHECK(info.largestGroup >= 1);
    }
    CHECK(std::ranges::is_sorted(devices, {}, &platform::gpu::DeviceInfo::integrated));
}

TEST_CASE("GPU: runs a program over some data", "[platform][gpu]")
{
    const auto devices = findDevices();
    if (devices.empty())
        SKIP("no GPU");
    for (const auto& info : devices)
    {
        INFO(info.name);
        Device device(info);
        device.load(R"(
            KERNEL scaled(INPUT(int, from, 0), VALUE(int, factor, 1), SHARED(int, own, 2), OUTPUT(long, to, 3) IDS)
            {
                // Each reads for the next one.
                own[(THREAD + 1) % THREADS] = from[GROUP * THREADS + (THREAD + 1) % THREADS];
                BARRIER;
                LOCAL const int* mine = own + THREAD;
                to[GROUP * THREADS + THREAD] = (long)*mine * factor;
            })");
        auto kernel = device.makeKernel("scaled");

        std::vector<std::int32_t> numbers(1024);
        std::iota(numbers.begin(), numbers.end(), -500);
        const auto from = device.upload(numbers);
        const auto to   = device.allocate(numbers.size() * sizeof(std::int64_t));
        CHECK(from.bytes() == numbers.size() * sizeof(std::int32_t));
        kernel.set(0, from);
        kernel.set(1, std::int32_t{2'000'000'000});
        kernel.setLocal(2, 16 * sizeof(std::int32_t));
        kernel.set(3, to);
        device.run(kernel, 40, 16);
        device.run(kernel, 24, 16, 40); // the rest, from the 41st group on

        std::vector<std::int64_t> results(numbers.size());
        device.read(to, results.data(), results.size() * sizeof(std::int64_t));
        for (std::size_t i = 0; i < results.size(); ++i)
            REQUIRE(results[i] == std::int64_t{2'000'000'000} * numbers[i]);
        CHECK_THROWS_AS(device.read(to, results.data(), to.bytes() + 1), Error);
    }
}

TEST_CASE("GPU: rounds every operation, as the processor does", "[platform][gpu]")
{
    const auto devices = findDevices();
    if (devices.empty())
        SKIP("no GPU");
    // Triples whose a * b + c depends on whether the product is rounded first.
    std::vector<float> numbers;
    std::vector<float> expected;
    for (int i = 1; i <= 256; ++i)
    {
        const float          a       = 1.0F + static_cast<float>(i) * 0x1p-12F;
        const float          b       = 1.0F + static_cast<float>(3 * i) * 0x1p-13F;
        const volatile float product = a * b; // volatile: whatever this compiler would do
        const float          c       = -static_cast<float>(static_cast<double>(a) * static_cast<double>(b));
        numbers.insert(numbers.end(), {a, b, c + 0x1p-20F});
        const volatile float sum = product + numbers.back();
        expected.push_back(static_cast<float>(sum));
    }
    for (const auto& info : devices)
    {
        INFO(info.name);
        Device device(info);
        device.load(R"(
            KERNEL combined(INPUT(float, from, 0), OUTPUT(float, to, 1) IDS)
            {
                const uint   i = GROUP * THREADS + THREAD;
                const float3 n = load3(i, from);
                const float product = n.x * n.y;
                to[i] = product + n.z;
                to[i + 256] = n.x * n.y + n.z;
            })");
        auto       kernel = device.makeKernel("combined");
        const auto from   = device.upload(numbers);
        const auto to     = device.allocate(2 * expected.size() * sizeof(float));
        kernel.set(0, from);
        kernel.set(1, to);
        device.run(kernel, 4, 64);
        std::vector<float> results(2 * expected.size());
        device.read(to, results.data(), results.size() * sizeof(float));
        for (std::size_t i = 0; i < expected.size(); ++i)
        {
            REQUIRE(results[i] == expected[i]);
            REQUIRE(results[i + expected.size()] == expected[i]);
        }
    }
}

TEST_CASE("GPU: a program that is wrong is an error, saying why", "[platform][gpu]")
{
    const auto devices = findDevices();
    if (devices.empty())
        SKIP("no GPU");
    Device device(devices.front());
    CHECK_THROWS_AS(device.load("KERNEL broken( { nonsense }"), Error);
    device.load("KERNEL nothing(OUTPUT(float, to, 0) IDS) { to[THREAD] = 0.0f; }");
    CHECK_THROWS_AS(device.makeKernel("missing"), Error);
}
