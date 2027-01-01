#pragma once

#include <cstddef>
#include <cstdint>

/**
 * @file metal.hpp
 * @brief The part of Metal that is used, and of the Objective-C runtime to
 * call it with, as Apple's documentation gives them: building takes no
 * Objective-C, so every system's compiler checks metal_backend.cpp. For that
 * file and metal_runtime.cpp only.
 */

namespace platform::gpu::metal
{
    using Object   = void*;         // id, Class
    using Selector = void*;         // SEL
    using Unsigned = std::uint64_t; // NSUInteger
    using Integer  = std::int64_t;  // NSInteger

    /** @brief MTLSize. */
    struct Size
    {
        Unsigned width  = 1;
        Unsigned height = 1;
        Unsigned depth  = 1;
    };

    constexpr Unsigned kStorageShared   = 0; // MTLResourceStorageModeShared: the processor and the device see the same memory
    constexpr Unsigned kStatusCompleted = 4; // MTLCommandBufferStatusCompleted
    constexpr Integer  kMathSafe        = 0; // MTLMathModeSafe

    /** @brief The system's functions. */
    struct Functions
    {
        Object (*getClass)(const char* name)           = nullptr; // objc_getClass
        Selector (*registerSelector)(const char* name) = nullptr; // sel_registerName
        void (*sendMessage)()                          = nullptr; // objc_msgSend: to be called as the method is declared
        void* (*pushPool)()                            = nullptr; // objc_autoreleasePoolPush
        void (*popPool)(void* pool)                    = nullptr; // objc_autoreleasePoolPop
        Object (*copyAllDevices)()                     = nullptr; // MTLCopyAllDevices
    };

    /** @brief Metal's functions on a Mac with an Apple processor; null anywhere else. */
    [[nodiscard]] const Functions* findFunctions() noexcept;
} // namespace platform::gpu::metal
