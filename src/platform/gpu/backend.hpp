#pragma once

#include "platform/gpu/device.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

/**
 * @file backend.hpp
 * @brief What Device and Kernel are for each Api. Only for the files of this
 * folder; every member throws Error when the driver refuses.
 */

namespace platform::gpu
{
    /** @brief A function and its arguments. */
    class KernelBackend
    {
      public:
        KernelBackend()                                = default;
        virtual ~KernelBackend()                       = default;
        KernelBackend(const KernelBackend&)            = delete;
        KernelBackend& operator=(const KernelBackend&) = delete;
        KernelBackend(KernelBackend&&)                 = delete;
        KernelBackend& operator=(KernelBackend&&)      = delete;

        virtual void                      setBytes(std::uint32_t index, std::size_t bytes, const void* value) = 0;
        virtual void                      setBuffer(std::uint32_t index, const std::shared_ptr<void>& buffer) = 0;
        virtual void                      setLocal(std::uint32_t index, std::size_t bytes)                    = 0;
        [[nodiscard]] virtual std::size_t largestGroup() const                                                = 0;
    };

    /** @brief A device and its queue. Is only given its own kernels and buffers. */
    class DeviceBackend
    {
      public:
        DeviceBackend()                                = default;
        virtual ~DeviceBackend()                       = default;
        DeviceBackend(const DeviceBackend&)            = delete;
        DeviceBackend& operator=(const DeviceBackend&) = delete;
        DeviceBackend(DeviceBackend&&)                 = delete;
        DeviceBackend& operator=(DeviceBackend&&)      = delete;

        virtual void                                         load(std::string_view source)                                                                 = 0;
        [[nodiscard]] virtual std::shared_ptr<KernelBackend> makeKernel(const std::string& name)                                                           = 0;
        [[nodiscard]] virtual std::shared_ptr<void>          allocate(std::size_t bytes)                                                                   = 0;
        [[nodiscard]] virtual std::shared_ptr<void>          upload(const void* data, std::size_t bytes)                                                   = 0;
        virtual void                                         run(KernelBackend& kernel, std::size_t groups, std::size_t groupSize, std::size_t firstGroup) = 0;
        virtual void                                         read(void* buffer, void* to, std::size_t bytes)                                               = 0;
    };

    namespace opencl
    {
        [[nodiscard]] std::vector<DeviceInfo>        findDevices();
        [[nodiscard]] std::shared_ptr<DeviceBackend> open(const DeviceInfo& info);
    } // namespace opencl

    namespace metal
    {
        [[nodiscard]] std::vector<DeviceInfo>        findDevices();
        [[nodiscard]] std::shared_ptr<DeviceBackend> open(const DeviceInfo& info);
    } // namespace metal
} // namespace platform::gpu
