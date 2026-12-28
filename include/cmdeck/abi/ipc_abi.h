#pragma once

#include "cmdeck/abi/prelude.h"
#include "keel/core.h"

namespace cmdeck {

inline constexpr u32 kCmdeckIpcMagic = 0x434D444Bu; // 'CMDK'
inline constexpr u16 kCmdeckIpcVersion = 1u;

enum class CmdeckIpcMsgKind : u16 {
    Ping          = 1u,
    Pong          = 2u,
    WindowCreate  = 10u,
    WindowDestroy = 11u,
    WindowPresent = 12u,
    WindowResize  = 13u,
    WindowEvent   = 14u,
    WindowClose   = 15u,
};

struct CmdeckIpcMsgHeader {
    u32 magic = kCmdeckIpcMagic;
    u16 version = kCmdeckIpcVersion;
    u16 kind = 0u;
    u32 seq = 0u;
    u32 payload_bytes = 0u;
};
static_assert(sizeof(CmdeckIpcMsgHeader) == 16u);

struct CmdeckShmSurfaceDesc {
    u32 width = 0u;
    u32 height = 0u;
    u32 stride_bytes = 0u;
    u32 pixel_format = 0u; // 0 = BGRA8888, 1 = RGBA8888
    u64 byte_size = 0u;
    char shm_name[32]{};
};

struct CmdeckWindowEvent {
    enum class Kind : u16 {
        None       = 0u,
        KeyDown    = 1u,
        KeyUp      = 2u,
        PointerMove = 3u,
        PointerDown = 4u,
        PointerUp  = 5u,
        Wheel      = 6u,
        Resize     = 7u,
        Close      = 8u,
    };

    u16 kind = 0u;
    u16 mods = 0u;
    u32 code = 0u;
    i32 x = 0;
    i32 y = 0;
    i32 dx = 0;
    i32 dy = 0;
};

} // namespace cmdeck
