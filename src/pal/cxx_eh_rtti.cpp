#include "cmdeck/kernel/arch.h"
#include "keel/exception.h"
#include "keel/memory.h"

#include <cstddef>
#include <cstdint>
#include <exception>
#include <typeinfo>

namespace cmdeck {
[[noreturn]] void halt_forever() noexcept;
} // namespace cmdeck

// ============================================================================
// 1. Itanium C++ ABI RTTI Hierarchy (`std::type_info` & `__cxxabiv1::*`)
// ============================================================================

namespace {

[[nodiscard]] bool cstr_eq(const char* a, const char* b) noexcept {
    if (a == b) return true;
    if (!a || !b) return false;
    while (*a != '\0' && *a == *b) {
        ++a;
        ++b;
    }
    return *a == *b;
}

[[nodiscard]] const char* strip_star_name(const char* n) noexcept {
    return (n && n[0] == '*') ? (n + 1) : n;
}

} // namespace

namespace std {

type_info::~type_info() noexcept = default;

bool type_info::operator==(const type_info& rhs) const noexcept {
    if (this == &rhs) return true;
    return cstr_eq(strip_star_name(__type_name), strip_star_name(rhs.__type_name));
}

[[noreturn]] void terminate() noexcept {
    cmdeck::console_write("[CMDECK-CXX] FATAL: std::terminate()\n");
    cmdeck::halt_forever();
}

} // namespace std

namespace __cxxabiv1 {

class __fundamental_type_info : public std::type_info {
public:
    constexpr explicit __fundamental_type_info(const char* n) noexcept : std::type_info(n) {}
    ~__fundamental_type_info() noexcept override;
};
__fundamental_type_info::~__fundamental_type_info() noexcept = default;

class __array_type_info : public std::type_info {
public:
    explicit __array_type_info(const char* n) noexcept : std::type_info(n) {}
    ~__array_type_info() noexcept override;
};
__array_type_info::~__array_type_info() noexcept = default;

class __function_type_info : public std::type_info {
public:
    explicit __function_type_info(const char* n) noexcept : std::type_info(n) {}
    ~__function_type_info() noexcept override;
};
__function_type_info::~__function_type_info() noexcept = default;

class __enum_type_info : public std::type_info {
public:
    explicit __enum_type_info(const char* n) noexcept : std::type_info(n) {}
    ~__enum_type_info() noexcept override;
};
__enum_type_info::~__enum_type_info() noexcept = default;

class __class_type_info : public std::type_info {
public:
    constexpr explicit __class_type_info(const char* n) noexcept : std::type_info(n) {}
    ~__class_type_info() noexcept override;

    virtual bool can_upcast(const __class_type_info* target,
                            const void* obj,
                            const void*& out_adjusted) const noexcept;
};
__class_type_info::~__class_type_info() noexcept = default;

class __si_class_type_info : public __class_type_info {
public:
    const __class_type_info* __base_type;

    constexpr __si_class_type_info(const char* n, const __class_type_info* base) noexcept
        : __class_type_info(n), __base_type(base) {}
    ~__si_class_type_info() noexcept override;

    bool can_upcast(const __class_type_info* target,
                    const void* obj,
                    const void*& out_adjusted) const noexcept override;
};
__si_class_type_info::~__si_class_type_info() noexcept = default;

struct __base_class_type_info {
    const __class_type_info* __base_type;
    std::ptrdiff_t __offset_flags;

    static constexpr std::ptrdiff_t __virtual_mask = 0x1;
    static constexpr std::ptrdiff_t __public_mask = 0x2;
    static constexpr int __offset_shift = 8;
};

class __vmi_class_type_info : public __class_type_info {
public:
    unsigned int __flags;
    unsigned int __base_count;
    __base_class_type_info __base_info[1];

    constexpr explicit __vmi_class_type_info(const char* n) noexcept
        : __class_type_info(n), __flags(0u), __base_count(0u), __base_info{} {}
    ~__vmi_class_type_info() noexcept override;

    bool can_upcast(const __class_type_info* target,
                    const void* obj,
                    const void*& out_adjusted) const noexcept override;
};
__vmi_class_type_info::~__vmi_class_type_info() noexcept = default;

class __pbase_type_info : public std::type_info {
public:
    unsigned int __flags;
    const std::type_info* __pointee;

    constexpr __pbase_type_info(const char* n, unsigned int f, const std::type_info* p) noexcept
        : std::type_info(n), __flags(f), __pointee(p) {}
    ~__pbase_type_info() noexcept override;
};
__pbase_type_info::~__pbase_type_info() noexcept = default;

class __pointer_type_info : public __pbase_type_info {
public:
    constexpr __pointer_type_info(const char* n, unsigned int f, const std::type_info* p) noexcept
        : __pbase_type_info(n, f, p) {}
    ~__pointer_type_info() noexcept override;
};
__pointer_type_info::~__pointer_type_info() noexcept = default;

class __pointer_to_member_type_info : public __pbase_type_info {
public:
    const __class_type_info* __context;

    __pointer_to_member_type_info(const char* n,
                                  unsigned int f,
                                  const std::type_info* p,
                                  const __class_type_info* ctx) noexcept
        : __pbase_type_info(n, f, p), __context(ctx) {}
    ~__pointer_to_member_type_info() noexcept override;
};
__pointer_to_member_type_info::~__pointer_to_member_type_info() noexcept = default;

bool __class_type_info::can_upcast(const __class_type_info* target,
                                   const void* obj,
                                   const void*& out_adjusted) const noexcept {
    if (!target) return false;
    if (*this == *target) {
        out_adjusted = obj;
        return true;
    }
    return false;
}

bool __si_class_type_info::can_upcast(const __class_type_info* target,
                                      const void* obj,
                                      const void*& out_adjusted) const noexcept {
    if (!target) return false;
    if (*this == *target) {
        out_adjusted = obj;
        return true;
    }
    if (__base_type) {
        return __base_type->can_upcast(target, obj, out_adjusted);
    }
    return false;
}

bool __vmi_class_type_info::can_upcast(const __class_type_info* target,
                                       const void* obj,
                                       const void*& out_adjusted) const noexcept {
    if (!target) return false;
    if (*this == *target) {
        out_adjusted = obj;
        return true;
    }
    const void* found = nullptr;
    bool any = false;
    for (unsigned int i = 0u; i < __base_count; ++i) {
        const __base_class_type_info& b = __base_info[i];
        if ((b.__offset_flags & __base_class_type_info::__public_mask) == 0) {
            continue;
        }
        std::ptrdiff_t off = b.__offset_flags >> __base_class_type_info::__offset_shift;
        const void* base_obj = nullptr;
        if (obj != nullptr) {
            const auto* bytes = static_cast<const std::uint8_t*>(obj);
            if ((b.__offset_flags & __base_class_type_info::__virtual_mask) != 0) {
                const auto* vtable = *reinterpret_cast<const std::uint8_t* const*>(obj);
                off = *reinterpret_cast<const std::ptrdiff_t*>(vtable + off);
            }
            base_obj = bytes + off;
        }
        const void* cand = nullptr;
        if (b.__base_type && b.__base_type->can_upcast(target, base_obj, cand)) {
            if (!any) {
                found = cand;
                any = true;
            } else if (cand != found) {
                return false;
            }
        }
    }
    if (any) {
        out_adjusted = found;
        return true;
    }
    return false;
}

} // namespace __cxxabiv1

namespace {

[[nodiscard]] const void* vptr_of(const std::type_info* ti) noexcept {
    return ti ? *reinterpret_cast<const void* const*>(ti) : nullptr;
}

[[nodiscard]] bool is_class_ti(const std::type_info* ti) noexcept {
    if (!ti) return false;
    static const __cxxabiv1::__class_type_info kClsSample("__cls");
    static const __cxxabiv1::__si_class_type_info kSiSample("__si", &kClsSample);
    static const __cxxabiv1::__vmi_class_type_info kVmiSample("__vmi");
    const void* vp = vptr_of(ti);
    return vp == vptr_of(&kClsSample) || vp == vptr_of(&kSiSample) || vp == vptr_of(&kVmiSample);
}

[[nodiscard]] bool is_pointer_ti(const std::type_info* ti) noexcept {
    if (!ti) return false;
    static const __cxxabiv1::__fundamental_type_info kVoidSample("v");
    static const __cxxabiv1::__pointer_type_info kPtrSample("Pv", 0u, &kVoidSample);
    return vptr_of(ti) == vptr_of(&kPtrSample);
}

[[nodiscard]] bool can_catch_type(const std::type_info* catch_ti,
                                  const std::type_info* thrown_ti,
                                  void* thrown_obj,
                                  void*& out_adjusted) noexcept {
    if (!catch_ti) {
        out_adjusted = thrown_obj;
        return true;
    }
    if (!thrown_ti) return false;
    if (*catch_ti == *thrown_ti) {
        out_adjusted = thrown_obj;
        return true;
    }
    if (is_class_ti(catch_ti) && is_class_ti(thrown_ti)) {
        const auto* catch_cls = static_cast<const __cxxabiv1::__class_type_info*>(catch_ti);
        const auto* thrown_cls = static_cast<const __cxxabiv1::__class_type_info*>(thrown_ti);
        const void* adj = nullptr;
        if (thrown_cls->can_upcast(catch_cls, thrown_obj, adj)) {
            out_adjusted = const_cast<void*>(adj);
            return true;
        }
        return false;
    }
    if (is_pointer_ti(catch_ti) && is_pointer_ti(thrown_ti) && thrown_obj != nullptr) {
        const auto* cp = static_cast<const __cxxabiv1::__pointer_type_info*>(catch_ti);
        const auto* tp = static_cast<const __cxxabiv1::__pointer_type_info*>(thrown_ti);
        if ((tp->__flags & ~cp->__flags) != 0u) {
            return false;
        }
        void* ptr_val = *static_cast<void**>(thrown_obj);
        if (cp->__pointee && cp->__pointee->name()[0] == 'v' && cp->__pointee->name()[1] == '\0') {
            out_adjusted = ptr_val;
            return true;
        }
        if (cp->__pointee && tp->__pointee && *cp->__pointee == *tp->__pointee) {
            out_adjusted = ptr_val;
            return true;
        }
        if (is_class_ti(cp->__pointee) && is_class_ti(tp->__pointee)) {
            const void* adj = nullptr;
            if (static_cast<const __cxxabiv1::__class_type_info*>(tp->__pointee)
                    ->can_upcast(static_cast<const __cxxabiv1::__class_type_info*>(cp->__pointee), ptr_val, adj)) {
                out_adjusted = const_cast<void*>(adj);
                return true;
            }
        }
    }
    return false;
}

[[nodiscard]] bool verify_contains_subobject(const __cxxabiv1::__class_type_info* cur_ti,
                                             const void* cur_obj,
                                             const __cxxabiv1::__class_type_info* want_src_ti,
                                             const void* want_src_obj) noexcept {
    if (!cur_ti || !cur_obj) return false;
    if (*cur_ti == *want_src_ti && cur_obj == want_src_obj) {
        return true;
    }
    static const __cxxabiv1::__class_type_info kClsSample("__cls");
    static const __cxxabiv1::__si_class_type_info kSiSample("__si", &kClsSample);
    static const __cxxabiv1::__vmi_class_type_info kVmiSample("__vmi");
    const void* vp = vptr_of(cur_ti);
    if (vp == vptr_of(&kSiSample)) {
        const auto* si = static_cast<const __cxxabiv1::__si_class_type_info*>(cur_ti);
        return verify_contains_subobject(si->__base_type, cur_obj, want_src_ti, want_src_obj);
    }
    if (vp == vptr_of(&kVmiSample)) {
        const auto* vmi = static_cast<const __cxxabiv1::__vmi_class_type_info*>(cur_ti);
        for (unsigned int i = 0u; i < vmi->__base_count; ++i) {
            const auto& b = vmi->__base_info[i];
            if ((b.__offset_flags & __cxxabiv1::__base_class_type_info::__public_mask) == 0) {
                continue;
            }
            std::ptrdiff_t off = b.__offset_flags >> __cxxabiv1::__base_class_type_info::__offset_shift;
            const auto* bytes = static_cast<const std::uint8_t*>(cur_obj);
            if ((b.__offset_flags & __cxxabiv1::__base_class_type_info::__virtual_mask) != 0) {
                const auto* vtable = *reinterpret_cast<const std::uint8_t* const*>(cur_obj);
                off = *reinterpret_cast<const std::ptrdiff_t*>(vtable + off);
            }
            if (verify_contains_subobject(b.__base_type, bytes + off, want_src_ti, want_src_obj)) {
                return true;
            }
        }
    }
    return false;
}

} // namespace

extern "C" void* __dynamic_cast(const void* sub,
                                const __cxxabiv1::__class_type_info* src,
                                const __cxxabiv1::__class_type_info* dst,
                                std::ptrdiff_t /*src2dst_offset*/) noexcept {
    if (!sub || !src) return nullptr;
    const void* vtable = *static_cast<const void* const*>(sub);
    if (!vtable) return nullptr;
    const std::ptrdiff_t off_to_top = reinterpret_cast<const std::ptrdiff_t*>(vtable)[-2];
    const auto* whole_ti = reinterpret_cast<const __cxxabiv1::__class_type_info* const*>(vtable)[-1];
    if (!whole_ti) return nullptr;
    const void* whole_obj = static_cast<const std::uint8_t*>(sub) + off_to_top;
    if (!dst) {
        return const_cast<void*>(whole_obj);
    }
    if (!verify_contains_subobject(whole_ti, whole_obj, src, sub)) {
        return nullptr;
    }
    const void* target_obj = nullptr;
    if (whole_ti->can_upcast(dst, whole_obj, target_obj)) {
        return const_cast<void*>(target_obj);
    }
    return nullptr;
}

// ============================================================================
// 2. Itanium C++ Exception Header & Catch Stack (`__cxa_*`)
// ============================================================================

namespace {

constexpr std::uint64_t kClangCxxExceptionClass = 0x434C4E47432B2B00ULL; // "CLNGC++\0"

struct UnwindException {
    std::uint64_t exception_class;
    void (*exception_cleanup)(int, UnwindException*);
    std::uint64_t private_1;
    std::uint64_t private_2;
};

struct alignas(16) CxaExceptionHeader {
    const std::type_info* exceptionType;
    void (*exceptionDestructor)(void*);
    int handlerCount;
    int handlerSwitchValue;
    void* adjustedPtr;
    CxaExceptionHeader* nextCaught;
    std::size_t allocBytes;
    bool fromEmergency;
    alignas(16) UnwindException unwindHeader;
};

static_assert((sizeof(CxaExceptionHeader) % 16u) == 0u, "CxaExceptionHeader must preserve 16-byte payload alignment");

constexpr std::size_t kEmergencyBufBytes = 1024u;
alignas(16) thread_local std::uint8_t t_emergency_buf[kEmergencyBufBytes]{};
thread_local bool t_emergency_in_use = false;
thread_local CxaExceptionHeader* t_caught_head = nullptr;

[[nodiscard]] CxaExceptionHeader* header_from_thrown_object(void* thrown_obj) noexcept {
    return static_cast<CxaExceptionHeader*>(thrown_obj) - 1;
}

[[nodiscard]] CxaExceptionHeader* header_from_unwind(void* unwind_arg) noexcept {
    auto* raw = static_cast<std::uint8_t*>(unwind_arg);
    return reinterpret_cast<CxaExceptionHeader*>(raw - offsetof(CxaExceptionHeader, unwindHeader));
}

[[nodiscard]] void* object_from_header(CxaExceptionHeader* hdr) noexcept {
    return static_cast<void*>(hdr + 1);
}

// ============================================================================
// 3. DWARF / Itanium LSDA (`GCC_except_table`) Parser
// ============================================================================

[[nodiscard]] std::uint64_t read_uleb128(const std::uint8_t*& p) noexcept {
    std::uint64_t result = 0u;
    unsigned int shift = 0u;
    for (;;) {
        const std::uint8_t byte = *p++;
        result |= static_cast<std::uint64_t>(byte & 0x7Fu) << shift;
        if ((byte & 0x80u) == 0u) break;
        shift += 7u;
    }
    return result;
}

[[nodiscard]] std::int64_t read_sleb128(const std::uint8_t*& p) noexcept {
    std::uint64_t result = 0u;
    unsigned int shift = 0u;
    std::uint8_t byte = 0u;
    do {
        byte = *p++;
        result |= static_cast<std::uint64_t>(byte & 0x7Fu) << shift;
        shift += 7u;
    } while ((byte & 0x80u) != 0u);
    if (shift < 64u && (byte & 0x40u) != 0u) {
        result |= (~std::uint64_t{0}) << shift;
    }
    return static_cast<std::int64_t>(result);
}

[[nodiscard]] std::uint16_t read_u16_unaligned(const std::uint8_t* p) noexcept {
    return static_cast<std::uint16_t>(p[0]) |
           static_cast<std::uint16_t>(static_cast<std::uint16_t>(p[1]) << 8u);
}

[[nodiscard]] std::uint32_t read_u32_unaligned(const std::uint8_t* p) noexcept {
    return static_cast<std::uint32_t>(p[0]) |
           (static_cast<std::uint32_t>(p[1]) << 8u) |
           (static_cast<std::uint32_t>(p[2]) << 16u) |
           (static_cast<std::uint32_t>(p[3]) << 24u);
}

[[nodiscard]] std::uint64_t read_u64_unaligned(const std::uint8_t* p) noexcept {
    return static_cast<std::uint64_t>(read_u32_unaligned(p)) |
           (static_cast<std::uint64_t>(read_u32_unaligned(p + 4u)) << 32u);
}

[[nodiscard]] std::uintptr_t read_encoded_ptr(const std::uint8_t*& p,
                                              std::uint8_t enc,
                                              std::uintptr_t base_addr = 0u) noexcept {
    if (enc == 0xFFu) return 0u;
    const std::uintptr_t pc = reinterpret_cast<std::uintptr_t>(p);
    std::uintptr_t val = 0u;
    switch (enc & 0x0Fu) {
    case 0x00u:
        val = static_cast<std::uintptr_t>(read_u64_unaligned(p));
        p += 8u;
        break;
    case 0x01u:
        val = static_cast<std::uintptr_t>(read_uleb128(p));
        break;
    case 0x02u:
        val = read_u16_unaligned(p);
        p += 2u;
        break;
    case 0x03u:
        val = read_u32_unaligned(p);
        p += 4u;
        break;
    case 0x04u:
        val = static_cast<std::uintptr_t>(read_u64_unaligned(p));
        p += 8u;
        break;
    case 0x09u:
        val = static_cast<std::uintptr_t>(read_sleb128(p));
        break;
    case 0x0Au:
        val = static_cast<std::uintptr_t>(static_cast<std::int16_t>(read_u16_unaligned(p)));
        p += 2u;
        break;
    case 0x0Bu:
        val = static_cast<std::uintptr_t>(static_cast<std::int32_t>(read_u32_unaligned(p)));
        p += 4u;
        break;
    case 0x0Cu:
        val = static_cast<std::uintptr_t>(static_cast<std::int64_t>(read_u64_unaligned(p)));
        p += 8u;
        break;
    default:
        cmdeck::console_write("[CMDECK-CXX] FATAL: unknown DWARF EH ptr encoding\n");
        cmdeck::halt_forever();
    }

    if (val == 0u) {
        return 0u;
    }
    switch (enc & 0x70u) {
    case 0x00u:
        break;
    case 0x10u:
        val += pc;
        break;
    case 0x30u:
        val += base_addr;
        break;
    default:
        break;
    }
    if ((enc & 0x80u) != 0u && val != 0u) {
        val = *reinterpret_cast<const std::uintptr_t*>(val);
    }
    return val;
}

[[nodiscard]] std::size_t ttype_entry_stride(std::uint8_t enc) noexcept {
    switch (enc & 0x0Fu) {
    case 0x02u:
    case 0x0Au:
        return 2u;
    case 0x03u:
    case 0x0Bu:
        return 4u;
    default:
        return 8u;
    }
}

enum class LsdaDecisionKind : std::uint8_t {
    ContinueUnwind = 0u,
    RunCleanup = 1u,
    CatchHandler = 2u,
    Terminate = 3u,
};

struct LsdaDecision {
    LsdaDecisionKind kind = LsdaDecisionKind::ContinueUnwind;
    std::uintptr_t landing_pad = 0u;
    std::intptr_t selector = 0;
    void* adjusted_ptr = nullptr;
};

[[maybe_unused]] [[nodiscard]] LsdaDecision evaluate_lsda(const std::uint8_t* lsda,
                                         std::uintptr_t func_start,
                                         std::uintptr_t call_ip,
                                         std::uintptr_t image_base,
                                         CxaExceptionHeader* exc_hdr) noexcept {
    LsdaDecision out{};
    if (!lsda) return out;

    const std::uint8_t* p = lsda;
    const std::uint8_t lpstart_enc = *p++;
    const std::uintptr_t lp_start = (lpstart_enc == 0xFFu)
        ? func_start
        : read_encoded_ptr(p, lpstart_enc, image_base);

    const std::uint8_t ttype_enc = *p++;
    const std::uint8_t* ttype_base = nullptr;
    if (ttype_enc != 0xFFu) {
        const std::uint64_t ttype_off = read_uleb128(p);
        ttype_base = p + ttype_off;
    }

    const std::uint8_t cs_enc = *p++;
    const std::uint64_t cs_len = read_uleb128(p);
    const std::uint8_t* cs_end = p + cs_len;
    const std::uint8_t* action_tbl = cs_end;

    bool found_site = false;
    std::uintptr_t lpad_off = 0u;
    std::uint64_t action_entry = 0u;

    while (p < cs_end) {
        const std::uintptr_t cs_start = read_encoded_ptr(p, cs_enc);
        const std::uintptr_t cs_size = read_encoded_ptr(p, cs_enc);
        const std::uintptr_t cs_lpad = read_encoded_ptr(p, cs_enc);
        const std::uint64_t cs_action = read_uleb128(p);
        const std::uintptr_t abs_start = func_start + cs_start;
        const std::uintptr_t abs_end = abs_start + cs_size;
        if (call_ip >= abs_start && call_ip < abs_end) {
            found_site = true;
            lpad_off = cs_lpad;
            action_entry = cs_action;
            break;
        }
    }

    if (!found_site || lpad_off == 0u) {
        return out;
    }

    const std::uintptr_t landing_pad_ip = lp_start + lpad_off;
    if (action_entry == 0u) {
        out.kind = LsdaDecisionKind::RunCleanup;
        out.landing_pad = landing_pad_ip;
        out.selector = 0;
        return out;
    }

    const std::uint8_t* act = action_tbl + (action_entry - 1u);
    bool saw_cleanup = false;
    void* thrown_obj = object_from_header(exc_hdr);

    for (;;) {
        const std::int64_t type_filter = read_sleb128(act);
        const std::uint8_t* next_base = act;
        const std::int64_t next_disp = read_sleb128(act);

        if (type_filter == 0) {
            saw_cleanup = true;
        } else if (type_filter > 0 && ttype_base != nullptr) {
            const std::size_t stride = ttype_entry_stride(ttype_enc);
            const std::uint8_t* entry_ptr =
                ttype_base - static_cast<std::size_t>(type_filter) * stride;
            const std::uintptr_t ti_addr = read_encoded_ptr(entry_ptr, ttype_enc, image_base);
            const auto* catch_ti = reinterpret_cast<const std::type_info*>(ti_addr);
            void* adjusted = nullptr;
            if (can_catch_type(catch_ti, exc_hdr->exceptionType, thrown_obj, adjusted)) {
                out.kind = LsdaDecisionKind::CatchHandler;
                out.landing_pad = landing_pad_ip;
                out.selector = static_cast<std::intptr_t>(type_filter);
                out.adjusted_ptr = adjusted;
                return out;
            }
        } else if (type_filter < 0) {
            out.kind = LsdaDecisionKind::Terminate;
            return out;
        }

        if (next_disp == 0) {
            break;
        }
        act = next_base + next_disp;
    }

    if (saw_cleanup) {
        out.kind = LsdaDecisionKind::RunCleanup;
        out.landing_pad = landing_pad_ip;
        out.selector = 0;
    }
    return out;
}

} // namespace

// ============================================================================
// 4. x86_64 PE32+ `.pdata` / `.xdata` Zero-Cost Stack Unwinder
// ============================================================================

#if defined(__x86_64__)

extern "C" std::uint8_t __ImageBase[];
extern "C" int __gxx_personality_seh0(...) noexcept;

namespace {

struct alignas(16) X64UnwindContext {
    // 0:RAX 1:RCX 2:RDX 3:RBX 4:RSP 5:RBP 6:RSI 7:RDI 8..15:R8..R15
    std::uint64_t gpr[16];
    std::uint64_t rip;
    std::uint64_t pad;
    alignas(16) std::uint8_t xmm[16][16];
};

static_assert(offsetof(X64UnwindContext, gpr) == 0x00u);
static_assert(offsetof(X64UnwindContext, rip) == 0x80u);
static_assert(offsetof(X64UnwindContext, xmm) == 0x90u);
static_assert(offsetof(X64UnwindContext, xmm) + 6u * 16u == 0xF0u);
static_assert(sizeof(X64UnwindContext) == 0x190u);

struct PeRuntimeFunction {
    std::uint32_t begin_rva;
    std::uint32_t end_rva;
    std::uint32_t unwind_info_rva;
};

struct PePdataView {
    const std::uint8_t* image_base = nullptr;
    std::size_t image_size = 0u;
    const PeRuntimeFunction* entries = nullptr;
    std::size_t count = 0u;
};

[[nodiscard]] PePdataView locate_pe_pdata() noexcept {
    PePdataView view{};
    const std::uint8_t* base = __ImageBase;
    if (!base || base[0] != 'M' || base[1] != 'Z') {
        return view;
    }
    const std::uint32_t pe_off = read_u32_unaligned(base + 0x3Cu);
    const std::uint8_t* pe = base + pe_off;
    if (pe[0] != 'P' || pe[1] != 'E' || pe[2] != 0u || pe[3] != 0u) {
        return view;
    }
    const std::uint16_t num_sections = read_u16_unaligned(pe + 6u);
    const std::uint16_t opt_hdr_size = read_u16_unaligned(pe + 20u);
    const std::uint8_t* opt_hdr = pe + 24u;
    view.image_size = read_u32_unaligned(opt_hdr + 56u);
    const std::uint8_t* sec_tbl = opt_hdr + opt_hdr_size;

    view.image_base = base;
    for (std::uint16_t i = 0u; i < num_sections; ++i) {
        const std::uint8_t* sh = sec_tbl + static_cast<std::size_t>(i) * 40u;
        if (sh[0] == '.' && sh[1] == 'p' && sh[2] == 'd' && sh[3] == 'a' &&
            sh[4] == 't' && sh[5] == 'a' && sh[6] == '\0') {
            const std::uint32_t vsize = read_u32_unaligned(sh + 8u);
            const std::uint32_t rva = read_u32_unaligned(sh + 12u);
            view.entries = reinterpret_cast<const PeRuntimeFunction*>(base + rva);
            view.count = static_cast<std::size_t>(vsize) / sizeof(PeRuntimeFunction);
            return view;
        }
    }
    return view;
}

[[nodiscard]] const PeRuntimeFunction* find_runtime_function(const PePdataView& pdata,
                                                             std::uint32_t pc_rva) noexcept {
    if (!pdata.entries || pdata.count == 0u) return nullptr;
    std::size_t lo = 0u;
    std::size_t hi = pdata.count;
    while (lo < hi) {
        const std::size_t mid = lo + (hi - lo) / 2u;
        const PeRuntimeFunction& rf = pdata.entries[mid];
        if (pc_rva < rf.begin_rva) {
            hi = mid;
        } else if (pc_rva >= rf.end_rva) {
            lo = mid + 1u;
        } else {
            return &rf;
        }
    }
    return nullptr;
}

[[nodiscard]] LsdaDecision inspect_x64_frame_lsda(const PePdataView& pdata,
                                                  std::uint64_t call_ip,
                                                  CxaExceptionHeader* exc_hdr) noexcept {
    const auto base_addr = reinterpret_cast<std::uintptr_t>(pdata.image_base);
    if (call_ip < base_addr || call_ip >= base_addr + pdata.image_size) {
        return LsdaDecision{};
    }
    const auto call_rva = static_cast<std::uint32_t>(call_ip - base_addr);
    const PeRuntimeFunction* rf = find_runtime_function(pdata, call_rva);
    if (!rf) return LsdaDecision{};

    // Follow UNW_FLAG_CHAININFO (0x4) to primary root RUNTIME_FUNCTION.
    for (unsigned int depth = 0u; depth < 16u && rf != nullptr; ++depth) {
        const std::uint8_t* ui = pdata.image_base + (rf->unwind_info_rva & ~std::uint32_t{1u});
        const std::uint8_t ver_flags = ui[0];
        const std::uint8_t flags = (ver_flags >> 3u) & 0x1Fu;
        const std::uint8_t count_codes = ui[2];
        const std::size_t aligned_codes = (static_cast<std::size_t>(count_codes) + 1u) & ~std::size_t{1u};
        const std::uint8_t* after_codes = ui + 4u + aligned_codes * 2u;

        if ((flags & 0x04u) != 0u) {
            rf = reinterpret_cast<const PeRuntimeFunction*>(after_codes);
            continue;
        }
        if ((flags & 0x03u) != 0u) {
            const std::uint32_t handler_rva = read_u32_unaligned(after_codes);
            const auto handler_addr = base_addr + handler_rva;
            const auto seh_pers = reinterpret_cast<std::uintptr_t>(&__gxx_personality_seh0);
            if (handler_addr == seh_pers) {
                const std::uint8_t* lsda = after_codes + 4u;
                const std::uintptr_t func_start = base_addr + rf->begin_rva;
                return evaluate_lsda(lsda, func_start, static_cast<std::uintptr_t>(call_ip), base_addr, exc_hdr);
            }
        }
        break;
    }
    return LsdaDecision{};
}

[[nodiscard]] bool step_x64_frame(const PePdataView& pdata, X64UnwindContext& ctx) noexcept {
    if (ctx.rip == 0u || ctx.gpr[4] == 0u) {
        return false;
    }
    const auto base_addr = reinterpret_cast<std::uintptr_t>(pdata.image_base);
    const std::uint64_t call_ip = ctx.rip - 1u;
    if (call_ip < base_addr || call_ip >= base_addr + pdata.image_size) {
        return false;
    }
    std::uint32_t cur_rva = static_cast<std::uint32_t>(call_ip - base_addr);
    const PeRuntimeFunction* rf = find_runtime_function(pdata, cur_rva);

    if (!rf) {
        // Pure zero-frame leaf function: pop return address directly.
        ctx.rip = *reinterpret_cast<const std::uint64_t*>(ctx.gpr[4]);
        ctx.gpr[4] += 8u;
        return ctx.rip != 0u;
    }

    bool saw_machframe = false;
    for (unsigned int chain_depth = 0u; chain_depth < 16u && rf != nullptr; ++chain_depth) {
        const std::uint8_t* ui = pdata.image_base + (rf->unwind_info_rva & ~std::uint32_t{1u});
        const std::uint8_t flags = (ui[0] >> 3u) & 0x1Fu;
        const std::uint8_t count_codes = ui[2];
        const std::uint8_t frame_reg = ui[3] & 0x0Fu;
        const std::uint8_t frame_off = (ui[3] >> 4u) & 0x0Fu;
        const auto* codes = reinterpret_cast<const std::uint16_t*>(ui + 4u);

        const std::uint32_t off_in_func = (cur_rva >= rf->begin_rva)
            ? (cur_rva - rf->begin_rva)
            : 0u;

        for (std::uint8_t i = 0u; i < count_codes; ++i) {
            const std::uint16_t c = codes[i];
            const std::uint8_t code_off = static_cast<std::uint8_t>(c & 0xFFu);
            const std::uint8_t op = static_cast<std::uint8_t>((c >> 8u) & 0x0Fu);
            const std::uint8_t info = static_cast<std::uint8_t>((c >> 12u) & 0x0Fu);

            auto slot_count_minus_one = [&]() noexcept -> std::uint8_t {
                switch (op) {
                case 1u: return (info == 0u) ? 1u : 2u; // UWOP_ALLOC_LARGE
                case 4u: return 1u;                     // UWOP_SAVE_NONVOL
                case 5u: return 2u;                     // UWOP_SAVE_NONVOL_FAR
                case 7u: return 2u;                     // UWOP_SPARE_CODE
                case 8u: return 1u;                     // UWOP_SAVE_XMM128
                case 9u: return 2u;                     // UWOP_SAVE_XMM128_FAR
                default: return 0u;
                }
            };

            const std::uint8_t extra = slot_count_minus_one();
            if (off_in_func < code_off) {
                i = static_cast<std::uint8_t>(i + extra);
                continue;
            }

            switch (op) {
            case 0u: // UWOP_PUSH_NONVOL
                ctx.gpr[info] = *reinterpret_cast<const std::uint64_t*>(ctx.gpr[4]);
                ctx.gpr[4] += 8u;
                break;
            case 1u: { // UWOP_ALLOC_LARGE
                std::uint64_t alloc_sz = 0u;
                if (info == 0u) {
                    alloc_sz = static_cast<std::uint64_t>(codes[i + 1u]) * 8u;
                } else {
                    alloc_sz = static_cast<std::uint64_t>(codes[i + 1u]) |
                               (static_cast<std::uint64_t>(codes[i + 2u]) << 16u);
                }
                ctx.gpr[4] += alloc_sz;
                break;
            }
            case 2u: // UWOP_ALLOC_SMALL
                ctx.gpr[4] += static_cast<std::uint64_t>(info) * 8u + 8u;
                break;
            case 3u: // UWOP_SET_FPREG
                if (frame_reg != 0u) {
                    ctx.gpr[4] = ctx.gpr[frame_reg] - static_cast<std::uint64_t>(frame_off) * 16u;
                }
                break;
            case 4u: { // UWOP_SAVE_NONVOL
                const std::uint64_t off = static_cast<std::uint64_t>(codes[i + 1u]) * 8u;
                ctx.gpr[info] = *reinterpret_cast<const std::uint64_t*>(ctx.gpr[4] + off);
                break;
            }
            case 5u: { // UWOP_SAVE_NONVOL_FAR
                const std::uint64_t off = static_cast<std::uint64_t>(codes[i + 1u]) |
                                          (static_cast<std::uint64_t>(codes[i + 2u]) << 16u);
                ctx.gpr[info] = *reinterpret_cast<const std::uint64_t*>(ctx.gpr[4] + off);
                break;
            }
            case 8u: { // UWOP_SAVE_XMM128
                const std::uint64_t off = static_cast<std::uint64_t>(codes[i + 1u]) * 16u;
                keel::mem_copy(ctx.xmm[info], reinterpret_cast<const void*>(ctx.gpr[4] + off), 16u);
                break;
            }
            case 9u: { // UWOP_SAVE_XMM128_FAR
                const std::uint64_t off = static_cast<std::uint64_t>(codes[i + 1u]) |
                                          (static_cast<std::uint64_t>(codes[i + 2u]) << 16u);
                keel::mem_copy(ctx.xmm[info], reinterpret_cast<const void*>(ctx.gpr[4] + off), 16u);
                break;
            }
            case 10u: { // UWOP_PUSH_MACHFRAME
                if (info == 1u) ctx.gpr[4] += 8u;
                ctx.rip = *reinterpret_cast<const std::uint64_t*>(ctx.gpr[4]);
                ctx.gpr[4] = *reinterpret_cast<const std::uint64_t*>(ctx.gpr[4] + 24u);
                saw_machframe = true;
                break;
            }
            default:
                break;
            }
            i = static_cast<std::uint8_t>(i + extra);
        }

        if ((flags & 0x04u) != 0u) {
            const std::size_t aligned_codes = (static_cast<std::size_t>(count_codes) + 1u) & ~std::size_t{1u};
            const std::uint8_t* after_codes = ui + 4u + aligned_codes * 2u;
            rf = reinterpret_cast<const PeRuntimeFunction*>(after_codes);
            cur_rva = rf->end_rva; // All prolog instructions in parent chunk already executed.
            continue;
        }
        break;
    }

    if (!saw_machframe) {
        ctx.rip = *reinterpret_cast<const std::uint64_t*>(ctx.gpr[4]);
        ctx.gpr[4] += 8u;
    }
    return ctx.rip != 0u;
}

extern "C" [[noreturn]] void cmdeck_x64_resume_landing_pad(const X64UnwindContext* ctx,
                                                           void* exc_unwind,
                                                           std::intptr_t selector,
                                                           std::uintptr_t landing_pad) noexcept;

extern "C" [[noreturn]] void cmdeck_x64_unwind_from_here(CxaExceptionHeader* hdr);

extern "C" [[noreturn]] void cmdeck_x64_unwind_loop(X64UnwindContext* ctx,
                                                    CxaExceptionHeader* hdr) noexcept {
    const PePdataView pdata = locate_pe_pdata();
    if (!pdata.entries || pdata.count == 0u || !hdr) {
        cmdeck::console_write("[CMDECK-CXX] FATAL: missing .pdata or null EH header\n");
        cmdeck::halt_forever();
    }

    // `ctx` begins at the call to `cmdeck_x64_unwind_from_here` inside `__cxa_throw` / `__cxa_rethrow` / `_Unwind_Resume`.
    // Step out of that throw/resume frame first, then inspect each caller frame in turn.
    for (unsigned int depth = 0u; depth < 4096u; ++depth) {
        if (!step_x64_frame(pdata, *ctx)) {
            break;
        }
        const std::uint64_t call_ip = ctx->rip - 1u;
        const LsdaDecision dec = inspect_x64_frame_lsda(pdata, call_ip, hdr);
        if (dec.kind == LsdaDecisionKind::Terminate) {
            cmdeck::console_write("[CMDECK-CXX] FATAL: noexcept/negative type_filter violation during unwind\n");
            cmdeck::halt_forever();
        }
        if (dec.kind == LsdaDecisionKind::CatchHandler) {
            hdr->adjustedPtr = dec.adjusted_ptr;
            hdr->handlerSwitchValue = static_cast<int>(dec.selector);
            cmdeck_x64_resume_landing_pad(ctx, &hdr->unwindHeader, dec.selector, dec.landing_pad);
        }
        if (dec.kind == LsdaDecisionKind::RunCleanup) {
            cmdeck_x64_resume_landing_pad(ctx, &hdr->unwindHeader, 0, dec.landing_pad);
        }
    }

    // Uncaught exception reached thread root.
    cmdeck::console_write("[CMDECK-CXX] FATAL: uncaught C++ exception reached root\n");
    if (hdr->exceptionType && hdr->exceptionType->name()) {
        cmdeck::console_write("  type: ");
        cmdeck::console_write(hdr->exceptionType->name());
        cmdeck::console_write("\n");
    }
    cmdeck::halt_forever();
}

asm(
    ".text\n"
    ".globl cmdeck_x64_resume_landing_pad\n"
    ".p2align 4, 0x90\n"
    "cmdeck_x64_resume_landing_pad:\n"
    "movups 0xF0(%rcx),  %xmm6\n"
    "movups 0x100(%rcx), %xmm7\n"
    "movups 0x110(%rcx), %xmm8\n"
    "movups 0x120(%rcx), %xmm9\n"
    "movups 0x130(%rcx), %xmm10\n"
    "movups 0x140(%rcx), %xmm11\n"
    "movups 0x150(%rcx), %xmm12\n"
    "movups 0x160(%rcx), %xmm13\n"
    "movups 0x170(%rcx), %xmm14\n"
    "movups 0x180(%rcx), %xmm15\n"
    "movq   0x18(%rcx),  %rbx\n"
    "movq   0x28(%rcx),  %rbp\n"
    "movq   0x30(%rcx),  %rsi\n"
    "movq   0x38(%rcx),  %rdi\n"
    "movq   0x60(%rcx),  %r12\n"
    "movq   0x68(%rcx),  %r13\n"
    "movq   0x70(%rcx),  %r14\n"
    "movq   0x78(%rcx),  %r15\n"
    "movq   0x20(%rcx),  %rsp\n"
    "movq   %rdx,        %rax\n"
    "movq   %r8,         %rdx\n"
    "jmpq   *%r9\n"

    ".globl cmdeck_x64_unwind_from_here\n"
    ".p2align 4, 0x90\n"
    "cmdeck_x64_unwind_from_here:\n"
    ".seh_proc cmdeck_x64_unwind_from_here\n"
    "subq   $0x1B8, %rsp\n"
    ".seh_stackalloc 0x1B8\n"
    ".seh_endprologue\n"
    "movq   %rbx,        0x20+0x18(%rsp)\n"
    "leaq   0x1C0(%rsp), %rax\n"
    "movq   %rax,        0x20+0x20(%rsp)\n"
    "movq   %rbp,        0x20+0x28(%rsp)\n"
    "movq   %rsi,        0x20+0x30(%rsp)\n"
    "movq   %rdi,        0x20+0x38(%rsp)\n"
    "movq   %r12,        0x20+0x60(%rsp)\n"
    "movq   %r13,        0x20+0x68(%rsp)\n"
    "movq   %r14,        0x20+0x70(%rsp)\n"
    "movq   %r15,        0x20+0x78(%rsp)\n"
    "movq   0x1B8(%rsp), %rax\n"
    "movq   %rax,        0x20+0x80(%rsp)\n"
    "movups %xmm6,       0x20+0xF0(%rsp)\n"
    "movups %xmm7,       0x20+0x100(%rsp)\n"
    "movups %xmm8,       0x20+0x110(%rsp)\n"
    "movups %xmm9,       0x20+0x120(%rsp)\n"
    "movups %xmm10,      0x20+0x130(%rsp)\n"
    "movups %xmm11,      0x20+0x140(%rsp)\n"
    "movups %xmm12,      0x20+0x150(%rsp)\n"
    "movups %xmm13,      0x20+0x160(%rsp)\n"
    "movups %xmm14,      0x20+0x170(%rsp)\n"
    "movups %xmm15,      0x20+0x180(%rsp)\n"
    "movq   %rcx,        %rdx\n"
    "leaq   0x20(%rsp),  %rcx\n"
    "callq  cmdeck_x64_unwind_loop\n"
    "ud2\n"
    ".seh_endproc\n"
);

} // namespace

#endif // defined(__x86_64__)

// ============================================================================
// 5. Public Itanium C++ Exception ABI Entry Points (`extern "C"`)
// ============================================================================

extern "C" {

void* __cxa_allocate_exception(std::size_t thrown_size) noexcept {
    const std::size_t total = sizeof(CxaExceptionHeader) + ((thrown_size + 15u) & ~std::size_t{15u});
    void* mem = nullptr;
    bool emergency = false;
    if (keel::Allocator* a = keel::system_allocator()) {
        mem = a->try_alloc_bytes(total, alignof(CxaExceptionHeader));
    }
    if (!mem) {
        if (!t_emergency_in_use && total <= kEmergencyBufBytes) {
            t_emergency_in_use = true;
            mem = t_emergency_buf;
            emergency = true;
        } else {
            cmdeck::halt_forever();
        }
    }
    keel::mem_zero(mem, total);
    auto* hdr = static_cast<CxaExceptionHeader*>(mem);
    hdr->allocBytes = total;
    hdr->fromEmergency = emergency;
    hdr->unwindHeader.exception_class = kClangCxxExceptionClass;
    return object_from_header(hdr);
}

void __cxa_free_exception(void* thrown_obj) noexcept {
    if (!thrown_obj) return;
    CxaExceptionHeader* hdr = header_from_thrown_object(thrown_obj);
    if (hdr->fromEmergency) {
        t_emergency_in_use = false;
        return;
    }
    if (keel::Allocator* a = keel::system_allocator()) {
        a->free_bytes(hdr, hdr->allocBytes, alignof(CxaExceptionHeader));
    }
}

__attribute__((noinline, noreturn)) void __cxa_throw(void* thrown_obj,
                                                     void* tinfo,
                                                     void (*dest)(void*)) {
    if (!thrown_obj) cmdeck::halt_forever();
    CxaExceptionHeader* hdr = header_from_thrown_object(thrown_obj);
    hdr->exceptionType = static_cast<const std::type_info*>(tinfo);
    hdr->exceptionDestructor = dest;
    hdr->handlerCount = 0;
    hdr->adjustedPtr = thrown_obj;
#if defined(__x86_64__)
    cmdeck_x64_unwind_from_here(hdr);
#else
    cmdeck::halt_forever();
#endif
}

__attribute__((noinline, noreturn)) void __cxa_rethrow() {
    CxaExceptionHeader* hdr = t_caught_head;
    if (!hdr) cmdeck::halt_forever();
    if (hdr->handlerCount > 0) {
        hdr->handlerCount = -hdr->handlerCount;
    }
#if defined(__x86_64__)
    cmdeck_x64_unwind_from_here(hdr);
#else
    cmdeck::halt_forever();
#endif
}

__attribute__((noinline, noreturn)) void _Unwind_Resume(void* unwind_arg) {
    if (!unwind_arg) cmdeck::halt_forever();
    CxaExceptionHeader* hdr = header_from_unwind(unwind_arg);
#if defined(__x86_64__)
    cmdeck_x64_unwind_from_here(hdr);
#else
    keel::discard(hdr);
    cmdeck::halt_forever();
#endif
}

void* __cxa_get_exception_ptr(void* unwind_arg) noexcept {
    if (!unwind_arg) return nullptr;
    return header_from_unwind(unwind_arg)->adjustedPtr;
}

void* __cxa_begin_catch(void* unwind_arg) noexcept {
    if (!unwind_arg) return nullptr;
    CxaExceptionHeader* hdr = header_from_unwind(unwind_arg);
    if (hdr->handlerCount < 0) {
        hdr->handlerCount = -hdr->handlerCount + 1;
    } else {
        if (hdr->handlerCount == 0) {
            hdr->nextCaught = t_caught_head;
            t_caught_head = hdr;
        }
        hdr->handlerCount += 1;
    }
    return hdr->adjustedPtr;
}

void __cxa_end_catch() {
    CxaExceptionHeader* hdr = t_caught_head;
    if (!hdr) return;
    if (hdr->handlerCount < 0) {
        // Exception is currently being rethrown out of this catch block: pop when outer count hits 0, do NOT destroy.
        hdr->handlerCount += 1;
        if (hdr->handlerCount == 0) {
            t_caught_head = hdr->nextCaught;
            hdr->nextCaught = nullptr;
        }
        return;
    }
    hdr->handlerCount -= 1;
    if (hdr->handlerCount == 0) {
        t_caught_head = hdr->nextCaught;
        hdr->nextCaught = nullptr;
        void* obj = object_from_header(hdr);
        if (hdr->exceptionDestructor) {
            hdr->exceptionDestructor(obj);
        }
        __cxa_free_exception(obj);
    }
}

void __cxa_call_unexpected(void*) {
    cmdeck::halt_forever();
}

[[noreturn]] void __cxa_bad_cast() {
    throw keel::Exception("std::bad_cast");
}

[[noreturn]] void __cxa_bad_typeid() {
    throw keel::Exception("std::bad_typeid");
}

int __gxx_personality_seh0(...) noexcept {
    // Marker address matched in UNWIND_INFO by `inspect_x64_frame_lsda`.
    return 0;
}

int __gxx_personality_v0(...) noexcept {
    return 0;
}

} // extern "C"
