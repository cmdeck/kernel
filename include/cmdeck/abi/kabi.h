#pragma once

#include "cmdeck/abi/prelude.h"
#include "keel/core.h"

// On freestanding x86_64, UEFI PE/COFF (BOOTX64.EFI) uses ms_abi while ELF64
// *.kmod modules use System V AMD64 ABI. Every function pointer crossing the
// kernel <-> driver module boundary MUST carry CMDECK_KABI.
#if defined(KEEL_FREESTANDING) && (defined(__x86_64__) || defined(_M_X64))
#define CMDECK_KABI __attribute__((sysv_abi))
#else
#define CMDECK_KABI
#endif

namespace cmdeck {

inline constexpr u32 kCmdeckKabiVersion = 1u;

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
    u32 kabi_version = kCmdeckKabiVersion;
    u32 struct_size = 0u;
    void* device_manager = nullptr;

    void (CMDECK_KABI *log_write)(const char* ptr, usize len) noexcept = nullptr;
    u64 (CMDECK_KABI *monotonic_ns)() noexcept = nullptr;
    void (CMDECK_KABI *sleep_us)(u32 us) noexcept = nullptr;
    void* (CMDECK_KABI *alloc_heap)(usize size, usize align) noexcept = nullptr;
    void (CMDECK_KABI *free_heap)(void* ptr, usize size, usize align) noexcept = nullptr;

    // Allocates contiguous 4 KiB DMA pages (< 4 GiB preferred when dma32_only != 0).
    i32 (CMDECK_KABI *alloc_dma_pages)(usize pages, u8 dma32_only, u64* out_phys, void** out_virt) noexcept = nullptr;
    void (CMDECK_KABI *free_dma_pages)(u64 phys, void* virt, usize pages) noexcept = nullptr;

    void* (CMDECK_KABI *map_mmio)(u64 phys, usize bytes) noexcept = nullptr;
    void (CMDECK_KABI *unmap_mmio)(void* virt, usize bytes) noexcept = nullptr;
    void* (CMDECK_KABI *map_wc)(u64 phys, usize bytes) noexcept = nullptr;
    void (CMDECK_KABI *unmap_wc)(void* virt, usize bytes) noexcept = nullptr;

    usize (CMDECK_KABI *read_boot_cmdline)(char* dst, usize cap) noexcept = nullptr;
    i32 (CMDECK_KABI *vfs_read_file_alloc)(const char* path, usize path_len, u8** out_ptr, usize* out_len) noexcept = nullptr;
    void (CMDECK_KABI *vfs_free_buf)(u8* ptr, usize len) noexcept = nullptr;

    i32 (CMDECK_KABI *register_service)(const char* name, void* ptr) noexcept = nullptr;
    void* (CMDECK_KABI *query_service)(const char* name) noexcept = nullptr;
};

struct CmdeckDriverDescriptor {
    u32 kabi_version = kCmdeckKabiVersion;
    u16 driver_class = 0u;
    u16 priority = 100u; // Lower value probes earlier
    const char* name = nullptr;
    i32 (CMDECK_KABI *probe)(const CmdeckKernelApi* api) noexcept = nullptr;
    void (CMDECK_KABI *remove)(const CmdeckKernelApi* api) noexcept = nullptr;
};

} // namespace cmdeck

#if defined(CMDECK_BUILDING_KMOD)
#define CMDECK_DRIVER(var_name, drv_class, drv_prio, drv_name, probe_fn, remove_fn)          \
    static const ::cmdeck::CmdeckDriverDescriptor kCmdeckDrvDesc_##var_name{                 \
        ::cmdeck::kCmdeckKabiVersion,                                                        \
        ::keel::to_underlying(drv_class),                                                    \
        drv_prio,                                                                            \
        drv_name,                                                                            \
        probe_fn,                                                                            \
        remove_fn,                                                                           \
    };                                                                                       \
    extern "C" CMDECK_KABI const ::cmdeck::CmdeckDriverDescriptor*                           \
    cmdeck_kmod_descriptor() noexcept {                                                      \
        return &kCmdeckDrvDesc_##var_name;                                                   \
    }                                                                                        \
    extern "C" CMDECK_KABI ::keel::i32                                                       \
    cmdeck_kmod_init(const ::cmdeck::CmdeckKernelApi* api) noexcept {                        \
        return (probe_fn != nullptr) ? (*probe_fn)(api) : 0;                                 \
    }                                                                                        \
    extern "C" CMDECK_KABI void                                                              \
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
            ::cmdeck::kCmdeckKabiVersion,                                                    \
            ::keel::to_underlying(drv_class),                                                \
            drv_prio,                                                                        \
            drv_name,                                                                        \
            probe_fn,                                                                        \
            remove_fn,                                                                       \
        };                                                                                   \
        return desc;                                                                         \
    }
#endif
