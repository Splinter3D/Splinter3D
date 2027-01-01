#pragma once

#include <cstddef>
#include <cstdint>

/**
 * @file opencl.hpp
 * @brief The part of OpenCL 1.2 that is used, as its specification (Khronos)
 * gives it, so that building takes no SDK. For opencl_backend.cpp only.
 */

#if defined(_WIN32) && !defined(_M_ARM64)
#define SPLINTER3D_CL_CALL __stdcall
#else
#define SPLINTER3D_CL_CALL
#endif

namespace platform::gpu::opencl
{
    using Int        = std::int32_t;
    using Uint       = std::uint32_t;
    using Ulong      = std::uint64_t;
    using Handle     = void*; // cl_platform_id, cl_device_id, cl_context, cl_mem...
    using Properties = std::intptr_t;

    constexpr Int        kSuccess            = 0;
    constexpr Uint       kTrue               = 1;
    constexpr Ulong      kDeviceTypeGpu      = 1U << 2U;
    constexpr Ulong      kMemReadWrite       = 1U << 0U;
    constexpr Ulong      kMemReadOnly        = 1U << 2U;
    constexpr Ulong      kMemCopyHost        = 1U << 5U;
    constexpr Uint       kPlatformVersion    = 0x0901;
    constexpr Uint       kDeviceComputeUnits = 0x1002;
    constexpr Uint       kDeviceGroupSize    = 0x1004;
    constexpr Uint       kDeviceMaxAlloc     = 0x1010;
    constexpr Uint       kDeviceMemory       = 0x101F;
    constexpr Uint       kDeviceLocalMemory  = 0x1023;
    constexpr Uint       kDeviceLittle       = 0x1026;
    constexpr Uint       kDeviceAvailable    = 0x1027;
    constexpr Uint       kDeviceCompiler     = 0x1028;
    constexpr Uint       kDeviceName         = 0x102B;
    constexpr Uint       kDeviceVendor       = 0x102C;
    constexpr Uint       kDriverVersion      = 0x102D;
    constexpr Uint       kDeviceUnified      = 0x1035;
    constexpr Uint       kDeviceBoardNameAmd = 0x4038; // cl_amd_device_attribute_query
    constexpr Properties kContextPlatform    = 0x1084;
    constexpr Uint       kProgramBuildLog    = 0x1183;
    constexpr Uint       kKernelGroupSize    = 0x11B0;

    /** @brief The library's functions, null without it. */
    struct Functions
    {
        Int(SPLINTER3D_CL_CALL* getPlatformIDs)(Uint, Handle*, Uint*)                                                                   = nullptr;
        Int(SPLINTER3D_CL_CALL* getPlatformInfo)(Handle, Uint, std::size_t, void*, std::size_t*)                                        = nullptr;
        Int(SPLINTER3D_CL_CALL* getDeviceIDs)(Handle, Ulong, Uint, Handle*, Uint*)                                                      = nullptr;
        Int(SPLINTER3D_CL_CALL* getDeviceInfo)(Handle, Uint, std::size_t, void*, std::size_t*)                                          = nullptr;
        Handle(SPLINTER3D_CL_CALL* createContext)(const Properties*, Uint, const Handle*, void*, void*, Int*)                           = nullptr;
        Int(SPLINTER3D_CL_CALL* releaseContext)(Handle)                                                                                 = nullptr;
        Handle(SPLINTER3D_CL_CALL* createCommandQueue)(Handle, Handle, Ulong, Int*)                                                     = nullptr;
        Int(SPLINTER3D_CL_CALL* releaseCommandQueue)(Handle)                                                                            = nullptr;
        Handle(SPLINTER3D_CL_CALL* createBuffer)(Handle, Ulong, std::size_t, void*, Int*)                                               = nullptr;
        Int(SPLINTER3D_CL_CALL* releaseMemObject)(Handle)                                                                               = nullptr;
        Handle(SPLINTER3D_CL_CALL* createProgramWithSource)(Handle, Uint, const char**, const std::size_t*, Int*)                       = nullptr;
        Int(SPLINTER3D_CL_CALL* buildProgram)(Handle, Uint, const Handle*, const char*, void*, void*)                                   = nullptr;
        Int(SPLINTER3D_CL_CALL* getProgramBuildInfo)(Handle, Handle, Uint, std::size_t, void*, std::size_t*)                            = nullptr;
        Int(SPLINTER3D_CL_CALL* releaseProgram)(Handle)                                                                                 = nullptr;
        Handle(SPLINTER3D_CL_CALL* createKernel)(Handle, const char*, Int*)                                                             = nullptr;
        Int(SPLINTER3D_CL_CALL* releaseKernel)(Handle)                                                                                  = nullptr;
        Int(SPLINTER3D_CL_CALL* getKernelWorkGroupInfo)(Handle, Handle, Uint, std::size_t, void*, std::size_t*)                         = nullptr;
        Int(SPLINTER3D_CL_CALL* setKernelArg)(Handle, Uint, std::size_t, const void*)                                                   = nullptr;
        Int(SPLINTER3D_CL_CALL* enqueueNDRangeKernel)(Handle, Handle, Uint, const std::size_t*, const std::size_t*, const std::size_t*, Uint,
                                                      const Handle*, Handle*)                                                           = nullptr;
        Int(SPLINTER3D_CL_CALL* enqueueReadBuffer)(Handle, Handle, Uint, std::size_t, std::size_t, void*, Uint, const Handle*, Handle*) = nullptr;
        Int(SPLINTER3D_CL_CALL* flush)(Handle)                                                                                          = nullptr;
    };
} // namespace platform::gpu::opencl
