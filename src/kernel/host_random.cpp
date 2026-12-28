#include "cmdeck/kernel/random.h"
#include "keel/os_random.h"

namespace cmdeck {
using namespace keel;

Error hw_random_bytes(MutByteRef out) noexcept {
    if (out.empty()) return Error::ok();
    return keel::os_random_bytes(out);
}

} // namespace cmdeck
