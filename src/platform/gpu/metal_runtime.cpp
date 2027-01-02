#include "metal.hpp"

#if defined(__APPLE__) && defined(__aarch64__)
#include <dlfcn.h>
#endif

namespace platform::gpu::metal
{
#if defined(__APPLE__) && defined(__aarch64__)
    namespace
    {
        template <typename Function>
        bool find(void* library, const char* name, Function& function) noexcept
        {
            function = reinterpret_cast<Function>(::dlsym(library, name));
            return function != nullptr;
        }
    } // namespace

    const Functions* findFunctions() noexcept
    {
        static const Functions* const loaded = []() noexcept -> const Functions* {
            // Never closed: Objective-C classes can't be taken away.
            void* const objects = ::dlopen("/usr/lib/libobjc.A.dylib", RTLD_NOW | RTLD_LOCAL);
            void* const metal   = ::dlopen("/System/Library/Frameworks/Metal.framework/Metal", RTLD_NOW | RTLD_LOCAL);
            if (objects == nullptr || metal == nullptr)
                return nullptr;
            static Functions found;
            const bool       complete = find(objects, "objc_getClass", found.getClass) && find(objects, "sel_registerName", found.registerSelector) &&
                                        find(objects, "objc_msgSend", found.sendMessage) && find(objects, "objc_autoreleasePoolPush", found.pushPool) &&
                                        find(objects, "objc_autoreleasePoolPop", found.popPool) && find(metal, "MTLCopyAllDevices", found.copyAllDevices);
            return complete ? &found : nullptr;
        }();
        return loaded;
    }
#else
    // Macs with Intel processors have OpenCL, and call some methods in another way.
    const Functions* findFunctions() noexcept
    {
        return nullptr;
    }
#endif
} // namespace platform::gpu::metal
