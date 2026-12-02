#pragma once

#include <cstdint>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>

namespace platform::telemetry
{
    /**
     * @brief The hardware and system a telemetry sample ran on. Nothing that
     * identifies the user or the computer (no host or user name).
     */
    struct MachineProfile
    {
        std::string   os;        // "Windows", "macOS" or "Linux"
        std::string   osVersion; // e.g. "10.0.26100", "27.2", "Ubuntu 24.04 (kernel 6.8.0-49-generic)"
        std::string   arch;      // the build's architecture: "x86_64" or "arm64"
        std::string   cpuModel;  // e.g. "Apple M4", "AMD Ryzen 7 7840U w/ Radeon 780M Graphics"
        unsigned      logicalCores = 0;
        std::uint64_t ramBytes     = 0; // physical memory

        bool operator==(const MachineProfile&) const = default;
    };

    /** @brief Reads this machine's profile; a field it cannot read stays empty/0. */
    [[nodiscard]] MachineProfile collectMachineProfile();

    /**
     * @brief The CPU model in the text of a Linux /proc/cpuinfo: "model name"
     * (x86), else "Processor"/"Hardware" (older ARM kernels), else the vendor
     * named from "CPU implementer" with the "CPU part" id, as lscpu does (arm64
     * kernels list nothing else, e.g. "Apple part 0x033"). Empty if none.
     */
    [[nodiscard]] std::string cpuModelFromCpuinfo(std::string_view cpuinfo);

    /** @brief The profile as the wire format's "machine" object; empty/0 fields are left out. */
    [[nodiscard]] nlohmann::json toJson(const MachineProfile& profile);
} // namespace platform::telemetry
