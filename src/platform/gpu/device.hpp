#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

/**
 * @file device.hpp
 * @brief Running small programs on graphics processors, discrete or integrated
 * in the processor, whoever makes them: through OpenCL, which comes with their
 * drivers, or Metal on Macs with Apple's own processors.
 *
 * Nothing to install or link with: the system's library is looked for when
 * first needed. Without one, there merely are no devices. Knows nothing of what
 * the programs do; whoever writes one keeps a way to do without.
 *
 * Programs are written once for both. Their languages are C, or nearly, with
 * the same numbers and functions; Device::load() defines words for the rest:
 *
 * | Word                              | Is                                                                  |
 * | --------------------------------- | ------------------------------------------------------------------- |
 * | `KERNEL name(parameters... IDS)`  | A function to run. No comma before `IDS`                            |
 * | `INPUT(type, name, index)`        | A parameter: memory it reads                                        |
 * | `OUTPUT(type, name, index)`       | A parameter: memory it writes                                       |
 * | `TABLE(type, name, index)`        | A parameter: a little memory every thread reads (64 KB at most)     |
 * | `VALUE(type, name, index)`        | A parameter: a number                                               |
 * | `SHARED(type, name, index)`       | A parameter: memory of the group (Kernel::setLocal())               |
 * | `LOCAL`                           | Before a pointer's type: it points to memory of the group           |
 * | `THREAD`, `THREADS`, `GROUP`      | The thread's number in its group, how many those are, the group's number |
 * | `BARRIER`                         | Waits for the group's threads, and for what they wrote in its memory |
 * | `load3(i, memory)`                | The numbers 3i to 3i+2 of an input, as a `float3` or `uint3`        |
 *
 * `index` counts the parameters from 0, up to 29. `thread`, `device`,
 * `constant` and `kernel` are Metal's, not to be used as names. Results are
 * those of the operations written, rounded one by one: neither fuses a product
 * and a sum. Put each on a line of its own all the same where it matters: some
 * versions of Metal may not be told not to within an expression.
 */

namespace platform::gpu
{
    /** @brief A driver refused, or failed. The device may not be usable any more. */
    class Error : public std::runtime_error
    {
      public:
        using std::runtime_error::runtime_error;
    };

    /** @brief What a device is talked to through. */
    enum class Api : std::uint8_t
    {
        OpenCl,
        Metal
    };

    /** @brief A graphics processor of this machine. */
    struct DeviceInfo
    {
        Api           api = Api::OpenCl;
        std::string   name;
        std::string   vendor;
        std::string   driver;                // its version
        bool          integrated    = false; // shares the processor's memory
        std::uint32_t units         = 0;     // compute units: not comparable between makers; 0 if not known
        std::uint64_t memory        = 0;     // bytes
        std::uint64_t largestBuffer = 0;     // bytes
        std::uint64_t localMemory   = 0;     // bytes, for each group of threads
        std::size_t   largestGroup  = 1;     // threads

        // The driver's: an OpenCL platform, or Metal's functions; and the device.
        const void* platform = nullptr;
        void*       id       = nullptr;
    };

    /**
     * @brief The graphics processors found, discrete ones first; empty if
     * there is none or no driver. Loads the drivers, which may take a few
     * tenths of a second: not for the UI thread. Never throws.
     */
    [[nodiscard]] std::vector<DeviceInfo> findDevices();

    // What does the work for each Api: see backend.hpp.
    class DeviceBackend;
    class KernelBackend;

    /** @brief Memory on a device. A copy is the same memory. */
    class Buffer
    {
      public:
        Buffer() = default;

        [[nodiscard]] std::size_t bytes() const noexcept
        {
            return bytes_;
        }

      private:
        friend class Device;
        friend class Kernel;

        std::shared_ptr<void> handle_;
        std::size_t           bytes_ = 0;
    };

    /** @brief A function of a program, and what it is called with. Not to be shared between threads. */
    class Kernel
    {
      public:
        Kernel() = default;

        /** @brief Gives an argument, a number or a structure as the program declares it. @throws Error */
        template <typename T>
            requires std::is_trivially_copyable_v<T>
        void set(std::uint32_t index, const T& value)
        {
            setBytes(index, sizeof(T), &value);
        }

        void set(std::uint32_t index, const Buffer& buffer);

        /** @brief Gives a `SHARED` argument: that many bytes for each group. */
        void setLocal(std::uint32_t index, std::size_t bytes);

      private:
        friend class Device;

        void setBytes(std::uint32_t index, std::size_t bytes, const void* value);

        std::shared_ptr<KernelBackend> backend_;
    };

    /**
     * @brief A device ready to work, with one queue: what it is asked is done
     * in order. Every member throws Error when the driver does not do it.
     *
     * To be used by one thread at a time.
     */
    class Device
    {
      public:
        explicit Device(DeviceInfo info);

        [[nodiscard]] const DeviceInfo& info() const noexcept
        {
            return info_;
        }

        /** @brief Compiles a program, written as above. The error says what is wrong with it. */
        void load(std::string_view source);

        /** @brief A function of the program loaded last. */
        [[nodiscard]] Kernel makeKernel(const std::string& name) const;

        /** @brief The most threads a group may have to run it: at most DeviceInfo::largestGroup, fewer if it needs many registers. */
        [[nodiscard]] std::size_t largestGroup(const Kernel& kernel) const;

        /** @brief Memory for the program to write. */
        [[nodiscard]] Buffer allocate(std::size_t bytes) const;

        /** @brief A copy of `bytes` bytes, for the program to read. */
        [[nodiscard]] Buffer upload(const void* data, std::size_t bytes) const;

        template <typename T>
        [[nodiscard]] Buffer upload(const T& items) const
        {
            return upload(items.data(), items.size() * sizeof(*items.data()));
        }

        /**
         * @brief Starts `groups` groups of `groupSize` threads each, and does
         * not wait. A display may be waiting for the same device: many short
         * runs are better than a long one, which the system may even stop
         * after a couple of seconds.
         */
        void run(const Kernel& kernel, std::size_t groups, std::size_t groupSize, std::size_t firstGroup = 0) const;

        /** @brief Waits for everything started, then copies a buffer from its start. */
        void read(const Buffer& buffer, void* to, std::size_t bytes) const;

      private:
        DeviceInfo                     info_;
        std::shared_ptr<DeviceBackend> backend_;
    };
} // namespace platform::gpu
