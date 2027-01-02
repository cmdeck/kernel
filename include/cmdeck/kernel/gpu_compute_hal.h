#pragma once
#include "cmdeck/abi/prelude.h"

#include "cmdeck/abi/abi.h"
#include "cmdeck/abi/driver_abi.h"
#include "cmdeck/kernel/gpu_hal.h"
#include "cmdeck/kernel/gpu_ir.h"
#include "cmdeck/kernel/pcie.h"
#include "keel/array.h"
#include "keel/core.h"
#include "keel/error.h"
#include "keel/optional.h"
#include "keel/ref.h"
#include "keel/result.h"
#include "keel/static_array.h"
#include "keel/string.h"
#include "keel/sync.h"

namespace cmdeck {

inline constexpr u32 kCmdeckGpuComputeAbiVersion = 1u;
inline constexpr usize kGpuMaxComputeAdapters = 8u;
inline constexpr usize kGpuMaxBindings = 16u;
inline constexpr usize kGpuMaxPushConstBytes = 64u;

/// Physical PCI GPU core record shared safely between an optional `DisplayDriver`
/// and a compute driver (`*_compute.drv`), supporting both active-display GPUs
/// and headless secondary discrete accelerators (`active_heads == 0`).
struct GpuPciCore {
    u32 core_id = 0u;
    PcieBdf pci_bdf{};
    u16 vendor_id = 0u;
    u16 device_id = 0u;
    u8 class_code = 0u;
    u8 subclass = 0u;
    u8 prog_if = 0u;
    u8 revision_id = 0u;

    u64 bar0_phys = 0u;
    u64 bar0_size = 0u;
    u64 bar1_phys = 0u;
    u64 bar1_size = 0u;
    u64 bar2_phys = 0u;
    u64 bar2_size = 0u;

    u64 reserved_display_offset = 0u;
    u64 reserved_display_bytes = 0u; // 0 on headless dGPU!
    bool shares_engine_with_ui = false;
    bool rebar_full_vram = false;
    DisplayDriver* bound_display = nullptr;
};

/// Hardware capability passport of a compute GPU adapter.
struct GpuComputeCaps {
    GpuBackendKind backend = GpuBackendKind::None;
    u16 pci_vendor_id = 0u;
    u16 pci_device_id = 0u;
    u32 arch_code = 0u; // e.g. 75/86/89/120 (SM), 1030/1100 (GFX), 120 (Gen12)

    bool is_uma_shared_ram = false;
    bool shares_engine_with_ui = false;
    bool supports_multi_context = false;
    bool supports_preemption = false;
    bool supports_buffer_share = false;
    bool has_async_transfer = false;
    bool has_rebar_full = false;

    bool has_fp16_alu = false;
    bool has_fp64_alu = false;
    u32 fp64_rate_denom = 0u; // FP64 throughput ratio 1:N vs FP32 (e.g. 64 on GeForce, 2 on HPC, 0 = none)
    bool has_int8_dp4a = false;
    bool has_matrix_cores = false;
    bool supports_2m_pages = false;
    bool supports_native_isa = false;

    u64 total_vram_bytes = 0u;
    u64 reserved_display_bytes = 0u;
    u64 usable_vram_bytes = 0u;
    u64 free_vram_bytes = 0u;
    u64 cpu_visible_bar_bytes = 0u;

    u32 compute_units = 0u;
    u32 subgroup_size = 32u;
    u32 max_workgroup_threads = 1024u;
    u32 max_shared_mem_bytes = 49152u;
    u32 max_optin_shared_mem_bytes = 0u;
    FixedString<64> device_name{};
};

enum class GpuQueueKind : u8 {
    Compute = 0,
    Transfer = 1,
};

enum class GpuContextPriority : u8 {
    Background = 0,
    Normal = 1,
    Interactive = 2,
    Realtime = 3,
};

struct GpuContextCreateDesc {
    u32 owner_pid = 0u; // 0 = Ring-0 kernel context (e.g. numkit), >0 = Ring-3 process PID
    GpuContextPriority priority = GpuContextPriority::Normal;
    u64 max_vram_quota_bytes = 0u; // 0 = unrestricted up to usable_vram_bytes
    u32 tdr_timeout_ms = 0u;       // 0 = auto (2500 ms if shares_engine_with_ui, 30000 ms on dedicated dGPU)
};

namespace GpuAllocFlags {
inline constexpr u32 kNone = 0u;
inline constexpr u32 kVram = 1u << 0;
inline constexpr u32 kHuge2M = 1u << 1;
inline constexpr u32 kHostVisibleWc = 1u << 2;
inline constexpr u32 kReclaimableCache = 1u << 3;
inline constexpr u32 kReadOnly = 1u << 4;
} // namespace GpuAllocFlags

struct GpuBufferInfo {
    u64 buffer_id = 0u;
    u64 gpu_va = 0u;
    u64 size_bytes = 0u;
    u32 page_granularity = 4096u;
    u32 flags = 0u;
    u8* host_ptr = nullptr;
};

struct GpuSharedBufferToken {
    u64 export_token = 0u;
    u64 size_bytes = 0u;
    u32 adapter_index = 0u;
};

enum class ComputeProgramFormat : u8 {
    KeelIr = 0,
    NativeIsa = 1,
};

enum class NativeKernelBuiltin : u8 {
    None = 0,
    SgemmTiled = 1,       // C[M,N] = alpha * A[M,K] * B[K,N] + beta * C[M,N] (FP32 FMA)
    DgemmTiled = 2,       // C[M,N] = alpha * A[M,K] * B[K,N] + beta * C[M,N] (FP64 IEEE FMA)
    CgemmTiled = 3,       // Complex64 interleaved (re, im) tiled GEMM
    FftRadixStockham = 4, // 1D / Batched Complex64 Stockham radix-2 FFT stage / pass
    Q8GemvDp4a = 5,       // Quantized INT8 dp4a GEMV + warp butterfly reduction
};

struct GpuProgramCreateDesc {
    ComputeProgramFormat format = ComputeProgramFormat::KeelIr;
    NativeKernelBuiltin builtin = NativeKernelBuiltin::None;
    const GpuIrModule* keel_ir = nullptr;
    ByteRef native_binary{};
    u32 dynamic_shared_mem_bytes = 0u;
};

struct GpuFenceInfo {
    u64 fence_id = 0u;
    u64 gpu_va = 0u;
    const volatile u64* cpu_seq_ptr = nullptr;
};

enum class GpuCmdKind : u8 {
    Nop = 0,
    Dispatch = 1,
    CopyBuffer = 2,
    FillBuffer = 3,
    Barrier = 4,
    WaitFence = 5,
    SignalFence = 6,
};

struct GpuComputeCmd {
    GpuCmdKind kind = GpuCmdKind::Nop;
    GpuQueueKind queue = GpuQueueKind::Compute;

    // Dispatch fields
    u64 program_id = 0u;
    u32 grid_dim[3]{1u, 1u, 1u};
    u32 block_dim[3]{0u, 0u, 0u};
    u32 shared_mem_bytes = 0u;
    u64 bindings[kGpuMaxBindings]{};
    u32 binding_count = 0u;
    u8 push_constants[kGpuMaxPushConstBytes]{};
    u32 push_const_bytes = 0u;

    // CopyBuffer / FillBuffer fields
    u64 src_buffer_id = 0u;
    u64 dst_buffer_id = 0u;
    u64 src_offset = 0u;
    u64 dst_offset = 0u;
    u64 byte_count = 0u;
    u32 fill_pattern_u32 = 0u;

    // WaitFence / SignalFence fields
    u64 fence_id = 0u;
    u64 fence_value = 0u;
};

struct GpuContextStats {
    u64 active_vram_bytes = 0u;
    u64 reclaimable_vram_bytes = 0u;
    u64 max_vram_quota_bytes = 0u;
    u64 submitted_batches = 0u;
    u32 tdr_resets = 0u;
    bool context_lost = false;
    bool vram_pressure_pending = false;
};

/// Binary-safe POD dispatch table (`CMDECK_ABI` = `sysv_abi`) across `BOOTX64.EFI` (`ms_abi`)
/// and loadable ELF64 `*.drv` compute drivers. Zero C++ virtual tables cross the module boundary.
struct CmdeckGpuComputeOps {
    u32 abi_version = kCmdeckGpuComputeAbiVersion;
    u32 struct_size = as<u32>(sizeof(CmdeckGpuComputeOps));
    void* driver_self = nullptr;

    i32 (CMDECK_ABI *query_caps)(void* self, GpuComputeCaps* out_caps) noexcept = nullptr;

    // Isolated per-process / Ring-0 GPU contexts
    i32 (CMDECK_ABI *create_context)(void* self,
                                     const GpuContextCreateDesc* desc,
                                     u64* out_ctx_id) noexcept = nullptr;
    i32 (CMDECK_ABI *destroy_context)(void* self, u64 ctx_id) noexcept = nullptr;
    i32 (CMDECK_ABI *reset_context_tdr)(void* self, u64 ctx_id) noexcept = nullptr;
    i32 (CMDECK_ABI *query_context_stats)(void* self,
                                          u64 ctx_id,
                                          GpuContextStats* out_stats) noexcept = nullptr;

    // VRAM, 2 MiB Huge Pages, Pinned Host Shm import, Cross-Process Export/Import, & Reclaim
    i32 (CMDECK_ABI *alloc_buffer)(void* self,
                                   u64 ctx_id,
                                   u64 size_bytes,
                                   u32 flags,
                                   GpuBufferInfo* out_buf) noexcept = nullptr;
    i32 (CMDECK_ABI *import_host_memory)(void* self,
                                         u64 ctx_id,
                                         u64 host_phys,
                                         void* host_virt,
                                         u64 size_bytes,
                                         u32 flags,
                                         GpuBufferInfo* out_buf) noexcept = nullptr;
    i32 (CMDECK_ABI *free_buffer)(void* self, u64 ctx_id, u64 buffer_id) noexcept = nullptr;
    i32 (CMDECK_ABI *export_buffer)(void* self,
                                    u64 ctx_id,
                                    u64 buffer_id,
                                    u64* out_export_token,
                                    u64* out_size_bytes) noexcept = nullptr;
    i32 (CMDECK_ABI *import_shared_buffer)(void* self,
                                           u64 target_ctx_id,
                                           u64 export_token,
                                           u32 flags,
                                           GpuBufferInfo* out_buf) noexcept = nullptr;
    i32 (CMDECK_ABI *release_export_token)(void* self, u64 export_token) noexcept = nullptr;
    i32 (CMDECK_ABI *reclaim_cache)(void* self,
                                    u64 target_bytes,
                                    u64* out_reclaimed_bytes) noexcept = nullptr;

    // Compute shaders (`KeelGpuIr::Compute` + verified `NativeIsa` fast-paths)
    i32 (CMDECK_ABI *create_program)(void* self,
                                     u64 ctx_id,
                                     const GpuProgramCreateDesc* desc,
                                     u64* out_program_id) noexcept = nullptr;
    i32 (CMDECK_ABI *destroy_program)(void* self, u64 ctx_id, u64 program_id) noexcept = nullptr;

    // 64-bit Memory Timeline Fences & Batched Command Submission
    i32 (CMDECK_ABI *create_fence)(void* self,
                                   u64 ctx_id,
                                   u64 initial_value,
                                   GpuFenceInfo* out_fence) noexcept = nullptr;
    i32 (CMDECK_ABI *destroy_fence)(void* self, u64 ctx_id, u64 fence_id) noexcept = nullptr;
    i32 (CMDECK_ABI *read_fence)(void* self,
                                 u64 ctx_id,
                                 u64 fence_id,
                                 u64* out_value) noexcept = nullptr;
    i32 (CMDECK_ABI *wait_fence)(void* self,
                                 u64 ctx_id,
                                 u64 fence_id,
                                 u64 target_value,
                                 u64 timeout_ns) noexcept = nullptr;
    i32 (CMDECK_ABI *submit_batch)(void* self,
                                   u64 ctx_id,
                                   const GpuComputeCmd* cmds,
                                   usize cmd_count) noexcept = nullptr;
};

/// Ergonomic Ring-0 C++ wrapper around a registered `CmdeckGpuComputeOps` adapter.
class GpuComputeAdapter {
public:
    constexpr GpuComputeAdapter() noexcept = default;
    constexpr explicit GpuComputeAdapter(u32 index, const CmdeckGpuComputeOps& ops) noexcept
        : m_index(index), m_ops(ops), m_valid(ops.query_caps != nullptr) {}

    [[nodiscard]] bool is_valid() const noexcept { return m_valid; }
    [[nodiscard]] u32 adapter_index() const noexcept { return m_index; }
    [[nodiscard]] const CmdeckGpuComputeOps& raw_ops() const noexcept { return m_ops; }

    [[nodiscard]] Result<GpuComputeCaps> query_caps() const noexcept;
    [[nodiscard]] Result<u64> create_context(const GpuContextCreateDesc& desc = {}) const noexcept;
    [[nodiscard]] Error destroy_context(u64 ctx_id) const noexcept;
    [[nodiscard]] Error reset_context_tdr(u64 ctx_id) const noexcept;
    [[nodiscard]] Result<GpuContextStats> query_context_stats(u64 ctx_id) const noexcept;

    [[nodiscard]] Result<GpuBufferInfo> alloc_buffer(u64 ctx_id,
                                                     u64 size_bytes,
                                                     u32 flags = GpuAllocFlags::kVram) const noexcept;
    [[nodiscard]] Result<GpuBufferInfo> import_host_memory(u64 ctx_id,
                                                           u64 host_phys,
                                                           void* host_virt,
                                                           u64 size_bytes,
                                                           u32 flags = GpuAllocFlags::kNone) const noexcept;
    [[nodiscard]] Error free_buffer(u64 ctx_id, u64 buffer_id) const noexcept;
    [[nodiscard]] Result<GpuSharedBufferToken> export_buffer(u64 ctx_id, u64 buffer_id) const noexcept;
    [[nodiscard]] Result<GpuBufferInfo> import_shared_buffer(u64 target_ctx_id,
                                                             const GpuSharedBufferToken& token,
                                                             u32 flags = GpuAllocFlags::kNone) const noexcept;
    [[nodiscard]] Error release_export_token(u64 export_token) const noexcept;
    [[nodiscard]] Result<u64> reclaim_cache(u64 target_bytes) const noexcept;

    [[nodiscard]] Result<u64> create_program(u64 ctx_id, const GpuProgramCreateDesc& desc) const noexcept;
    [[nodiscard]] Error destroy_program(u64 ctx_id, u64 program_id) const noexcept;

    [[nodiscard]] Result<GpuFenceInfo> create_fence(u64 ctx_id, u64 initial_value = 0u) const noexcept;
    [[nodiscard]] Error destroy_fence(u64 ctx_id, u64 fence_id) const noexcept;
    [[nodiscard]] Result<u64> read_fence(u64 ctx_id, u64 fence_id) const noexcept;
    [[nodiscard]] Error wait_fence(u64 ctx_id,
                                   u64 fence_id,
                                   u64 target_value,
                                   u64 timeout_ns = 5000000000ULL) const noexcept;
    [[nodiscard]] Error submit_batch(u64 ctx_id, ArrayRef<GpuComputeCmd> cmds) const noexcept;

private:
    u32 m_index = 0u;
    CmdeckGpuComputeOps m_ops{};
    bool m_valid = false;
};

/// System-wide registry of physical `GpuPciCore` devices and active `GpuComputeAdapter`s.
class GpuComputeRegistry {
public:
    GpuComputeRegistry() noexcept = default;

    [[nodiscard]] Result<u32> register_pci_core(const GpuPciCore& core) noexcept;
    [[nodiscard]] Error update_pci_core_display(PcieBdf bdf,
                                                DisplayDriver* drv,
                                                u64 reserved_offset,
                                                u64 reserved_bytes) noexcept;
    [[nodiscard]] usize pci_core_count() const noexcept;
    [[nodiscard]] Optional<GpuPciCore> pci_core_at(usize idx) const noexcept;
    [[nodiscard]] Optional<GpuPciCore> find_pci_core(PcieBdf bdf) const noexcept;

    [[nodiscard]] Result<u32> register_adapter(const CmdeckGpuComputeOps& ops) noexcept;
    void unregister_adapter(void* driver_self) noexcept;
    void clear() noexcept;

    [[nodiscard]] usize adapter_count() const noexcept;
    [[nodiscard]] Optional<GpuComputeAdapter> adapter_at(usize idx) const noexcept;

    /// Selects the best compute adapter: prefers a dedicated discrete GPU (`!is_uma_shared_ram &&
    /// !shares_engine_with_ui`), then any discrete GPU, then an UMA iGPU.
    [[nodiscard]] Optional<GpuComputeAdapter> select_preferred_compute_adapter(
        bool require_fp64 = false) const noexcept;

private:
    mutable Mutex m_mu{};
    StaticArray<GpuPciCore, kGpuMaxComputeAdapters> m_cores{};
    usize m_core_count = 0u;
    StaticArray<CmdeckGpuComputeOps, kGpuMaxComputeAdapters> m_adapters{};
    StaticArray<bool, kGpuMaxComputeAdapters> m_adapter_used{};
    usize m_adapter_count = 0u;
};

[[nodiscard]] GpuComputeRegistry& global_gpu_compute_registry() noexcept;

} // namespace cmdeck
