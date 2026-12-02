#include "platform/telemetry/machine_profile.hpp"

#include <catch2/catch_test_macros.hpp>
#include <cstdint>

using platform::telemetry::collectMachineProfile;
using platform::telemetry::MachineProfile;

TEST_CASE("MachineProfile: collectMachineProfile fills every field on this machine", "[platform][telemetry]")
{
    const MachineProfile profile = collectMachineProfile();

    CHECK((profile.os == "Windows" || profile.os == "macOS" || profile.os == "Linux"));
    CHECK_FALSE(profile.osVersion.empty());
    CHECK_FALSE(profile.arch.empty());
    CHECK_FALSE(profile.cpuModel.empty());
    CHECK(profile.cpuModel.front() != ' ');
    CHECK(profile.cpuModel.back() != ' ');
    CHECK(profile.logicalCores >= 1);
    CHECK(profile.ramBytes > (std::uint64_t{512} << 20));
}

TEST_CASE("MachineProfile: toJson uses the wire names and omits unknown fields", "[platform][telemetry]")
{
    MachineProfile profile;
    profile.os           = "Linux";
    profile.cpuModel     = "Some CPU";
    profile.logicalCores = 8;

    const auto json = platform::telemetry::toJson(profile);

    CHECK(json == nlohmann::json{{"os", "Linux"}, {"cpu_model", "Some CPU"}, {"logical_cores", 8}});
}

TEST_CASE("MachineProfile: the CPU model read from /proc/cpuinfo", "[platform][telemetry]")
{
    using platform::telemetry::cpuModelFromCpuinfo;

    // x86: "model name" wins over everything else.
    CHECK(cpuModelFromCpuinfo("processor\t: 0\nvendor_id\t: AuthenticAMD\nmodel name\t: AMD Ryzen 7 7840U  \n") ==
          "AMD Ryzen 7 7840U");
    // Older ARM kernels: "Hardware" / "Processor".
    CHECK(cpuModelFromCpuinfo("Processor\t: ARMv7 Processor rev 4 (v7l)\nHardware\t: BCM2835\n") ==
          "ARMv7 Processor rev 4 (v7l)");
    // arm64 (an arm64 Linux VM on Apple silicon, Graviton, ...): only the implementer and part ids.
    CHECK(cpuModelFromCpuinfo("processor\t: 0\nBogoMIPS\t: 48.00\nCPU implementer\t: 0x61\nCPU architecture: 8\n"
                              "CPU variant\t: 0x0\nCPU part\t: 0x033\nCPU revision\t: 0\n") == "Apple part 0x033");
    CHECK(cpuModelFromCpuinfo("CPU implementer\t: 0x41\nCPU part\t: 0xd0c\n") == "ARM part 0xd0c");
    CHECK(cpuModelFromCpuinfo("CPU implementer\t: 0x99\nCPU part\t: 0x001\n") == "implementer 0x99 part 0x001");
    CHECK(cpuModelFromCpuinfo("CPU implementer\t: 0x41\n") == "ARM");
    CHECK(cpuModelFromCpuinfo("processor\t: 0\n").empty());
}
