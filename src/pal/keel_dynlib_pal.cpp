#include "keel/dynlib.h"
#include "cmdeck/kernel/kmod.h"

#if defined(KEEL_FREESTANDING)

namespace keel {

Result<String> dynlib_path_from_address(const void* addr, Allocator* alloc) {
    return cmdeck::kmod_path_from_address(addr, alloc);
}

Result<DynLib> DynLib::open(StringRef path, DynLibFlags flags) {
    const u32 kflags = has_flag(flags, DynLibFlags::Global) ? cmdeck::kKmodFlagGlobal : 0u;
    auto res = cmdeck::kmod_load_file(path, kflags);
    if (res.is_err()) {
        return res.error();
    }
    return DynLib(res.value());
}

void* DynLib::symbol_raw(StringRef name) const {
    if (!m_handle) return nullptr;
    return cmdeck::kmod_lookup_symbol(m_handle, name);
}

void DynLib::close() noexcept {
    if (m_handle) {
        cmdeck::kmod_unload(m_handle);
        m_handle = nullptr;
    }
}

} // namespace keel

#endif // KEEL_FREESTANDING
