#include "comdat_throw_helper.hpp"

namespace cmdeck::eh_test {

// Instantiates `comdat_throw_with_raii<DerivedErr>` in the first object file on the link line
// so `lld-link` deduplicates the second TU's COMDAT copy against this one.
void trigger_comdat_from_other_tu(keel::i32 code, keel::i32* dtorCount) {
    RaiiCounter outerGuard(dtorCount);
    comdat_throw_with_raii<DerivedErr>(code, dtorCount);
}

} // namespace cmdeck::eh_test
