#include "machine_profile.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstring>
#include <exception>
#include <fstream>
#include <iterator>
#include <ranges>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <sys/sysctl.h>
#include <sys/types.h>
#else
#include <array>
#include <sys/utsname.h>
#include <unistd.h>
#endif

namespace platform::telemetry
{
    namespace
    {
        std::string trim(std::string text)
        {
            const auto space = [](unsigned char c) { return std::isspace(c) != 0; };
            text.erase(text.begin(), std::ranges::find_if_not(text, space));
            text.erase(std::ranges::find_if_not(std::views::reverse(text), space).base(), text.end());
            return text;
        }

        constexpr std::string_view buildArch()
        {
#if defined(__aarch64__) || defined(_M_ARM64)
            return "arm64";
#elif defined(__x86_64__) || defined(_M_X64)
            return "x86_64";
#else
            return "unknown";
#endif
        }

        std::string valueAfter(const std::string& line, char separator)
        {
            const auto at = line.find(separator);
            if (at == std::string::npos)
                return {};
            std::string value = trim(line.substr(at + 1));
            if (value.size() >= 2 && (value.front() == '"' || value.front() == '\'') && value.back() == value.front())
                value = value.substr(1, value.size() - 2);
            return value;
        }

#if defined(_WIN32)
        std::string osVersion()
        {
            // GetVersionEx lies to unmanifested apps; RtlGetVersion does not.
            using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
            const HMODULE ntdll   = GetModuleHandleW(L"ntdll.dll");
            if (!ntdll)
                return {};
            const auto rtlGetVersion =
                reinterpret_cast<RtlGetVersionFn>(reinterpret_cast<void*>(GetProcAddress(ntdll, "RtlGetVersion")));
            OSVERSIONINFOW info{};
            info.dwOSVersionInfoSize = sizeof(info);
            if (!rtlGetVersion || rtlGetVersion(&info) != 0)
                return {};
            return std::to_string(info.dwMajorVersion) + "." + std::to_string(info.dwMinorVersion) + "." +
                   std::to_string(info.dwBuildNumber);
        }

        std::string cpuModel()
        {
            char  name[256]{};
            DWORD size = sizeof(name);
            if (RegGetValueA(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
                             "ProcessorNameString", RRF_RT_REG_SZ, nullptr, name, &size) != ERROR_SUCCESS)
                return {};
            return trim(name);
        }

        std::uint64_t ramBytes()
        {
            MEMORYSTATUSEX status{};
            status.dwLength = sizeof(status);
            return GlobalMemoryStatusEx(&status) ? status.ullTotalPhys : 0;
        }
#elif defined(__APPLE__)
        std::string sysctlString(const char* name)
        {
            std::size_t size = 0;
            if (sysctlbyname(name, nullptr, &size, nullptr, 0) != 0 || size == 0)
                return {};
            std::string value(size, '\0');
            if (sysctlbyname(name, value.data(), &size, nullptr, 0) != 0)
                return {};
            value.resize(std::strlen(value.c_str()));
            return trim(value);
        }

        std::string osVersion()
        {
            return sysctlString("kern.osproductversion");
        }

        std::string cpuModel()
        {
            return sysctlString("machdep.cpu.brand_string");
        }

        std::uint64_t ramBytes()
        {
            std::uint64_t memory = 0;
            std::size_t   size   = sizeof(memory);
            return sysctlbyname("hw.memsize", &memory, &size, nullptr, 0) == 0 ? memory : 0;
        }
#else
        // Value of `key=value` or `key: value`, unquoted.
        std::string osVersion()
        {
            std::string   name;
            std::string   version;
            std::ifstream release("/etc/os-release");
            for (std::string line; std::getline(release, line);)
            {
                if (line.starts_with("NAME="))
                    name = valueAfter(line, '=');
                else if (line.starts_with("VERSION_ID="))
                    version = valueAfter(line, '=');
            }
            std::string result = trim(name + " " + version);
            utsname     kernel{};
            if (uname(&kernel) == 0)
                result += (result.empty() ? "" : " ") + std::string("(kernel ") + kernel.release + ")";
            return result;
        }

        std::string cpuModel()
        {
            std::ifstream cpuinfo("/proc/cpuinfo");
            std::string   model = cpuModelFromCpuinfo(
                std::string(std::istreambuf_iterator<char>(cpuinfo), std::istreambuf_iterator<char>()));
            if (model.empty())
            {
                std::ifstream board("/proc/device-tree/model");
                std::getline(board, model, '\0');
                model = trim(model);
            }
            return model;
        }

        std::uint64_t ramBytes()
        {
            const long pages    = sysconf(_SC_PHYS_PAGES);
            const long pageSize = sysconf(_SC_PAGE_SIZE);
            return pages > 0 && pageSize > 0 ? static_cast<std::uint64_t>(pages) * static_cast<std::uint64_t>(pageSize) : 0;
        }
#endif
    } // namespace

    std::string cpuModelFromCpuinfo(std::string_view cpuinfo)
    {
        // "CPU implementer" ids, from the Arm ARM's MIDR_EL1 table (as lscpu names them).
        static constexpr std::array<std::pair<unsigned, std::string_view>, 10> kImplementers = {{
            {0x41, "ARM"},
            {0x42, "Broadcom"},
            {0x43, "Cavium"},
            {0x46, "Fujitsu"},
            {0x48, "HiSilicon"},
            {0x4e, "NVIDIA"},
            {0x51, "Qualcomm"},
            {0x53, "Samsung"},
            {0x61, "Apple"},
            {0xc0, "Ampere"},
        }};

        std::string fallback;
        std::string implementer;
        std::string part;
        for (std::size_t start = 0; start < cpuinfo.size();)
        {
            const std::size_t end = std::min(cpuinfo.find('\n', start), cpuinfo.size());
            const std::string line(cpuinfo.substr(start, end - start));
            start = end + 1;

            if (line.starts_with("model name"))
                return valueAfter(line, ':');
            if (fallback.empty() && (line.starts_with("Hardware") || line.starts_with("Processor")))
                fallback = valueAfter(line, ':');
            else if (implementer.empty() && line.starts_with("CPU implementer"))
                implementer = valueAfter(line, ':');
            else if (part.empty() && line.starts_with("CPU part"))
                part = valueAfter(line, ':');
        }
        if (!fallback.empty() || implementer.empty())
            return fallback;

        std::string      vendor;
        std::string_view digits = implementer; // e.g. "0x61"
        if (digits.starts_with("0x") || digits.starts_with("0X"))
            digits.remove_prefix(2);
        unsigned id = 0;
        if (std::from_chars(digits.data(), digits.data() + digits.size(), id, 16).ec == std::errc{})
            for (const auto& [known, name] : kImplementers)
                if (known == id)
                    vendor = name;
        if (vendor.empty())
            vendor = "implementer " + implementer;
        return part.empty() ? vendor : vendor + " part " + part;
    }

    MachineProfile collectMachineProfile()
    {
        MachineProfile profile;
#if defined(_WIN32)
        profile.os = "Windows";
#elif defined(__APPLE__)
        profile.os = "macOS";
#else
        profile.os = "Linux";
#endif
        profile.osVersion    = osVersion();
        profile.arch         = std::string(buildArch());
        profile.cpuModel     = cpuModel();
        profile.logicalCores = std::thread::hardware_concurrency();
        profile.ramBytes     = ramBytes();
        return profile;
    }

    nlohmann::json toJson(const MachineProfile& profile)
    {
        nlohmann::json json = nlohmann::json::object();
        const auto     text = [&](const char* key, const std::string& value) {
            if (!value.empty())
                json[key] = value;
        };
        text("os", profile.os);
        text("os_version", profile.osVersion);
        text("arch", profile.arch);
        text("cpu_model", profile.cpuModel);
        if (profile.logicalCores != 0)
            json["logical_cores"] = profile.logicalCores;
        if (profile.ramBytes != 0)
            json["ram_bytes"] = profile.ramBytes;
        return json;
    }
} // namespace platform::telemetry
