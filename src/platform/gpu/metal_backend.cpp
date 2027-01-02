#include "backend.hpp"
#include "metal.hpp"

#include <algorithm>
#include <cstring>
#include <deque>
#include <utility>

namespace platform::gpu::metal
{
    namespace
    {
        // The words of device.hpp.
        //
        // "Safe" arithmetic (see Device::load()) still fuses the product and the sum of an
        // expression: that has to be turned off by itself, in other words before version 3.2.
        // METAL has to be in capitals: the compiler ignores other spellings without a word.
        constexpr std::string_view kWords = R"(
#if __METAL_VERSION__ >= 320
#pragma METAL fp math_mode(safe)
#pragma METAL fp contract(off)
#else
#pragma clang fp contract(off)
#endif
#include <metal_stdlib>
using namespace metal;
#define KERNEL kernel void
#define INPUT(type, name, index) device const type* name [[buffer(index)]]
#define OUTPUT(type, name, index) device type* name [[buffer(index)]]
#define TABLE(type, name, index) constant type* name [[buffer(index)]]
#define VALUE(type, name, index) constant type& name [[buffer(index)]]
#define SHARED(type, name, index) threadgroup type* name [[threadgroup(index)]]
#define IDS , constant uint& gpuFirstGroup [[buffer(30)]], uint gpuThread [[thread_index_in_threadgroup]], \
              uint3 gpuThreads [[threads_per_threadgroup]], uint3 gpuGroup [[threadgroup_position_in_grid]]
#define LOCAL threadgroup
#define THREAD gpuThread
#define THREADS gpuThreads.x
#define GROUP (gpuGroup.x + gpuFirstGroup)
#define BARRIER threadgroup_barrier(mem_flags::mem_threadgroup)
template <typename T>
vec<T, 3> load3(uint index, device const T* memory)
{
    return vec<T, 3>(memory[index * 3], memory[index * 3 + 1], memory[index * 3 + 2]);
}
#line 1
)";

        constexpr std::uint32_t kFirstGroupIndex = 30;   // of gpuFirstGroup above: the last there can be
        constexpr std::size_t   kMostBytes       = 4096; // an argument that is not a buffer has fewer
        constexpr std::size_t   kLargestGroup    = 1024; // threads, on every Apple processor; a function may allow fewer
        constexpr std::size_t   kMostStarted     = 64;   // a queue has no room for more

        // Calls a method. The types must be exactly those it is declared with.
        template <typename Result, typename... Arguments>
        Result send(const Functions& functions, Object object, const char* method, Arguments... arguments)
        {
            using Method    = Result (*)(Object, Selector, Arguments...);
            const auto call = reinterpret_cast<Method>(functions.sendMessage); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): how methods are called
            return call(object, functions.registerSelector(method), arguments...);
        }

        // Frees what methods return without giving it away, at the end of a scope.
        class Pool
        {
          public:
            explicit Pool(const Functions& functions)
                : functions_(functions)
                , pool_(functions.pushPool())
            { }

            ~Pool()
            {
                functions_.popPool(pool_);
            }

            Pool(const Pool&)            = delete;
            Pool& operator=(const Pool&) = delete;
            Pool(Pool&&)                 = delete;
            Pool& operator=(Pool&&)      = delete;

          private:
            const Functions& functions_;
            void*            pool_;
        };

        std::string textOf(const Functions& functions, Object string)
        {
            const char* const text = string != nullptr ? send<const char*>(functions, string, "UTF8String") : nullptr;
            return text != nullptr ? text : "";
        }

        // To be called within a Pool, as what makes text out of errors.
        Object stringOf(const Functions& functions, const std::string& text)
        {
            return send<Object>(functions, functions.getClass("NSString"), "stringWithUTF8String:", text.c_str());
        }

        [[noreturn]] void fail(const Functions& functions, const std::string& what, Object error)
        {
            const std::string why = error != nullptr ? textOf(functions, send<Object>(functions, error, "localizedDescription")) : std::string();
            throw Error("Metal could not " + what + (why.empty() ? "" : ": " + why));
        }

        // Takes charge of something given away by a method: released with the last copy.
        std::shared_ptr<void> owned(const Functions& functions, Object object, const char* what, Object error = nullptr)
        {
            if (object == nullptr)
                fail(functions, what, error);
            return {object, [&functions](Object o) { send<void>(functions, o, "release"); }};
        }

        // The same for something that was not: it would go with the Pool.
        std::shared_ptr<void> kept(const Functions& functions, Object object, const char* what)
        {
            if (object != nullptr)
                send<Object>(functions, object, "retain");
            return owned(functions, object, what);
        }

        class Kernel final : public KernelBackend
        {
          public:
            Kernel(const Functions& functions, Object device, Object library, const std::string& name)
                : functions_(functions)
            {
                const Pool  pool(functions_);
                const auto  function = owned(functions_, send<Object>(functions_, library, "newFunctionWithName:", stringOf(functions_, name)), "find a function");
                Object      error    = nullptr;
                auto* const ready    = send<Object>(functions_, device, "newComputePipelineStateWithFunction:error:", function.get(), &error);
                pipeline_            = owned(functions_, ready, "prepare a function", error);
            }

            void setBytes(std::uint32_t index, std::size_t bytes, const void* value) override
            {
                if (bytes >= kMostBytes)
                    throw Error("an argument is too large for Metal: it takes a buffer");
                const auto* const first = static_cast<const std::byte*>(value);
                at(index)               = {.bytes = {first, first + bytes}, .buffer = {}, .local = 0};
            }

            void setBuffer(std::uint32_t index, const std::shared_ptr<void>& buffer) override
            {
                at(index) = {.bytes = {}, .buffer = buffer, .local = 0};
            }

            void setLocal(std::uint32_t index, std::size_t bytes) override
            {
                at(index) = {.bytes = {}, .buffer = {}, .local = (bytes + 15) / 16 * 16}; // it takes multiples of 16
            }

            [[nodiscard]] std::size_t largestGroup() const override
            {
                return static_cast<std::size_t>(send<Unsigned>(functions_, pipeline_.get(), "maxTotalThreadsPerThreadgroup"));
            }

            // Tells what to run, and with what.
            void encode(Object encoder, std::uint32_t firstGroup) const
            {
                send<void>(functions_, encoder, "setComputePipelineState:", pipeline_.get());
                for (std::size_t i = 0; i < arguments_.size(); ++i)
                {
                    const Argument& argument = arguments_[i];
                    const auto      index    = static_cast<Unsigned>(i);
                    if (argument.buffer)
                        send<void>(functions_, encoder, "setBuffer:offset:atIndex:", argument.buffer.get(), Unsigned{0}, index);
                    else if (argument.local > 0)
                        send<void>(functions_, encoder, "setThreadgroupMemoryLength:atIndex:", static_cast<Unsigned>(argument.local), index);
                    else if (!argument.bytes.empty())
                        send<void>(functions_, encoder, "setBytes:length:atIndex:", static_cast<const void*>(argument.bytes.data()),
                                   static_cast<Unsigned>(argument.bytes.size()), index);
                    else
                        throw Error("a function lacks its argument " + std::to_string(i));
                }
                send<void>(functions_, encoder, "setBytes:length:atIndex:", static_cast<const void*>(&firstGroup), static_cast<Unsigned>(sizeof(firstGroup)),
                           static_cast<Unsigned>(kFirstGroupIndex));
            }

          private:
            struct Argument // one of these
            {
                std::vector<std::byte> bytes;
                std::shared_ptr<void>  buffer;
                std::size_t            local = 0;
            };

            Argument& at(std::uint32_t index)
            {
                if (index >= kFirstGroupIndex)
                    throw Error("a function has too many arguments for Metal");
                if (index >= arguments_.size())
                    arguments_.resize(index + 1U);
                return arguments_[index];
            }

            const Functions&      functions_;
            std::shared_ptr<void> pipeline_;
            std::vector<Argument> arguments_;
        };

        class Device final : public DeviceBackend
        {
          public:
            explicit Device(const DeviceInfo& info)
                : functions_(*static_cast<const Functions*>(info.platform))
                , device_(info.id)
                , queue_(owned(functions_, send<Object>(functions_, device_, "newCommandQueue"), "open a queue"))
            { }

            void load(std::string_view source) override
            {
                const Pool pool(functions_);
                const auto options = owned(functions_, send<Object>(functions_, functions_.getClass("MTLCompileOptions"), "new"), "take options");
                // The first replaces the second since macOS 15.
                if (send<bool>(functions_, options.get(), "respondsToSelector:", functions_.registerSelector("setMathMode:")))
                    send<void>(functions_, options.get(), "setMathMode:", kMathSafe);
                else
                    send<void>(functions_, options.get(), "setFastMathEnabled:", false);
                std::string text(kWords);
                text += source;
                Object      error   = nullptr;
                auto* const library = send<Object>(functions_, device_, "newLibraryWithSource:options:error:", stringOf(functions_, text), options.get(), &error);
                library_            = owned(functions_, library, "compile the program", error);
            }

            [[nodiscard]] std::shared_ptr<KernelBackend> makeKernel(const std::string& name) override
            {
                if (!library_)
                    throw Error("no program was loaded");
                return std::make_shared<Kernel>(functions_, device_, library_.get(), name);
            }

            [[nodiscard]] std::shared_ptr<void> allocate(std::size_t bytes) override
            {
                const Pool pool(functions_);
                return owned(functions_, send<Object>(functions_, device_, "newBufferWithLength:options:", static_cast<Unsigned>(bytes), kStorageShared),
                             "allocate memory");
            }

            [[nodiscard]] std::shared_ptr<void> upload(const void* data, std::size_t bytes) override
            {
                const Pool pool(functions_);
                return owned(functions_,
                             send<Object>(functions_, device_, "newBufferWithBytes:length:options:", data, static_cast<Unsigned>(bytes), kStorageShared),
                             "copy data to the device");
            }

            void run(KernelBackend& kernel, std::size_t groups, std::size_t groupSize, std::size_t firstGroup) override
            {
                const Pool pool(functions_);
                while (started_.size() >= kMostStarted)
                    finishFirst();
                auto        commands = kept(functions_, send<Object>(functions_, queue_.get(), "commandBuffer"), "start a program");
                auto* const encoder  = send<Object>(functions_, commands.get(), "computeCommandEncoder");
                if (encoder == nullptr)
                    fail(functions_, "start a program", nullptr);
                try
                {
                    dynamic_cast<const Kernel&>(kernel).encode(encoder, static_cast<std::uint32_t>(firstGroup));
                }
                catch (...)
                {
                    send<void>(functions_, encoder, "endEncoding"); // it may not be given up before
                    throw;
                }
                send<void>(functions_, encoder, "dispatchThreadgroups:threadsPerThreadgroup:", Size{.width = groups}, Size{.width = groupSize});
                send<void>(functions_, encoder, "endEncoding");
                send<void>(functions_, commands.get(), "commit");
                started_.push_back(std::move(commands));
            }

            void read(void* buffer, void* to, std::size_t bytes) override
            {
                const Pool pool(functions_);
                while (!started_.empty())
                    finishFirst();
                const void* const from = send<void*>(functions_, buffer, "contents");
                if (from == nullptr)
                    fail(functions_, "read results", nullptr);
                std::memcpy(to, from, bytes);
            }

          private:
            // Waits for what was started first. Each one is looked at: one may fail and the next ones not.
            void finishFirst()
            {
                const auto commands = std::move(started_.front());
                started_.pop_front();
                send<void>(functions_, commands.get(), "waitUntilCompleted");
                if (send<Unsigned>(functions_, commands.get(), "status") != kStatusCompleted)
                    fail(functions_, "run a program", send<Object>(functions_, commands.get(), "error"));
            }

            const Functions&                  functions_;
            Object                            device_; // never released: see findDevices()
            std::shared_ptr<void>             queue_;
            std::shared_ptr<void>             library_;
            std::deque<std::shared_ptr<void>> started_;
        };
    } // namespace

    std::vector<DeviceInfo> findDevices()
    {
        std::vector<DeviceInfo> found;
        const Functions* const  loaded = findFunctions();
        if (loaded == nullptr)
            return found;
        const Pool  pool(*loaded);
        auto* const devices = loaded->copyAllDevices(); // never released: the devices stay for whoever opens them
        if (devices == nullptr)
            return found;
        const auto count = send<Unsigned>(*loaded, devices, "count");
        for (Unsigned i = 0; i < count; ++i)
        {
            auto* const device = send<Object>(*loaded, devices, "objectAtIndex:", i);
            DeviceInfo  info;
            info.api           = Api::Metal;
            info.name          = textOf(*loaded, send<Object>(*loaded, device, "name"));
            info.vendor        = "Apple";
            info.driver        = "Metal"; // the system's
            info.integrated    = send<bool>(*loaded, device, "hasUnifiedMemory");
            info.memory        = send<std::uint64_t>(*loaded, device, "recommendedMaxWorkingSetSize");
            info.largestBuffer = send<Unsigned>(*loaded, device, "maxBufferLength");
            info.localMemory   = send<Unsigned>(*loaded, device, "maxThreadgroupMemoryLength");
            info.largestGroup  = kLargestGroup;
            info.platform      = loaded;
            info.id            = device;
            found.push_back(std::move(info));
        }
        return found;
    }

    std::shared_ptr<DeviceBackend> open(const DeviceInfo& info)
    {
        return std::make_shared<Device>(info);
    }
} // namespace platform::gpu::metal
