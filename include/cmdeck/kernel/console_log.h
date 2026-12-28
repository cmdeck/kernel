#pragma once
#include "cmdeck/abi/prelude.h"

#include "keel/core.h"
#include "keel/ref.h"

namespace cmdeck {

constexpr usize kConsoleLogCapacity = 65536u;

/// Appends raw console text into the lock-protected 64 KiB kernel ring buffer.
void console_log_append(StringRef text) noexcept;

/// Reads bytes written since `since_seq` (byte offset). If older bytes were overwritten,
/// `out_start_seq` is clamped to the oldest retained byte. Returns bytes copied.
usize console_log_read_since(
    u64 since_seq,
    MutArrayRef<char> out_buf,
    u64& out_start_seq,
    u64& out_next_seq
) noexcept;

/// Current monotonic total byte count appended to the console ring buffer.
[[nodiscard]] u64 console_log_write_seq() noexcept;

/// Clears the console ring buffer and resets sequence counters (intended for tests).
void console_log_clear() noexcept;

} // namespace cmdeck
