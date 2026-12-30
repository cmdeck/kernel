#pragma once

#include "keel/core.h"

namespace cmdeck::eh_test {

struct BaseErr {
    keel::i32 code = 0;
    explicit BaseErr(keel::i32 c) noexcept : code(c) {}
    virtual ~BaseErr() noexcept = default;
    [[nodiscard]] virtual keel::i32 tag() const noexcept { return 1; }
};

struct DerivedErr : BaseErr {
    explicit DerivedErr(keel::i32 c) noexcept : BaseErr(c) {}
    [[nodiscard]] keel::i32 tag() const noexcept override { return 2; }
};

struct RaiiCounter {
    keel::i32* countPtr = nullptr;
    explicit RaiiCounter(keel::i32* p) noexcept : countPtr(p) {}
    ~RaiiCounter() noexcept {
        if (countPtr != nullptr) {
            *countPtr += 1;
        }
    }
};

// Inline template COMDAT function instantiated across multiple translation units to verify
// that `lld-link /lldmingw` preserves `.pdata$<symbol>` unwind info after COMDAT deduplication.
template <typename ErrT>
[[gnu::noinline]] inline void comdat_throw_with_raii(keel::i32 code, keel::i32* dtorCount) {
    RaiiCounter guard(dtorCount);
    if (code != 0) {
        throw ErrT(code);
    }
}

void trigger_comdat_from_other_tu(keel::i32 code, keel::i32* dtorCount);

} // namespace cmdeck::eh_test
