# cmdeck/kernel

Ring-0 freestanding C++20 microkernel for the **cmdeck** minimal bare-metal OS (`*.drv`, `*.app`, `*.nk`), supporting `x86_64` (UEFI), `aarch64`, `riscv64`, and `loongarch64`.

## SAST Tools

[![PVS-Studio](https://img.shields.io/badge/PVS--Studio-SAST%20Verified-01a8e5?style=for-the-badge)](https://pvs-studio.com/pvs-studio/?utm_source=website&utm_medium=github&utm_campaign=open_source)

[PVS-Studio](https://pvs-studio.com/pvs-studio/?utm_source=website&utm_medium=github&utm_campaign=open_source) - static code analyzer for Enterprise (C, C++, C#, Go, and Java) and Web (JS and TS) development.

## Highlights

- **Stable Binary Boundary (`CMDECK_ABI`)**: Clean ABI separation between kernel, loadable drivers, Ring-3 apps, and future FFI (`include/cmdeck/abi/abi.h` & `driver_abi.h`), enforcing `sysv_abi` across freestanding `x86_64` UEFI PE/COFF and ELF64 `*.drv` driver modules.
- **Two-Phase `DeviceManager` & `DriverRegistry`**: Zero vendor drivers inside the kernel; hardware probes run in priority phases (`0..49` before VFS mount, `50..0xFFFF` after `/data` mount for firmware-backed GPUs and audio).
- **Signed `*.drv` ELF64 Driver Loader**: Fail-closed `DRVSIG01` Ed25519 signature verification, strict per-page W^X + `PT_GNU_RELRO`, and guard pages around mapped driver images.
- **Ring-3 `*.app` Process Loader & IPC**: Isolated user-space ELF64 PIE execution with syscall dispatch and IPC message headers.
- **VFS & Internal SSD Write-Protection**: `FAT32` ESP (`/boot`) + `exFAT` (`/data`) over GPT/MBR with `WriteProtectedBlockDevice` guarding fixed internal disks (`NVMe`, `VMD-NVMe`, `AHCI`) against accidental writes.
- **Zero-Dependency `NetStack` & `FramebufferConsole`**: Built-in Ethernet/ARP/IPv4/ICMP/UDP/DHCP/DNS/TCP stack with background worker thread, plus Write-Combining-safe `TTY1` text console with embedded `KeelMono` TTF glyphs.

## License

BSD Zero Clause License (`0BSD`). See [LICENSE](LICENSE) for details.
