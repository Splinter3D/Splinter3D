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
