#include "cmdeck/kernel/driver_registry.h"

namespace cmdeck {
using namespace keel;

DriverRegistry& global_driver_registry() noexcept {
    static DriverRegistry g_registry{};
    return g_registry;
}

} // namespace cmdeck
