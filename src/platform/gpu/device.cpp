#include "device.hpp"

#include "backend.hpp"
#include "platform/logger/logger.hpp"

#include <algorithm>
#include <exception>
#include <utility>

namespace platform::gpu
{
    std::vector<DeviceInfo> findDevices()
    {
        std::vector<DeviceInfo> found;
        try
        {
            // Where there is Metal, OpenCL has the same devices.
            found = metal::findDevices();
            if (found.empty())
                found = opencl::findDevices();
            std::ranges::stable_sort(found, {}, &DeviceInfo::integrated);
        }
        catch (const std::exception& error)
        {
            platform::logger::cerr("[gpu] looking for devices: ", error.what());
        }
        return found;
    }

    void Kernel::set(std::uint32_t index, const Buffer& buffer)
    {
        backend_->setBuffer(index, buffer.handle_);
    }

    void Kernel::setLocal(std::uint32_t index, std::size_t bytes)
    {
        backend_->setLocal(index, bytes);
    }

    void Kernel::setBytes(std::uint32_t index, std::size_t bytes, const void* value)
    {
        backend_->setBytes(index, bytes, value);
    }

    Device::Device(DeviceInfo info)
        : info_(std::move(info))
        , backend_(info_.api == Api::Metal ? metal::open(info_) : opencl::open(info_))
    { }

    void Device::load(std::string_view source)
    {
        backend_->load(source);
    }

    Kernel Device::makeKernel(const std::string& name) const
    {
        Kernel kernel;
        kernel.backend_ = backend_->makeKernel(name);
        return kernel;
    }

    std::size_t Device::largestGroup(const Kernel& kernel) const
    {
        return std::min(kernel.backend_->largestGroup(), info_.largestGroup);
    }

    Buffer Device::allocate(std::size_t bytes) const
    {
        Buffer buffer;
        buffer.handle_ = backend_->allocate(bytes);
        buffer.bytes_  = bytes;
        return buffer;
    }

    Buffer Device::upload(const void* data, std::size_t bytes) const
    {
        Buffer buffer;
        buffer.handle_ = backend_->upload(data, bytes);
        buffer.bytes_  = bytes;
        return buffer;
    }

    void Device::run(const Kernel& kernel, std::size_t groups, std::size_t groupSize, std::size_t firstGroup) const
    {
        backend_->run(*kernel.backend_, groups, groupSize, firstGroup);
    }

    void Device::read(const Buffer& buffer, void* to, std::size_t bytes) const
    {
        if (bytes > buffer.bytes_)
            throw Error("a buffer has less than what is read from it");
        backend_->read(buffer.handle_.get(), to, bytes);
    }
} // namespace platform::gpu
