#pragma once
#include "cmdeck/abi/prelude.h"
#include "cmdeck/abi/driver_abi.h"

#include "keel/array.h"
#include "cmdeck/kernel/page_alloc.h"
#include "keel/core.h"
#include "keel/error.h"
#include "keel/memory.h"
#include "keel/ref.h"
#include "keel/result.h"
#include "keel/static_array.h"
#include "keel/string.h"

namespace cmdeck {

inline constexpr usize kDrvSigTrailerBytes = 88u;
inline constexpr u32 kDrvSigAlgEd25519 = 1u;
inline constexpr u32 kDrvMaxTrustedKeys = 8u;
inline constexpr u32 kDrvFlagGlobal = 1u << 0;

using DrvEd25519VerifyFn = bool (*)(const StaticArray<u8, 32>& pub_key,
                                    ByteRef message,
                                    const StaticArray<u8, 64>& signature) noexcept;

using DrvEd25519SignFn = void (*)(const StaticArray<u8, 32>& secret_seed,
                                  ByteRef message,
                                  StaticArray<u8, 64>& out_signature) noexcept;

struct DrvHandle {
    u64 id = 0u;
    void* opaque = nullptr;
};

struct DrvVmLayout {
    u64 head_guard_va = 0u;
    u64 load_base_va = 0u;
    u64 text_va = 0u;
    u64 rodata_va = 0u;
    u64 data_va = 0u;
    u64 tail_guard_va = 0u;
    usize mapped_pages = 0u;
};

struct DrvModuleInfo {
    FixedString<48> name{};
    FixedString<96> path{};
    u16 driver_class = 0u;
    u64 load_base_va = 0u;
    usize mapped_pages = 0u;
    u32 ref_count = 0u;
};

// Portable keyring and DRVSIG01 trailer verification/signing API (works on Host and Bare-Metal).
void drv_set_ed25519_verifier(DrvEd25519VerifyFn verify_fn) noexcept;
[[nodiscard]] Error drv_add_trusted_key(u32 key_id, const StaticArray<u8, 32>& pub_key) noexcept;
void drv_clear_trusted_keys() noexcept;
[[nodiscard]] Result<ByteRef> drv_verify_signed_image(ByteRef signed_blob) noexcept;
[[nodiscard]] Result<Array<u8>> drv_sign_image_with(ByteRef raw_elf,
                                                    u32 key_id,
                                                    DrvEd25519SignFn sign_fn,
                                                    const StaticArray<u8, 32>& secret_seed,
                                                    Allocator* alloc = nullptr);

// Kernel symbol registry (shared portable API).
[[nodiscard]] Error drv_register_symbol(StringRef name, void* addr) noexcept;
[[nodiscard]] void* drv_find_kernel_symbol(StringRef name) noexcept;

#if defined(KEEL_FREESTANDING)
// Initializes the driver loader (*.drv) and registers built-in CMDECK_ABI runtime exports.
void drv_loader_init(PageBitmapAllocator& pages) noexcept;
void drv_set_kernel_api(const CmdeckKernelApi* api) noexcept;

// Verifies Ed25519 signature, maps into KernelVM with Guard Pages + strict W^X + RELRO,
// runs DT_INIT_ARRAY, and invokes `cmdeck_driver_init(&api)` when present.
[[nodiscard]] Result<void*> drv_load_from_bytes(ByteRef signed_blob,
                                                StringRef logical_path,
                                                u32 flags = 0u) noexcept;
[[nodiscard]] Result<void*> drv_load_file(StringRef path, u32 flags = 0u) noexcept;
[[nodiscard]] void* drv_lookup_symbol(void* handle, StringRef name) noexcept;
[[nodiscard]] Result<String> drv_path_from_address(const void* addr, Allocator* alloc = nullptr);
[[nodiscard]] DrvVmLayout drv_query_layout(const void* handle) noexcept;
[[nodiscard]] usize drv_list_loaded(MutArrayRef<DrvModuleInfo> out) noexcept;
void drv_unload(void* handle) noexcept;
[[nodiscard]] usize drv_loaded_count() noexcept;
#endif

} // namespace cmdeck
