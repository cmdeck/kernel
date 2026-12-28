#include "cmdeck/kernel/console_log.h"

#include "cmdeck/kernel/spinlock.h"
#include "keel/memory.h"

namespace cmdeck {
using namespace keel;

namespace {

IrqSpinLock g_log_lock{};
char g_log_ring[kConsoleLogCapacity]{};
u64 g_log_write_seq = 0u;

} // namespace

void console_log_append(StringRef text) noexcept {
    if (text.empty()) return;
    IrqSpinLockGuard guard(g_log_lock);
    const usize n = text.size();
    for (usize i = 0u; i < n; ++i) {
        g_log_ring[g_log_write_seq % kConsoleLogCapacity] = text[i];
        ++g_log_write_seq;
    }
}

usize console_log_read_since(
    u64 since_seq,
    MutArrayRef<char> out_buf,
    u64& out_start_seq,
    u64& out_next_seq
) noexcept {
    IrqSpinLockGuard guard(g_log_lock);
    const u64 head = g_log_write_seq;
    const u64 tail = (head > kConsoleLogCapacity) ? (head - kConsoleLogCapacity) : 0u;
    const u64 start = (since_seq < tail) ? tail : ((since_seq > head) ? head : since_seq);
    out_start_seq = start;

    const u64 avail = head - start;
    const usize cap = out_buf.size();
    const usize to_copy = (avail < as<u64>(cap)) ? as<usize>(avail) : cap;
    for (usize i = 0u; i < to_copy; ++i) {
        out_buf[i] = g_log_ring[(start + as<u64>(i)) % kConsoleLogCapacity];
    }
    out_next_seq = start + as<u64>(to_copy);
    return to_copy;
}

u64 console_log_write_seq() noexcept {
    IrqSpinLockGuard guard(g_log_lock);
    return g_log_write_seq;
}

void console_log_clear() noexcept {
    IrqSpinLockGuard guard(g_log_lock);
    g_log_write_seq = 0u;
    mem_set(g_log_ring, 0, sizeof(g_log_ring));
}

} // namespace cmdeck
