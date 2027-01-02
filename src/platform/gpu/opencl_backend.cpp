#include "backend.hpp"
#include "opencl.hpp"
#include "platform/logger/logger.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <utility>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace platform::gpu::opencl
{
    namespace
    {
        // Opens the drivers' common library. Never closed: drivers don't take it well.
        void* openLibrary() noexcept
        {
#if defined(_WIN32)
            // From the system's folder only, not from wherever a file of that name may lie.
            return static_cast<void*>(::LoadLibraryExW(L"OpenCL.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32));
#elif defined(__APPLE__)
            return ::dlopen("/System/Library/Frameworks/OpenCL.framework/OpenCL", RTLD_NOW | RTLD_LOCAL);
#else
            return ::dlopen("libOpenCL.so.1", RTLD_NOW | RTLD_LOCAL);
#endif
        }

        template <typename Function>
        bool find(void* library, const char* name, Function& function) noexcept
        {
#if defined(_WIN32)
            auto* const address = reinterpret_cast<void*>(::GetProcAddress(static_cast<HMODULE>(library), name)); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): what the system gives has no type
#else
            void* const address = ::dlsym(library, name);
#endif
            function = reinterpret_cast<Function>(address); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): its type is the specification's
            return function != nullptr;
        }

        // The library's functions, or null if it is not there or lacks one.
        const Functions* functionsFound()
        {
            static const Functions* const loaded = []() -> const Functions* {
                void* const library = openLibrary();
                if (library == nullptr)
                    return nullptr;
                static Functions functions;
                const bool       complete = find(library, "clGetPlatformIDs", functions.getPlatformIDs) && find(library, "clGetPlatformInfo", functions.getPlatformInfo) &&
                                            find(library, "clGetDeviceIDs", functions.getDeviceIDs) && find(library, "clGetDeviceInfo", functions.getDeviceInfo) &&
                                            find(library, "clCreateContext", functions.createContext) && find(library, "clReleaseContext", functions.releaseContext) &&
                                            find(library, "clCreateCommandQueue", functions.createCommandQueue) &&
                                            find(library, "clReleaseCommandQueue", functions.releaseCommandQueue) &&
                                            find(library, "clCreateBuffer", functions.createBuffer) && find(library, "clReleaseMemObject", functions.releaseMemObject) &&
                                            find(library, "clCreateProgramWithSource", functions.createProgramWithSource) &&
                                            find(library, "clBuildProgram", functions.buildProgram) &&
                                            find(library, "clGetProgramBuildInfo", functions.getProgramBuildInfo) &&
                                            find(library, "clReleaseProgram", functions.releaseProgram) && find(library, "clCreateKernel", functions.createKernel) &&
                                            find(library, "clReleaseKernel", functions.releaseKernel) &&
                                            find(library, "clGetKernelWorkGroupInfo", functions.getKernelWorkGroupInfo) && find(library, "clSetKernelArg", functions.setKernelArg) &&
                                            find(library, "clEnqueueNDRangeKernel", functions.enqueueNDRangeKernel) &&
                                            find(library, "clEnqueueReadBuffer", functions.enqueueReadBuffer) && find(library, "clFlush", functions.flush);
                return complete ? &functions : nullptr;
            }();
            return loaded;
        }

        // For what can only be called once a device was found.
        const Functions& cl()
        {
            const Functions* const loaded = functionsFound();
            if (loaded == nullptr)
                throw Error("OpenCL is not available");
            return *loaded;
        }

        void check(Int status, const char* what)
        {
            if (status != kSuccess)
                throw Error(std::string("OpenCL could not ") + what + " (error " + std::to_string(status) + ")");
        }

        // Takes charge of something created: released with the last copy.
        std::shared_ptr<void> owned(Handle handle, Int status, Int(SPLINTER3D_CL_CALL* release)(Handle), const char* what)
        {
            check(status, what);
            if (handle == nullptr)
                throw Error(std::string("OpenCL could not ") + what);
            return {handle, [release](Handle h) { release(h); }};
        }

        template <typename T>
        T valueOf(Handle device, Uint what)
        {
            T value{};
            check(cl().getDeviceInfo(device, what, sizeof(T), &value, nullptr), "describe a device");
            return value;
        }

        std::string textOf(Handle device, Uint what)
        {
            std::size_t size = 0;
            check(cl().getDeviceInfo(device, what, 0, nullptr, &size), "describe a device");
            std::string text(size, '\0');
            check(cl().getDeviceInfo(device, what, size, text.data(), nullptr), "describe a device");
            text.resize(std::min(text.find('\0'), text.size()));
            text.erase(0, std::min(text.find_first_not_of(' '), text.size()));
            text.erase(text.find_last_not_of(' ') + 1);
            return text;
        }

        // As its maker sells it: AMD's drivers give the chip's code name otherwise ("gfx1036").
        std::string nameOf(Handle device)
        {
            std::array<char, 256> board{};
            if (cl().getDeviceInfo(device, kDeviceBoardNameAmd, board.size() - 1, board.data(), nullptr) == kSuccess && board[0] != '\0')
                return board.data();
            return textOf(device, kDeviceName);
        }

        // The first version is 1.0, which few drivers still are, and lacks what programs may count on.
        bool isRecent(Handle platform)
        {
            std::array<char, 128> version{};
            return cl().getPlatformInfo(platform, kPlatformVersion, version.size() - 1, version.data(), nullptr) == kSuccess &&
                   !std::string_view(version.data()).starts_with("OpenCL 1.0");
        }

        void addDevices(Handle platform, std::vector<DeviceInfo>& found)
        {
            Uint count = 0;
            if (!isRecent(platform) || cl().getDeviceIDs(platform, kDeviceTypeGpu, 0, nullptr, &count) != kSuccess || count == 0)
                return; // no device is an error too
            std::vector<Handle> devices(count);
            check(cl().getDeviceIDs(platform, kDeviceTypeGpu, count, devices.data(), nullptr), "list devices");
            for (Handle device : devices)
            {
                if (valueOf<Uint>(device, kDeviceAvailable) == 0 || valueOf<Uint>(device, kDeviceCompiler) == 0 ||
                    valueOf<Uint>(device, kDeviceLittle) == 0)
                    continue;
                DeviceInfo info;
                info.api           = Api::OpenCl;
                info.name          = nameOf(device);
                info.vendor        = textOf(device, kDeviceVendor);
                info.driver        = textOf(device, kDriverVersion);
                info.integrated    = valueOf<Uint>(device, kDeviceUnified) != 0;
                info.units         = valueOf<Uint>(device, kDeviceComputeUnits);
                info.memory        = valueOf<Ulong>(device, kDeviceMemory);
                info.largestBuffer = valueOf<Ulong>(device, kDeviceMaxAlloc);
                info.localMemory   = valueOf<Ulong>(device, kDeviceLocalMemory);
                info.largestGroup  = valueOf<std::size_t>(device, kDeviceGroupSize);
                info.platform      = platform;
                info.id            = device;
                found.push_back(std::move(info));
            }
        }

        // The words of device.hpp.
        constexpr std::string_view kWords = R"(
#pragma OPENCL FP_CONTRACT OFF
#define KERNEL __kernel void
#define INPUT(type, name, index) __global const type* name
#define OUTPUT(type, name, index) __global type* name
#define TABLE(type, name, index) __constant type* name
#define VALUE(type, name, index) const type name
#define SHARED(type, name, index) __local type* name
#define IDS
#define LOCAL __local
#define THREAD ((uint)get_local_id(0))
#define THREADS ((uint)get_local_size(0))
#define GROUP ((uint)(get_global_id(0) / get_local_size(0)))
#define BARRIER barrier(CLK_LOCAL_MEM_FENCE)
#define load3(index, memory) vload3(index, memory)
#line 1
)";

        class Kernel final : public KernelBackend
        {
          public:
            Kernel(std::shared_ptr<void> program, const std::string& name, Handle device)
                : program_(std::move(program))
                , device_(device)
            {
                Int         status  = kSuccess;
                auto* const created = cl().createKernel(program_.get(), name.c_str(), &status);
                handle_             = owned(created, status, cl().releaseKernel, "find a function");
            }

            void setBytes(std::uint32_t index, std::size_t bytes, const void* value) override
            {
                check(cl().setKernelArg(handle_.get(), index, bytes, value), "take an argument");
            }

            void setBuffer(std::uint32_t index, const std::shared_ptr<void>& buffer) override
            {
                auto* const memory = buffer.get();
                setBytes(index, sizeof(memory), static_cast<const void*>(&memory));
            }

            void setLocal(std::uint32_t index, std::size_t bytes) override
            {
                setBytes(index, bytes, nullptr);
            }

            [[nodiscard]] std::size_t largestGroup() const override
            {
                std::size_t threads = 0;
                check(cl().getKernelWorkGroupInfo(handle_.get(), device_, kKernelGroupSize, sizeof(threads), &threads, nullptr), "describe a function");
                return threads;
            }

            [[nodiscard]] Handle handle() const noexcept
            {
                return handle_.get();
            }

          private:
            std::shared_ptr<void> program_;
            std::shared_ptr<void> handle_;
            Handle                device_;
        };

        class Device final : public DeviceBackend
        {
          public:
            explicit Device(const DeviceInfo& info)
                : device_(info.id)
            {
                const std::array<Properties, 3> properties{kContextPlatform, std::bit_cast<Properties>(info.platform), 0};
                Int                             status  = kSuccess;
                auto* const                     context = cl().createContext(properties.data(), 1, &device_, nullptr, nullptr, &status);
                context_                                = owned(context, status, cl().releaseContext, "open the device");
                auto* const queue                       = cl().createCommandQueue(context_.get(), device_, 0, &status);
                queue_                                  = owned(queue, status, cl().releaseCommandQueue, "open a queue");
            }

            void load(std::string_view source) override
            {
                std::string text(kWords);
                text += source;
                const char*       start   = text.c_str();
                const std::size_t length  = text.size();
                Int               status  = kSuccess;
                auto* const       created = cl().createProgramWithSource(context_.get(), 1, &start, &length, &status);
                auto              program = owned(created, status, cl().releaseProgram, "create a program");
                status                    = cl().buildProgram(program.get(), 1, &device_, "", nullptr, nullptr);
                if (status != kSuccess)
                {
                    std::size_t size = 0;
                    std::string log;
                    if (cl().getProgramBuildInfo(program.get(), device_, kProgramBuildLog, 0, nullptr, &size) == kSuccess)
                    {
                        log.resize(size);
                        if (cl().getProgramBuildInfo(program.get(), device_, kProgramBuildLog, size, log.data(), nullptr) != kSuccess)
                            log.clear();
                        log.resize(std::min(log.find('\0'), log.size()));
                    }
                    throw Error("OpenCL could not compile the program (error " + std::to_string(status) + "): " + log);
                }
                program_ = std::move(program);
            }

            [[nodiscard]] std::shared_ptr<KernelBackend> makeKernel(const std::string& name) override
            {
                return std::make_shared<Kernel>(program_, name, device_);
            }

            [[nodiscard]] std::shared_ptr<void> allocate(std::size_t bytes) override
            {
                Int         status  = kSuccess;
                auto* const created = cl().createBuffer(context_.get(), kMemReadWrite, bytes, nullptr, &status);
                return owned(created, status, cl().releaseMemObject, "allocate memory");
            }

            [[nodiscard]] std::shared_ptr<void> upload(const void* data, std::size_t bytes) override
            {
                Int         status  = kSuccess;
                auto* const created = cl().createBuffer(context_.get(), kMemReadOnly | kMemCopyHost, bytes,
                                                        const_cast<void*>(data), // NOLINT(cppcoreguidelines-pro-type-const-cast): only read, says the specification
                                                        &status);
                return owned(created, status, cl().releaseMemObject, "copy data to the device");
            }

            void run(KernelBackend& kernel, std::size_t groups, std::size_t groupSize, std::size_t firstGroup) override
            {
                const std::size_t offset = firstGroup * groupSize;
                const std::size_t global = groups * groupSize;
                check(cl().enqueueNDRangeKernel(queue_.get(), dynamic_cast<Kernel&>(kernel).handle(), 1, &offset, &global, &groupSize, 0, nullptr, nullptr),
                      "start a program");
                check(cl().flush(queue_.get()), "start a program");
            }

            void read(void* buffer, void* to, std::size_t bytes) override
            {
                check(cl().enqueueReadBuffer(queue_.get(), buffer, kTrue, 0, bytes, to, 0, nullptr, nullptr), "read results");
            }

          private:
            Handle                device_;
            std::shared_ptr<void> context_;
            std::shared_ptr<void> queue_;
            std::shared_ptr<void> program_;
        };
    } // namespace

    std::vector<DeviceInfo> findDevices()
    {
        std::vector<DeviceInfo> found;
        const Functions* const  loaded = functionsFound();
        Uint                    count  = 0;
        if (loaded == nullptr || loaded->getPlatformIDs(0, nullptr, &count) != kSuccess || count == 0)
            return found;
        std::vector<Handle> platforms(count);
        check(loaded->getPlatformIDs(count, platforms.data(), nullptr), "list drivers");
        for (Handle platform : platforms)
        {
            try
            {
                addDevices(platform, found);
            }
            catch (const Error& error) // one driver may fail and the others not
            {
                platform::logger::cerr("[gpu] ", error.what());
            }
        }
        return found;
    }

    std::shared_ptr<DeviceBackend> open(const DeviceInfo& info)
    {
        return std::make_shared<Device>(info);
    }
} // namespace platform::gpu::opencl
