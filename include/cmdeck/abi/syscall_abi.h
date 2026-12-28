#pragma once

#include "cmdeck/abi/prelude.h"
#include "keel/core.h"
#include "keel/error.h"

namespace cmdeck {

enum class SyscallId : u32 {
    Exit                = 0u,
    GetPid              = 1u,
    MonotonicNs         = 2u,
    SleepNs             = 3u,
    HandleClose         = 4u,
    IoRead              = 5u,
    IoWrite             = 6u,
    FsOpen              = 7u,
    FsRemove            = 8u,
    VmAlloc             = 9u,
    VmFree              = 10u,
    ShmCreateOrOpen     = 11u,
    ShmMap              = 12u,
    ShmUnmap            = 13u,
    ChannelCreateOrOpen = 14u,
    ChannelSend         = 15u,
    ChannelRecv         = 16u,
    TcpConnect          = 17u,
    ProcSpawn           = 18u,
    ProcWait            = 19u,
    RandomBytes         = 20u,
    FsStat              = 21u,
    FsReadDir           = 22u,
    FsMkdir             = 23u,
    FsRename            = 24u,
    Poll                = 25u,
};

inline constexpr u32 kSysOpenRead   = 1u << 0;
inline constexpr u32 kSysOpenWrite  = 1u << 1;
inline constexpr u32 kSysOpenCreate = 1u << 2;
inline constexpr u32 kSysOpenTrunc  = 1u << 3;
inline constexpr u32 kSysOpenAppend = 1u << 4;

inline constexpr u32 kSysProtRead   = 1u << 0;
inline constexpr u32 kSysProtWrite  = 1u << 1;
inline constexpr u32 kSysProtExec   = 1u << 2;

inline constexpr i32 kUserFaultExitCode  = -11;
inline constexpr i32 kUserKilledExitCode = -9;

inline constexpr u64 kSysHandleStdin  = 0u;
inline constexpr u64 kSysHandleStdout = 1u;
inline constexpr u64 kSysHandleStderr = 2u;

[[nodiscard]] constexpr i64 sys_err_code(ErrorCode code) noexcept {
    const i64 raw = as<i64>(to_underlying(code));
    return (raw == 0) ? -1 : -raw;
}

} // namespace cmdeck
