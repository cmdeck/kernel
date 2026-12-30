#include "comdat_throw_helper.hpp"

#include "keel/memory.h"
#include "keel/ref.h"

namespace cmdeck {

void console_write(keel::StringRef) noexcept {}

[[noreturn]] void halt_forever() noexcept {
    __builtin_trap();
}

} // namespace cmdeck

namespace keel {

namespace {

struct StaticTestHeap {
    alignas(16) u8 buf[262144];
    usize offset = 0u;
};

StaticTestHeap g_heap{};

void* heap_alloc(void*, usize sz, usize align) noexcept {
    const usize a = (align < 16u) ? 16u : align;
    const usize mask = a - 1u;
    g_heap.offset = (g_heap.offset + mask) & ~mask;
    if (g_heap.offset + sz > sizeof(g_heap.buf)) {
        return nullptr;
    }
    void* p = g_heap.buf + g_heap.offset;
    g_heap.offset += sz;
    return p;
}

void* heap_realloc(void* ctx, void* ptr, usize oldSz, usize newSz, usize align) noexcept {
    void* np = heap_alloc(ctx, newSz, align);
    if (np != nullptr && ptr != nullptr && oldSz > 0u) {
        const usize copyBytes = (oldSz < newSz) ? oldSz : newSz;
        auto* dst = static_cast<u8*>(np);
        const auto* src = static_cast<const u8*>(ptr);
        for (usize i = 0u; i < copyBytes; ++i) {
            dst[i] = src[i];
        }
    }
    return np;
}

void heap_free(void*, void*, usize, usize) noexcept {}

Allocator g_alloc{&heap_alloc, &heap_realloc, &heap_free, nullptr};

} // namespace

Allocator* system_allocator() noexcept { return &g_alloc; }
Allocator* default_allocator() noexcept { return &g_alloc; }

} // namespace keel

extern "C" {

void _ZdlPv(void*) noexcept {}
void _ZdlPvy(void*, keel::usize) noexcept {}

keel::usize strlen(const char* s) noexcept {
    keel::usize n = 0u;
    while (s != nullptr && s[n] != '\0') {
        ++n;
    }
    return n;
}

void* memset(void* dst, keel::i32 val, keel::usize n) noexcept {
    auto* d = static_cast<keel::u8*>(dst);
    const keel::u8 b = keel::as<keel::u8>(val & 0xFF);
    for (keel::usize i = 0u; i < n; ++i) {
        d[i] = b;
    }
    return dst;
}

void* memcpy(void* dst, const void* src, keel::usize n) noexcept {
    auto* d = static_cast<keel::u8*>(dst);
    const auto* s = static_cast<const keel::u8*>(src);
    for (keel::usize i = 0u; i < n; ++i) {
        d[i] = s[i];
    }
    return dst;
}

void* memmove(void* dst, const void* src, keel::usize n) noexcept {
    auto* d = static_cast<keel::u8*>(dst);
    const auto* s = static_cast<const keel::u8*>(src);
    if (d < s) {
        for (keel::usize i = 0u; i < n; ++i) {
            d[i] = s[i];
        }
    } else if (d > s) {
        for (keel::usize i = n; i > 0u; --i) {
            d[i - 1u] = s[i - 1u];
        }
    }
    return dst;
}

keel::i32 __cxa_guard_acquire(keel::u64* g) noexcept {
    return (*reinterpret_cast<const keel::u8*>(g) == 0u) ? 1 : 0;
}
void __cxa_guard_release(keel::u64* g) noexcept {
    *reinterpret_cast<keel::u8*>(g) = 1u;
}
void __cxa_guard_abort(keel::u64* g) noexcept {
    *reinterpret_cast<keel::u8*>(g) = 0u;
}
keel::i32 __cxa_atexit(void (*)(void*), void*, void*) noexcept { return 0; }
keel::i32 __cxa_thread_atexit(void (*)(void*), void*, void*) noexcept { return 0; }
keel::i32 atexit(void (*)()) noexcept { return 0; }
void* __dso_handle = nullptr;
void __cxa_pure_virtual() noexcept { __builtin_trap(); }

// Minimal PE TLS directory so the Win64 loader initializes `%gs:0x58` for `thread_local` in `cxx_eh_rtti.cpp`.
keel::u32 _tls_index = 0u;
__attribute__((section(".tls"), used)) keel::u8 g_test_tls_start = 0u;
__attribute__((section(".tls$ZZZ"), used)) keel::u8 g_test_tls_end = 0u;
__attribute__((section(".rdata$T"), used))
const struct {
    keel::u64 startRaw;
    keel::u64 endRaw;
    keel::u64 indexAddr;
    keel::u64 callbacksAddr;
    keel::u32 zeroFill;
    keel::u32 characteristics;
} _tls_used = {
    reinterpret_cast<keel::u64>(&g_test_tls_start),
    reinterpret_cast<keel::u64>(&g_test_tls_end) + 1ULL,
    reinterpret_cast<keel::u64>(&_tls_index),
    0ULL,
    0u,
    0u,
};

} // extern "C"

namespace {

// Diamond virtual multiple inheritance hierarchy to exercise `__vmi_class_type_info` & `__dynamic_cast`.
struct VBase {
    keel::i32 v = 10;
    virtual ~VBase() noexcept = default;
};
struct VLeft : virtual VBase {
    keel::i32 l = 20;
};
struct VRight : virtual VBase {
    keel::i32 r = 30;
};
struct VDiamond : VLeft, VRight {
    keel::i32 d = 40;
};

[[gnu::noinline]] void throw_int_for_catch_all(keel::i32 v, keel::i32* cleanups) {
    cmdeck::eh_test::RaiiCounter g(cleanups);
    throw v;
}

} // namespace

extern "C" keel::i32 mainCRTStartup() {
    // 1. Cross-TU COMDAT inline template throw + RAII cleanup + derived-to-base catch + rethrow (`throw;`).
    keel::i32 cleanups = 0;
    keel::i32 caughtCode = 0;
    keel::i32 rethrownTag = 0;

    try {
        try {
            cmdeck::eh_test::comdat_throw_with_raii<cmdeck::eh_test::DerivedErr>(42, &cleanups);
        } catch (const cmdeck::eh_test::BaseErr& e) {
            caughtCode = e.code;
            throw;
        }
    } catch (const cmdeck::eh_test::DerivedErr& d) {
        rethrownTag = d.tag();
    }

    if (cleanups != 1 || caughtCode != 42 || rethrownTag != 2) {
        return 11;
    }

    // 2. Throw from the first TU's instantiation of the same COMDAT template.
    cleanups = 0;
    caughtCode = 0;
    try {
        cmdeck::eh_test::trigger_comdat_from_other_tu(73, &cleanups);
    } catch (const cmdeck::eh_test::BaseErr& e) {
        caughtCode = e.code;
    } catch (...) {
        return 12;
    }
    if (cleanups != 2 || caughtCode != 73) {
        return 13;
    }

    // 3. `catch (...)` (NULL TType entry under relative/indirect DWARF encoding) after non-matching specific catch.
    cleanups = 0;
    bool caughtAll = false;
    try {
        throw_int_for_catch_all(99, &cleanups);
    } catch (const cmdeck::eh_test::BaseErr&) {
        return 14;
    } catch (...) {
        caughtAll = true;
    }
    if (!caughtAll || cleanups != 1) {
        return 15;
    }

    // 4. VMI diamond `dynamic_cast` cross-cast (`VLeft*` -> `VRight*` and `VBase*` -> `VDiamond*`) + VMI upcast catch.
    VDiamond dia{};
    VLeft* lp = &dia;
    auto* rp = dynamic_cast<VRight*>(lp);
    VBase* bp = &dia;
    auto* dp = dynamic_cast<VDiamond*>(bp);
    if (rp != &dia || dp != &dia || rp->r != 30 || dp->d != 40) {
        return 16;
    }

    keel::i32 vmiVal = 0;
    try {
        throw VDiamond{};
    } catch (const VBase& vb) {
        vmiVal = vb.v;
    }
    if (vmiVal != 10) {
        return 17;
    }

    return 0;
}
