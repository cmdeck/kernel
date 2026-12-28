#pragma once
#include "cmdeck/abi/prelude.h"
#include "cmdeck/abi/driver_abi.h"
#include "keel/ref.h"
#include "keel/static_array.h"
#include "keel/string.h"

namespace cmdeck {

class DriverRegistry {
public:
    static constexpr usize kMaxDrivers = 64u;

    DriverRegistry() noexcept = default;

    [[nodiscard]] Error register_driver(const CmdeckDriverDescriptor& desc) noexcept {
        if (desc.abi_version != kCmdeckDriverAbiVersion || !desc.name || !desc.probe) {
            return Error{ErrorCode::InvalidArgument, 0};
        }
        for (usize i = 0u; i < m_count; ++i) {
            if (m_drivers[i] == &desc) {
                return Error::ok();
            }
        }
        if (m_count >= kMaxDrivers) {
            return Error{ErrorCode::Overflow, 0};
        }
        m_drivers[m_count++] = &desc;
        // Stable insertion sort by ascending priority.
        for (usize i = m_count - 1u; i > 0u; --i) {
            if (m_drivers[i]->priority < m_drivers[i - 1u]->priority) {
                const CmdeckDriverDescriptor* tmp = m_drivers[i];
                m_drivers[i] = m_drivers[i - 1u];
                m_drivers[i - 1u] = tmp;
            } else {
                break;
            }
        }
        return Error::ok();
    }

    void clear() noexcept {
        m_count = 0u;
        m_drivers.fill(nullptr);
    }

    [[nodiscard]] usize count() const noexcept { return m_count; }

    [[nodiscard]] const CmdeckDriverDescriptor* at(usize idx) const noexcept {
        return (idx < m_count) ? m_drivers[idx] : nullptr;
    }

    [[nodiscard]] usize probe_range(const CmdeckKernelApi& api,
                                    u16 min_priority,
                                    u16 max_priority) const noexcept {
        usize ok_count = 0u;
        for (usize i = 0u; i < m_count; ++i) {
            const CmdeckDriverDescriptor* d = m_drivers[i];
            if (!d || !d->probe) continue;
            if (d->priority < min_priority || d->priority > max_priority) continue;
            if (d->probe(&api) == 0) {
                ++ok_count;
            }
        }
        return ok_count;
    }

    [[nodiscard]] usize probe_all(const CmdeckKernelApi& api) const noexcept {
        return probe_range(api, 0u, 0xFFFFu);
    }

    void remove_all(const CmdeckKernelApi& api) const noexcept {
        for (usize i = m_count; i > 0u; --i) {
            const CmdeckDriverDescriptor* d = m_drivers[i - 1u];
            if (d && d->remove) {
                d->remove(&api);
            }
        }
    }

private:
    StaticArray<const CmdeckDriverDescriptor*, kMaxDrivers> m_drivers{};
    usize m_count = 0u;
};

[[nodiscard]] DriverRegistry& global_driver_registry() noexcept;

} // namespace cmdeck
