#pragma once
#include "cmdeck/abi/prelude.h"

#include "keel/core.h"
#include "keel/ref.h"

namespace cmdeck {

struct Ps2KeyEvent {
    u8 scancode = 0u;
    bool extended = false;
    bool pressed = false;
    char ascii = '\0';
};

struct Ps2MouseEvent {
    u8 buttons = 0u; // bit0=left, bit1=right, bit2=middle, bit3=btn4, bit4=btn5
    i16 dx = 0;
    i16 dy = 0;      // screen-space (+down)
    i8 wheel = 0;    // +scroll up / -scroll down (IntelliMouse Z-axis)
};

struct UsbKeyEvent {
    u8 usage = 0u;
    u8 modifiers = 0u;
    bool pressed = false;
    char ascii = '\0';
};

struct UsbPointerEvent {
    u8 buttons = 0u;
    i16 dx = 0;
    i16 dy = 0;
    i8 wheel = 0;
    i8 wheel_x = 0;
    i16 pinch_delta_permille = 0;
    u16 abs_x = 0u;
    u16 abs_y = 0u;
    bool is_absolute = false;
};

// Abstract input providers implemented in cmdeck/drivers and registered with DeviceManager.
class KeyboardSource {
public:
    virtual ~KeyboardSource() noexcept = default;
    [[nodiscard]] virtual bool poll_ps2_key(Ps2KeyEvent& out) noexcept {
        keel::discard(out);
        return false;
    }
    [[nodiscard]] virtual usize poll_usb_keys(MutArrayRef<UsbKeyEvent> out) noexcept {
        keel::discard(out);
        return 0u;
    }
};

class PointerSource {
public:
    virtual ~PointerSource() noexcept = default;
    [[nodiscard]] virtual usize poll_pointers(MutArrayRef<UsbPointerEvent> out) noexcept {
        keel::discard(out);
        return 0u;
    }
};

} // namespace cmdeck
