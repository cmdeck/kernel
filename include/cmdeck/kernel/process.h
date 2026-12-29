#pragma once
#include "cmdeck/abi/prelude.h"

#include "keel/array.h"
#include "cmdeck/kernel/page_alloc.h"
#include "keel/core.h"
#include "keel/error.h"
#include "keel/optional.h"
#include "keel/ref.h"
#include "keel/result.h"
#include "keel/string.h"

namespace cmdeck {

struct UserProcessSpawnOptions {
    StringRef cwd{};
    ByteRef stdin_data{};
    bool capture_stdout = true;
    bool capture_stderr = true;
    bool merge_stderr = false;
    usize max_output_bytes = 64u * 1024u * 1024u;
};

struct UserProcessOutput {
    i32 exit_code = -1;
    String stdout_text{};
    String stderr_text{};
};

struct UserProcessInfo {
    u64 pid = 0u;
    FixedString<64> name{};
    FixedString<128> cwd{};
    bool exited = false;
    bool kill_requested = false;
    i32 exit_code = -1;
    u64 start_ns = 0u;
    u64 end_ns = 0u;
    usize mapped_pages = 0u;
    usize stdout_bytes = 0u;
    usize stderr_bytes = 0u;
};

#if defined(KEEL_FREESTANDING)
void process_subsystem_init(PageBitmapAllocator& pages) noexcept;

// Spawns an isolated EL0/Ring3 user process from an ELF64 PIE binary in memory or VFS path.
[[nodiscard]] Result<void*> process_spawn_elf(ByteRef elf_bytes,
                                              ArrayRef<StringRef> argv,
                                              const UserProcessSpawnOptions& opts = {}) noexcept;
[[nodiscard]] Result<void*> process_spawn_file(StringRef path,
                                               ArrayRef<StringRef> argv,
                                               const UserProcessSpawnOptions& opts = {}) noexcept;

[[nodiscard]] u64 process_handle_pid(const void* proc_handle) noexcept;
[[nodiscard]] Result<Optional<i32>> process_try_wait(void* proc_handle) noexcept;
[[nodiscard]] Result<i32> process_wait_for_ms(void* proc_handle, u64 timeout_ms) noexcept;
[[nodiscard]] Error process_kill_handle(void* proc_handle) noexcept;
[[nodiscard]] Error process_kill_pid(u64 pid) noexcept;
[[nodiscard]] usize process_registered_count() noexcept;
[[nodiscard]] usize process_list_all(MutArrayRef<UserProcessInfo> out) noexcept;
void process_list_all(Array<UserProcessInfo>& out);
[[nodiscard]] Result<UserProcessOutput> process_collect_output(void* proc_handle, Allocator* alloc = nullptr);
void process_close_handle(void* proc_handle) noexcept;
[[nodiscard]] usize process_active_count() noexcept;

// Internal Ring-0 syscall dispatch and user-memory helpers (not exposed in cmdeck/abi/).
[[nodiscard]] i64 kernel_dispatch_syscall(u64 num,
                                          u64 a0,
                                          u64 a1,
                                          u64 a2,
                                          u64 a3,
                                          u64 a4,
                                          u64 a5) noexcept;
void user_process_check_pending_kill_on_return() noexcept;
[[noreturn]] void user_process_terminate_from_trap(i32 exit_code, u64 fault_pc, u64 fault_addr) noexcept;

extern "C" [[noreturn]] void arch_enter_usermode(u64 entry_pc, u64 user_sp, u64 argc, u64 argv_va) noexcept;
[[nodiscard]] Error copy_from_user(void* kernel_dst, u64 user_src_va, usize len) noexcept;
[[nodiscard]] Error copy_to_user(u64 user_dst_va, const void* kernel_src, usize len) noexcept;
#endif

} // namespace cmdeck
