#pragma once
#include "cmdeck/abi/prelude.h"

#include "keel/core.h"
#include "keel/error.h"

namespace cmdeck {

struct LaptopTelemetrySnapshot {
    i32 cpu_temp_c = -1;
    u32 cpu_freq_mhz = 0u;
    i32 battery_percent = -1;
    bool ac_online = true;
    bool battery_present = false;
    u8 backlight_percent = 100u;
};

/// Encodes ACPI PM1x_CNT value for entering S5 Soft-Off (`SLP_TYP << 10 | SLP_EN`).
[[nodiscard]] constexpr u16 encode_acpi_pm1_s5_control(u8 slp_typ) noexcept {
    return as<u16>((as<u16>(slp_typ & 0x7u) << 10u) | (u16{1} << 13u));
}

/// Samples CPU temperature (Intel DTS MSR / AMD Zen SMN), base frequency, and ACPI EC power state.
[[nodiscard]] LaptopTelemetrySnapshot sample_laptop_telemetry(u8 current_backlight_pct = 100u) noexcept;

/// Requests clean ACPI S5 power-off (with hypervisor fallback), halting if power-off does not return.
void system_power_off() noexcept;

/// Requests clean system reboot (`FADT RESET_REG` -> PCI `0xCF9` -> `i8042 0xFE`).
void system_reboot() noexcept;

struct BootNextStatus {
    bool supported = false;
    bool has_boot_current = false;
    u16 boot_current = 0u;
    bool has_boot_next = false;
    u16 boot_next = 0u;
    u64 last_efi_status = 0u;
};

/// Queries UEFI `BootCurrent` / `BootNext` state without modifying NVRAM.
[[nodiscard]] BootNextStatus query_boot_next_status() noexcept;

/// Sets UEFI `BootNext = BootCurrent` on-demand (single reboot, never touches `BootOrder`).
[[nodiscard]] Error arm_boot_next_self(u64* out_efi_status = nullptr) noexcept;

/// Deletes UEFI `BootNext` if currently set.
[[nodiscard]] Error clear_boot_next(u64* out_efi_status = nullptr) noexcept;

/// Arms `BootNext = BootCurrent` and performs warm reboot back into `cmdeck`.
void system_reboot_to_self() noexcept;

/// Clears `BootNext` (only if set) and reboots into the default firmware OS (e.g. Windows).
void system_reboot_to_host() noexcept;

} // namespace cmdeck
