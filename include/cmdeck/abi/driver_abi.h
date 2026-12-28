#pragma once

#include "cmdeck/abi/abi.h"

namespace cmdeck {

inline constexpr u32 kCmdeckDriverAbiVersion = 1u;

enum class DriverClass : u16 {
    Bus     = 0u,
    Display = 1u,
    Gpu3d   = 2u,
    Input   = 3u,
    Storage = 4u,
    Net     = 5u,
    Audio   = 6u,
    Misc    = 7u,
};

struct CmdeckKernelApi {
    u32 abi_version = kCmdeckDriverAbiVersion;
    u32 struct_size = 0u;
    void* device_manager = nullptr;

    void (CMDECK_ABI *log_write)(const char* ptr, usize len) noexcept = nullptr;
    u64 (CMDECK_ABI *monotonic_ns)() noexcept = nullptr;
    void (CMDECK_ABI *sleep_us)(u32 us) noexcept = nullptr;
    void* (CMDECK_ABI *alloc_heap)(usize size, usize align) noexcept = nullptr;
    void (CMDECK_ABI *free_heap)(void* ptr, usize size, usize align) noexcept = nullptr;

    // Allocates contiguous 4 KiB DMA pages (< 4 GiB preferred when dma32_only != 0).
    i32 (CMDECK_ABI *alloc_dma_pages)(usize pages, u8 dma32_only, u64* out_phys, void** out_virt) noexcept = nullptr;
    void (CMDECK_ABI *free_dma_pages)(u64 phys, void* virt, usize pages) noexcept = nullptr;

    void* (CMDECK_ABI *map_mmio)(u64 phys, usize bytes) noexcept = nullptr;
    void (CMDECK_ABI *unmap_mmio)(void* virt, usize bytes) noexcept = nullptr;
    void* (CMDECK_ABI *map_wc)(u64 phys, usize bytes) noexcept = nullptr;
    void (CMDECK_ABI *unmap_wc)(void* virt, usize bytes) noexcept = nullptr;

    usize (CMDECK_ABI *read_boot_cmdline)(char* dst, usize cap) noexcept = nullptr;
    i32 (CMDECK_ABI *vfs_read_file_alloc)(const char* path, usize path_len, u8** out_ptr, usize* out_len) noexcept = nullptr;
    void (CMDECK_ABI *vfs_free_buf)(u8* ptr, usize len) noexcept = nullptr;

    i32 (CMDECK_ABI *register_service)(const char* name, void* ptr) noexcept = nullptr;
    void* (CMDECK_ABI *query_service)(const char* name) noexcept = nullptr;
};

struct CmdeckDriverDescriptor {
    u32 abi_version = kCmdeckDriverAbiVersion;
    u16 driver_class = 0u;
    u16 priority = 100u; // Lower value probes earlier
    const char* name = nullptr;
    i32 (CMDECK_ABI *probe)(const CmdeckKernelApi* api) noexcept = nullptr;
    void (CMDECK_ABI *remove)(const CmdeckKernelApi* api) noexcept = nullptr;
};

} // namespace cmdeck

#if defined(CMDECK_BUILDING_KMOD)
#define CMDECK_DRIVER(var_name, drv_class, drv_prio, drv_name, probe_fn, remove_fn)          \
    static const ::cmdeck::CmdeckDriverDescriptor kCmdeckDrvDesc_##var_name{                 \
        ::cmdeck::kCmdeckDriverAbiVersion,                                                   \
        ::keel::to_underlying(drv_class),                                                    \
        drv_prio,                                                                            \
        drv_name,                                                                            \
        probe_fn,                                                                            \
        remove_fn,                                                                           \
    };                                                                                       \
    extern "C" CMDECK_ABI const ::cmdeck::CmdeckDriverDescriptor*                            \
    cmdeck_kmod_descriptor() noexcept {                                                      \
        return &kCmdeckDrvDesc_##var_name;                                                   \
    }                                                                                        \
    extern "C" CMDECK_ABI ::keel::i32                                                        \
    cmdeck_kmod_init(const ::cmdeck::CmdeckKernelApi* api) noexcept {                        \
        return (probe_fn != nullptr) ? (*probe_fn)(api) : 0;                                 \
    }                                                                                        \
    extern "C" CMDECK_ABI void                                                               \
    cmdeck_kmod_exit(const ::cmdeck::CmdeckKernelApi* api) noexcept {                        \
        if (remove_fn != nullptr) {                                                          \
            (*remove_fn)(api);                                                               \
        }                                                                                    \
    }
#else
#define CMDECK_DRIVER(var_name, drv_class, drv_prio, drv_name, probe_fn, remove_fn)          \
    const ::cmdeck::CmdeckDriverDescriptor&                                                  \
    cmdeck_builtin_driver_##var_name() noexcept {                                            \
        static const ::cmdeck::CmdeckDriverDescriptor desc{                                  \
            ::cmdeck::kCmdeckDriverAbiVersion,                                               \
            ::keel::to_underlying(drv_class),                                                \
            drv_prio,                                                                        \
            drv_name,                                                                        \
            probe_fn,                                                                        \
            remove_fn,                                                                       \
        };                                                                                   \
        return desc;                                                                         \
    }
#endif
