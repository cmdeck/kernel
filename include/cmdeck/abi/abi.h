#pragma once

#include "cmdeck/abi/prelude.h"
#include "keel/core.h"

// On freestanding x86_64, UEFI PE/COFF (BOOTX64.EFI) uses ms_abi while ELF64
// *.kmod / *.app / FFI modules use System V AMD64 ABI. Every function or
// function pointer crossing a binary module boundary MUST carry CMDECK_ABI.
#if defined(KEEL_FREESTANDING) && defined(__x86_64__) && (defined(__clang__) || defined(__GNUC__))
#define CMDECK_ABI __attribute__((sysv_abi))
#else
#define CMDECK_ABI
#endif

namespace cmdeck {

inline constexpr u32 kCmdeckAbiVersion = 1u;

} // namespace cmdeck
