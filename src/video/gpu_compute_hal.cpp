#include "cmdeck/kernel/gpu_compute_hal.h"

namespace cmdeck {
using namespace keel;

namespace {

[[nodiscard]] constexpr Error abi_rc_to_error(i32 rc) noexcept {
    if (rc == 0) return Error::ok();
    if (rc > 0 && rc <= 32) {
        return Error{static_cast<ErrorCode>(rc), rc};
    }
    return Error{ErrorCode::IoError, rc};
}

} // namespace

Result<GpuComputeCaps> GpuComputeAdapter::query_caps() const noexcept {
    if (!m_valid || !m_ops.query_caps) return Error{ErrorCode::InvalidArgument, 0};
    GpuComputeCaps caps{};
    const Error e = abi_rc_to_error(m_ops.query_caps(m_ops.driver_self, &caps));
    if (!e.is_ok()) return e;
    return caps;
}

Result<u64> GpuComputeAdapter::create_context(const GpuContextCreateDesc& desc) const noexcept {
    if (!m_valid || !m_ops.create_context) return Error{ErrorCode::InvalidArgument, 0};
    u64 id = 0u;
    const Error e = abi_rc_to_error(m_ops.create_context(m_ops.driver_self, &desc, &id));
    if (!e.is_ok()) return e;
    return id;
}

Error GpuComputeAdapter::destroy_context(u64 ctx_id) const noexcept {
    if (!m_valid || !m_ops.destroy_context) return Error{ErrorCode::InvalidArgument, 0};
    return abi_rc_to_error(m_ops.destroy_context(m_ops.driver_self, ctx_id));
}

Error GpuComputeAdapter::reset_context_tdr(u64 ctx_id) const noexcept {
    if (!m_valid || !m_ops.reset_context_tdr) return Error{ErrorCode::NotSupported, 0};
    return abi_rc_to_error(m_ops.reset_context_tdr(m_ops.driver_self, ctx_id));
}

Result<GpuContextStats> GpuComputeAdapter::query_context_stats(u64 ctx_id) const noexcept {
    if (!m_valid || !m_ops.query_context_stats) return Error{ErrorCode::InvalidArgument, 0};
    GpuContextStats st{};
    const Error e = abi_rc_to_error(m_ops.query_context_stats(m_ops.driver_self, ctx_id, &st));
    if (!e.is_ok()) return e;
    return st;
}

Result<GpuBufferInfo> GpuComputeAdapter::alloc_buffer(u64 ctx_id, u64 size_bytes, u32 flags) const noexcept {
    if (!m_valid || !m_ops.alloc_buffer) return Error{ErrorCode::InvalidArgument, 0};
    GpuBufferInfo info{};
    const Error e = abi_rc_to_error(m_ops.alloc_buffer(m_ops.driver_self, ctx_id, size_bytes, flags, &info));
    if (!e.is_ok()) return e;
    return info;
}

Result<GpuBufferInfo> GpuComputeAdapter::import_host_memory(u64 ctx_id,
                                                            u64 host_phys,
                                                            void* host_virt,
                                                            u64 size_bytes,
                                                            u32 flags) const noexcept {
    if (!m_valid || !m_ops.import_host_memory) return Error{ErrorCode::NotSupported, 0};
    GpuBufferInfo info{};
    const Error e = abi_rc_to_error(
        m_ops.import_host_memory(m_ops.driver_self, ctx_id, host_phys, host_virt, size_bytes, flags, &info));
    if (!e.is_ok()) return e;
    return info;
}

Error GpuComputeAdapter::free_buffer(u64 ctx_id, u64 buffer_id) const noexcept {
    if (!m_valid || !m_ops.free_buffer) return Error{ErrorCode::InvalidArgument, 0};
    return abi_rc_to_error(m_ops.free_buffer(m_ops.driver_self, ctx_id, buffer_id));
}

Result<GpuSharedBufferToken> GpuComputeAdapter::export_buffer(u64 ctx_id, u64 buffer_id) const noexcept {
    if (!m_valid || !m_ops.export_buffer) return Error{ErrorCode::NotSupported, 0};
    GpuSharedBufferToken tok{};
    tok.adapter_index = m_index;
    const Error e = abi_rc_to_error(
        m_ops.export_buffer(m_ops.driver_self, ctx_id, buffer_id, &tok.export_token, &tok.size_bytes));
    if (!e.is_ok()) return e;
    return tok;
}

Result<GpuBufferInfo> GpuComputeAdapter::import_shared_buffer(u64 target_ctx_id,
                                                              const GpuSharedBufferToken& token,
                                                              u32 flags) const noexcept {
    if (!m_valid || !m_ops.import_shared_buffer) return Error{ErrorCode::NotSupported, 0};
    if (token.adapter_index != m_index) return Error{ErrorCode::InvalidArgument, 0};
    GpuBufferInfo info{};
    const Error e = abi_rc_to_error(
        m_ops.import_shared_buffer(m_ops.driver_self, target_ctx_id, token.export_token, flags, &info));
    if (!e.is_ok()) return e;
    return info;
}

Error GpuComputeAdapter::release_export_token(u64 export_token) const noexcept {
    if (!m_valid || !m_ops.release_export_token) return Error{ErrorCode::NotSupported, 0};
    return abi_rc_to_error(m_ops.release_export_token(m_ops.driver_self, export_token));
}

Result<u64> GpuComputeAdapter::reclaim_cache(u64 target_bytes) const noexcept {
    if (!m_valid || !m_ops.reclaim_cache) return Error{ErrorCode::NotSupported, 0};
    u64 reclaimed = 0u;
    const Error e = abi_rc_to_error(m_ops.reclaim_cache(m_ops.driver_self, target_bytes, &reclaimed));
    if (!e.is_ok()) return e;
    return reclaimed;
}

Result<u64> GpuComputeAdapter::create_program(u64 ctx_id, const GpuProgramCreateDesc& desc) const noexcept {
    if (!m_valid || !m_ops.create_program) return Error{ErrorCode::InvalidArgument, 0};
    u64 pid = 0u;
    const Error e = abi_rc_to_error(m_ops.create_program(m_ops.driver_self, ctx_id, &desc, &pid));
    if (!e.is_ok()) return e;
    return pid;
}

Error GpuComputeAdapter::destroy_program(u64 ctx_id, u64 program_id) const noexcept {
    if (!m_valid || !m_ops.destroy_program) return Error{ErrorCode::InvalidArgument, 0};
    return abi_rc_to_error(m_ops.destroy_program(m_ops.driver_self, ctx_id, program_id));
}

Result<GpuFenceInfo> GpuComputeAdapter::create_fence(u64 ctx_id, u64 initial_value) const noexcept {
    if (!m_valid || !m_ops.create_fence) return Error{ErrorCode::InvalidArgument, 0};
    GpuFenceInfo info{};
    const Error e = abi_rc_to_error(m_ops.create_fence(m_ops.driver_self, ctx_id, initial_value, &info));
    if (!e.is_ok()) return e;
    return info;
}

Error GpuComputeAdapter::destroy_fence(u64 ctx_id, u64 fence_id) const noexcept {
    if (!m_valid || !m_ops.destroy_fence) return Error{ErrorCode::InvalidArgument, 0};
    return abi_rc_to_error(m_ops.destroy_fence(m_ops.driver_self, ctx_id, fence_id));
}

Result<u64> GpuComputeAdapter::read_fence(u64 ctx_id, u64 fence_id) const noexcept {
    if (!m_valid || !m_ops.read_fence) return Error{ErrorCode::InvalidArgument, 0};
    u64 val = 0u;
    const Error e = abi_rc_to_error(m_ops.read_fence(m_ops.driver_self, ctx_id, fence_id, &val));
    if (!e.is_ok()) return e;
    return val;
}

Error GpuComputeAdapter::wait_fence(u64 ctx_id, u64 fence_id, u64 target_value, u64 timeout_ns) const noexcept {
    if (!m_valid || !m_ops.wait_fence) return Error{ErrorCode::InvalidArgument, 0};
    return abi_rc_to_error(m_ops.wait_fence(m_ops.driver_self, ctx_id, fence_id, target_value, timeout_ns));
}

Error GpuComputeAdapter::submit_batch(u64 ctx_id, ArrayRef<GpuComputeCmd> cmds) const noexcept {
    if (!m_valid || !m_ops.submit_batch) return Error{ErrorCode::InvalidArgument, 0};
    if (cmds.empty()) return Error::ok();
    return abi_rc_to_error(m_ops.submit_batch(m_ops.driver_self, ctx_id, cmds.data(), cmds.size()));
}

Result<u32> GpuComputeRegistry::register_pci_core(const GpuPciCore& core) noexcept {
    LockGuard guard(m_mu);
    for (usize i = 0u; i < m_core_count; ++i) {
        if (m_cores[i].pci_bdf == core.pci_bdf) {
            m_cores[i] = core;
            m_cores[i].core_id = as<u32>(i);
            return as<u32>(i);
        }
    }
    if (m_core_count >= kGpuMaxComputeAdapters) {
        return Error{ErrorCode::Overflow, 0};
    }
    const u32 idx = as<u32>(m_core_count);
    m_cores[m_core_count] = core;
    m_cores[m_core_count].core_id = idx;
    ++m_core_count;
    return idx;
}

Error GpuComputeRegistry::update_pci_core_display(PcieBdf bdf,
                                                  DisplayDriver* drv,
                                                  u64 reserved_offset,
                                                  u64 reserved_bytes) noexcept {
    LockGuard guard(m_mu);
    for (usize i = 0u; i < m_core_count; ++i) {
        if (m_cores[i].pci_bdf == bdf) {
            m_cores[i].bound_display = drv;
            m_cores[i].shares_engine_with_ui = (drv != nullptr);
            m_cores[i].reserved_display_offset = reserved_offset;
            m_cores[i].reserved_display_bytes = reserved_bytes;
            return Error::ok();
        }
    }
    return Error{ErrorCode::NotFound, 0};
}

usize GpuComputeRegistry::pci_core_count() const noexcept {
    LockGuard guard(m_mu);
    return m_core_count;
}

Optional<GpuPciCore> GpuComputeRegistry::pci_core_at(usize idx) const noexcept {
    LockGuard guard(m_mu);
    if (idx >= m_core_count) return {};
    return m_cores[idx];
}

Optional<GpuPciCore> GpuComputeRegistry::find_pci_core(PcieBdf bdf) const noexcept {
    LockGuard guard(m_mu);
    for (usize i = 0u; i < m_core_count; ++i) {
        if (m_cores[i].pci_bdf == bdf) {
            return m_cores[i];
        }
    }
    return {};
}

Result<u32> GpuComputeRegistry::register_adapter(const CmdeckGpuComputeOps& ops) noexcept {
    if (ops.abi_version != kCmdeckGpuComputeAbiVersion || ops.query_caps == nullptr) {
        return Error{ErrorCode::InvalidArgument, 0};
    }
    LockGuard guard(m_mu);
    for (usize i = 0u; i < kGpuMaxComputeAdapters; ++i) {
        if (m_adapter_used[i] && m_adapters[i].driver_self == ops.driver_self && ops.driver_self != nullptr) {
            m_adapters[i] = ops;
            return as<u32>(i);
        }
    }
    for (usize i = 0u; i < kGpuMaxComputeAdapters; ++i) {
        if (!m_adapter_used[i]) {
            m_adapters[i] = ops;
            m_adapter_used[i] = true;
            if (i + 1u > m_adapter_count) {
                m_adapter_count = i + 1u;
            }
            return as<u32>(i);
        }
    }
    return Error{ErrorCode::Overflow, 0};
}

void GpuComputeRegistry::unregister_adapter(void* driver_self) noexcept {
    LockGuard guard(m_mu);
    for (usize i = 0u; i < kGpuMaxComputeAdapters; ++i) {
        if (m_adapter_used[i] && m_adapters[i].driver_self == driver_self) {
            m_adapters[i] = CmdeckGpuComputeOps{};
            m_adapter_used[i] = false;
        }
    }
    while (m_adapter_count > 0u && !m_adapter_used[m_adapter_count - 1u]) {
        --m_adapter_count;
    }
}

void GpuComputeRegistry::clear() noexcept {
    LockGuard guard(m_mu);
    m_core_count = 0u;
    for (usize i = 0u; i < kGpuMaxComputeAdapters; ++i) {
        m_cores[i] = GpuPciCore{};
        m_adapters[i] = CmdeckGpuComputeOps{};
        m_adapter_used[i] = false;
    }
    m_adapter_count = 0u;
}

usize GpuComputeRegistry::adapter_count() const noexcept {
    LockGuard guard(m_mu);
    usize n = 0u;
    for (usize i = 0u; i < m_adapter_count; ++i) {
        if (m_adapter_used[i]) ++n;
    }
    return n;
}

Optional<GpuComputeAdapter> GpuComputeRegistry::adapter_at(usize idx) const noexcept {
    LockGuard guard(m_mu);
    if (idx >= m_adapter_count || !m_adapter_used[idx]) return {};
    return GpuComputeAdapter(as<u32>(idx), m_adapters[idx]);
}

Optional<GpuComputeAdapter> GpuComputeRegistry::select_preferred_compute_adapter(bool require_fp64) const noexcept {
    LockGuard guard(m_mu);
    Optional<GpuComputeAdapter> best{};
    u32 best_score = 0u;
    for (usize i = 0u; i < m_adapter_count; ++i) {
        if (!m_adapter_used[i]) continue;
        GpuComputeAdapter cand(as<u32>(i), m_adapters[i]);
        auto cr = cand.query_caps();
        if (!cr.is_ok()) continue;
        const GpuComputeCaps& caps = cr.value();
        if (require_fp64 && (!caps.has_fp64_alu || caps.fp64_rate_denom == 0u)) continue;

        u32 score = 10u;
        if (!caps.is_uma_shared_ram) score += 100u;         // Prefer discrete GPU over iGPU
        if (!caps.shares_engine_with_ui) score += 200u;     // Prefer headless dedicated compute GPU!
        if (caps.has_matrix_cores) score += 20u;
        score += as<u32>((caps.usable_vram_bytes >> 30) & 0x3FULL);
        if (!best.has_value() || score > best_score) {
            best = cand;
            best_score = score;
        }
    }
    return best;
}

GpuComputeRegistry& global_gpu_compute_registry() noexcept {
    static GpuComputeRegistry g_reg{};
    return g_reg;
}

} // namespace cmdeck
