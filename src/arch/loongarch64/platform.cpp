#include "cmdeck/kernel/arch.h"
#include "cmdeck/kernel/console_log.h"
#include "cmdeck/kernel/board.h"
#include "cmdeck/kernel/cpu.h"
#include "cmdeck/kernel/fdt.h"
#include "cmdeck/kernel/framebuffer.h"
#include "cmdeck/kernel/irq.h"
#include "cmdeck/kernel/driver_loader.h"
#include "cmdeck/kernel/mmu.h"
#include "cmdeck/kernel/page_alloc.h"
#include "cmdeck/kernel/process.h"
#include "cmdeck/drivers/ramfb.h"
#include "cmdeck/kernel/random.h"
#include "cmdeck/kernel/sched.h"
#include "cmdeck/kernel/smp.h"
#include "cmdeck/kernel/spinlock.h"
#include "cmdeck/abi/syscall_abi.h"
#include "cmdeck/kernel/tls.h"
#include "keel/format.h"
#include "keel/number.h"

namespace cmdeck {
using namespace keel;
void freestanding_init_heap(void* base, usize size_bytes) noexcept;
void freestanding_bind_page_allocator(PageBitmapAllocator& pages) noexcept;
Error loongarch64_init_mmu(PageBitmapAllocator& pages, ArrayRef<MemRange> ram_ranges) noexcept;
Error loongarch64_map_mmio_2m_range(u64 phys_addr, u64 size_bytes) noexcept;
bool loongarch64_try_recover_fault_probe(u64 ecode, u64 badv, u64& era) noexcept;
void loongarch64_handle_interrupt(u64 estat) noexcept;
const FdtSummary& loongarch64_fdt_summary() noexcept;
} // namespace cmdeck

extern "C" {
using InitFn = void (*)();
extern keel::u8 __image_start[];
extern keel::u8 __heap_start[];
extern InitFn __init_array_start[];
extern InitFn __init_array_end[];
keel::i32 bare_loongarch64_user_copy(void* dst, const void* src, keel::usize len) noexcept;
keel::i32 bare_kernel_main(cmdeck::PageBitmapAllocator& phys_pages,
                           const cmdeck::FramebufferInfo* fb) noexcept;
}

namespace cmdeck {
using namespace keel;

namespace {

constexpr u64 kDefaultNs16550Phys = 0x1FE001E0ULL;
constexpr u64 kDefaultGedPoweroffPhys = 0x100E001CULL;
constexpr u64 kDefaultTimerFreqHz = 100000000ULL;

constinit u64 g_uart_phys = kDefaultNs16550Phys;
constinit u64 g_ged_phys = kDefaultGedPoweroffPhys;
constinit u64 g_timer_freq_hz = kDefaultTimerFreqHz;

constexpr usize kBootHeapBytes = 8u * 1024u * 1024u;
constexpr usize kBootBitmapWords = 65536u; // 512 KiB .bss -> manages up to 16 GiB of 4 KiB pages

alignas(64) u64 g_boot_bitmap[kBootBitmapWords]{};
constinit PageBitmapAllocator g_boot_pages{};
constinit FdtSummary g_fdt_summary{};
constinit DmaBuffer g_ramfb_dma{};
constinit FramebufferInfo g_fb_info{};
constinit IrqSpinLock g_rng_lock{};
constinit u64 g_rng_state[4]{};
constinit bool g_rng_seeded = false;

struct LoongArch64TrapFrame {
    u64 regs[31]; // $r1($ra)..$r31($s8) at indices 0..30 (offsets 0..240)
    u64 prmd;     // 248
    u64 era;      // 256
    u64 estat;    // 264
    u64 badv;     // 272
    u64 fcsr;     // 280
    u64 fcc;      // 288
    u64 fregs[32];// 296..544
    u64 pad;      // 552
};
static_assert(sizeof(LoongArch64TrapFrame) == 560u, "LoongArch64TrapFrame layout must match boot.S");

[[nodiscard]] volatile u8* mmio8(u64 phys_addr) noexcept {
    if (mmu_is_active()) {
        return reinterpret_cast<volatile u8*>(as<usize>(kHhdmOffset + phys_addr));
    }
    return reinterpret_cast<volatile u8*>(as<usize>(phys_addr));
}

void uart_put_char(char c) noexcept {
    volatile u8* lsr = mmio8(g_uart_phys + 5u);
    volatile u8* thr = mmio8(g_uart_phys + 0u);
    while ((*lsr & 0x20u) == 0u) {
        cpu_relax();
    }
    *thr = as<u8>(c);
}

void write_hex_u64(u64 val) noexcept {
    char buf[32]{};
    console_write("0x");
    console_write(format_u64_to(val, 16, false, MutStringRef(buf, sizeof(buf))));
}

void run_global_constructors() noexcept {
    for (InitFn* fn = __init_array_start; fn < __init_array_end; ++fn) {
        if (*fn) {
            (*fn)();
        }
    }
}

[[nodiscard]] u64 cpucfg_read(u32 idx) noexcept {
    u64 val = 0u;
    asm volatile("cpucfg %0, %1" : "=r"(val) : "r"(idx));
    return val;
}

[[nodiscard]] u64 probe_timer_freq() noexcept {
    const u64 cc_freq = cpucfg_read(4u) & 0xFFFFFFFFULL;
    const u64 cfg5 = cpucfg_read(5u);
    const u64 cc_mul = cfg5 & 0xFFFFULL;
    const u64 cc_div = (cfg5 >> 16) & 0xFFFFULL;
    if (cc_freq > 0u && cc_mul > 0u && cc_div > 0u) {
        return (cc_freq * cc_mul) / cc_div;
    }
    return kDefaultTimerFreqHz;
}

[[nodiscard]] u64 splitmix64(u64& x) noexcept {
    x += 0x9E3779B97F4A7C15ULL;
    u64 z = x;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

[[nodiscard]] u64 locate_fdt_phys(u64 a0, u64 a2) noexcept {
    // Check if a2 points directly to an FDT blob (big-endian magic 0xD00DFEED).
    if (a2 != 0u && a2 < 0x10000000ULL) {
        const u32 magic_le = *reinterpret_cast<const volatile u32*>(as<usize>(a2));
        if (magic_le == 0xEDFE0DD0u) {
            return a2;
        }
    }
    // Check QEMU EFI boot ABI (a0 == 1, a2 = EFI_SYSTEM_TABLE*).
    if (a0 == 1u && a2 != 0u && a2 < 0x10000000ULL) {
        const u64 nr = *reinterpret_cast<const volatile u64*>(as<usize>(a2 + 104u));
        const u64 ct = *reinterpret_cast<const volatile u64*>(as<usize>(a2 + 112u));
        if (nr <= 32u && ct != 0u && ct < 0x10000000ULL) {
            for (u64 i = 0u; i < nr; ++i) {
                const u64 entry = ct + i * 24u;
                const u64 g0 = *reinterpret_cast<const volatile u64*>(as<usize>(entry + 0u));
                const u64 g1 = *reinterpret_cast<const volatile u64*>(as<usize>(entry + 8u));
                const u64 ptr = *reinterpret_cast<const volatile u64*>(as<usize>(entry + 16u));
                // EFI_DTB_TABLE_GUID = b1b621d5-f19c-41a5-830b-d9152c69aae0
                if (g0 == 0x41A5F19CB1B621D5ULL && g1 == 0xE0AA692C15D90B83ULL && ptr != 0u) {
                    return ptr;
                }
            }
        }
    }
    // QEMU loongarch64 -M virt places FDT at 0x00100000.
    const u32 fallback_magic = *reinterpret_cast<const volatile u32*>(0x00100000ULL);
    if (fallback_magic == 0xEDFE0DD0u) {
        return 0x00100000ULL;
    }
    return 0u;
}

} // namespace

const FdtSummary& loongarch64_fdt_summary() noexcept { return g_fdt_summary; }

StringRef boot_cmdline() noexcept { return g_fdt_summary.bootargs.as_ref(); }

void console_write(StringRef text) noexcept {
    console_log_append(text);
    for (usize i = 0u; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '\n') {
            uart_put_char('\r');
        }
        uart_put_char(c);
    }
}

u64 monotonic_ticks() noexcept {
    u64 val = 0u;
    asm volatile("rdtime.d %0, $zero" : "=r"(val));
    return val;
}

u64 monotonic_freq_hz() noexcept {
    return g_timer_freq_hz;
}

Error hw_random_bytes(MutByteRef out) noexcept {
    if (out.empty()) return Error::ok();
    IrqSpinLockGuard guard(g_rng_lock);
    if (!g_rng_seeded) {
        g_rng_seeded = true;
        if (g_fdt_summary.has_rng_seed) {
            mem_copy(g_rng_state, g_fdt_summary.rng_seed.data(), sizeof(g_rng_state));
        }
        u64 t = monotonic_ticks() ^ 0xA5A55A5A3C3CC3C3ULL;
        for (usize i = 0u; i < 4u; ++i) {
            g_rng_state[i] ^= splitmix64(t);
        }
    }
    usize pos = 0u;
    while (pos < out.size()) {
        u64 mix = g_rng_state[pos & 3u] ^ monotonic_ticks();
        g_rng_state[pos & 3u] = splitmix64(mix);
        const u64 val = g_rng_state[pos & 3u] ^ splitmix64(g_rng_state[(pos + 1u) & 3u]);
        const usize take = ((out.size() - pos) < 8u) ? (out.size() - pos) : 8u;
        mem_copy(out.data() + pos, &val, take);
        pos += take;
    }
    return Error::ok();
}

[[noreturn]] void halt_forever() noexcept {
    for (;;) {
        asm volatile("idle 0");
    }
}

[[noreturn]] void qemu_exit(bool success) noexcept {
    keel::unused(success);
    if (g_ged_phys != 0u) {
        *mmio8(g_ged_phys) = 0x34u; // syscon-poweroff on QEMU loongarch64 -M virt
    }
    halt_forever();
}

Error copy_from_user(void* kernel_dst, u64 user_src_va, usize len) noexcept {
    if (len == 0u) return Error::ok();
    if (!kernel_dst || user_src_va < kUserRegionBase || user_src_va >= kUserSpaceLimit) {
        return Error{ErrorCode::InvalidArgument, 0};
    }
    if (as<u64>(len) > kUserSpaceLimit - user_src_va) {
        return Error{ErrorCode::InvalidArgument, 0};
    }
    const i32 rc = bare_loongarch64_user_copy(kernel_dst,
                                              reinterpret_cast<const void*>(as<usize>(user_src_va)),
                                              len);
    return (rc == 0) ? Error::ok() : Error{ErrorCode::InvalidArgument, 0};
}

Error copy_to_user(u64 user_dst_va, const void* kernel_src, usize len) noexcept {
    if (len == 0u) return Error::ok();
    if (!kernel_src || user_dst_va < kUserRegionBase || user_dst_va >= kUserSpaceLimit) {
        return Error{ErrorCode::InvalidArgument, 0};
    }
    if (as<u64>(len) > kUserSpaceLimit - user_dst_va) {
        return Error{ErrorCode::InvalidArgument, 0};
    }
    const i32 rc = bare_loongarch64_user_copy(reinterpret_cast<void*>(as<usize>(user_dst_va)),
                                              kernel_src,
                                              len);
    return (rc == 0) ? Error::ok() : Error{ErrorCode::InvalidArgument, 0};
}

} // namespace cmdeck

extern "C" void bare_loongarch64_handle_trap(cmdeck::LoongArch64TrapFrame* frame) noexcept {
    if (!frame) {
        cmdeck::qemu_exit(false);
    }
    const bool from_user = (frame->prmd & 3u) != 0u;
    const keel::u64 ecode = (frame->estat >> 16) & 0x3Fu;

    if (ecode == 0u) {
        cmdeck::loongarch64_handle_interrupt(frame->estat);
        // PRMD.PIE (bit 2) holds pre-trap CRMD.IE.
        if ((frame->prmd & 0x4ULL) != 0u || from_user) {
            cmdeck::sched_preempt_from_irq();
        }
        if (from_user) {
            cmdeck::user_process_check_pending_kill_on_return();
        }
        return;
    }

    if (from_user) {
        if (ecode == 0xBu) { // SYS (syscall 0)
            frame->era += 4u;
            // TrapFrame regs[idx] = $r(idx+1): $a0=regs[3], ..., $a5=regs[8], $a7=regs[10]
            cmdeck::local_irq_enable();
            const keel::i64 ret = cmdeck::kernel_dispatch_syscall(
                frame->regs[10],
                frame->regs[3], frame->regs[4], frame->regs[5],
                frame->regs[6], frame->regs[7], frame->regs[8]
            );
            cmdeck::local_irq_disable();
            frame->regs[3] = keel::as<keel::u64>(ret);
            cmdeck::user_process_check_pending_kill_on_return();
            return;
        }
        cmdeck::user_process_terminate_from_trap(
            cmdeck::kUserFaultExitCode, frame->era, frame->badv
        );
    }

    if (cmdeck::loongarch64_try_recover_fault_probe(ecode, frame->badv, frame->era)) {
        return;
    }
    {
        keel::u64 fix_pc = 0u;
        if ((ecode == 1u || ecode == 2u || ecode == 4u || ecode == 5u || ecode == 7u || ecode == 8u) &&
            cmdeck::sched_try_recover_user_copy_fault(fix_pc)) {
            frame->era = fix_pc;
            return;
        }
    }

    char num[32]{};
    cmdeck::console_write("\n[KEEL-BARE] PANIC: LoongArch64 exception ecode=");
    cmdeck::console_write(
        keel::format_u64_to(ecode, 10, false, keel::MutStringRef(num, sizeof(num)))
    );
    cmdeck::console_write(" era=");
    cmdeck::write_hex_u64(frame->era);
    cmdeck::console_write(" badv=");
    cmdeck::write_hex_u64(frame->badv);
    cmdeck::console_write(" cpu=");
    cmdeck::console_write(
        keel::format_u64_to(cmdeck::current_cpu_id(), 10, false, keel::MutStringRef(num, sizeof(num)))
    );
    cmdeck::console_write("\n");
    cmdeck::qemu_exit(false);
}

extern "C" void bare_loongarch64_entry(keel::u64 a0, keel::u64 a1, keel::u64 a2) noexcept {
    keel::unused(a1);
    cmdeck::g_timer_freq_hz = cmdeck::probe_timer_freq();

    // 1. Locate and parse FDT blob before initializing paged MMU.
    const keel::u64 dtb_phys = cmdeck::locate_fdt_phys(a0, a2);
    keel::usize dtb_size = 0u;
    if (dtb_phys != 0u) {
        const auto sz_res = cmdeck::fdt_total_size(reinterpret_cast<const void*>(keel::as<keel::usize>(dtb_phys)));
        if (sz_res.is_ok()) {
            dtb_size = sz_res.value();
            const keel::ByteRef blob(reinterpret_cast<const keel::u8*>(keel::as<keel::usize>(dtb_phys)), dtb_size);
            const auto fdt_res = cmdeck::parse_fdt_summary(blob);
            if (fdt_res.is_ok()) {
                cmdeck::g_fdt_summary = fdt_res.value();
                if (cmdeck::g_fdt_summary.ns16550a_base != 0u) {
                    cmdeck::g_uart_phys = cmdeck::g_fdt_summary.ns16550a_base;
                }
                if (cmdeck::g_fdt_summary.ged_poweroff_base != 0u) {
                    cmdeck::g_ged_phys = cmdeck::g_fdt_summary.ged_poweroff_base;
                }
            }
        }
    }

    const cmdeck::MemRange fallback_ram[2] = {
        {0x00000000ULL, 0x10000000ULL},
        {0x80000000ULL, 0x30000000ULL},
    };
    const keel::ArrayRef<cmdeck::MemRange> ram_slice =
        (cmdeck::g_fdt_summary.ram_range_count > 0u)
            ? keel::ArrayRef<cmdeck::MemRange>(cmdeck::g_fdt_summary.ram_ranges.data(),
                                                   cmdeck::g_fdt_summary.ram_range_count)
            : keel::ArrayRef<cmdeck::MemRange>(fallback_ram, 2u);
    keel::u64 total_ram_bytes = 0u;
    for (keel::usize i = 0u; i < ram_slice.size(); ++i) {
        total_ram_bytes += ram_slice[i].size;
    }

    // 2. Initialize early heap and harvest all physical RAM spans.
    const keel::u64 heap_addr = cmdeck::align_up_page_u64(reinterpret_cast<keel::u64>(__heap_start));
    cmdeck::freestanding_init_heap(reinterpret_cast<void*>(keel::as<keel::usize>(heap_addr)),
                                       cmdeck::kBootHeapBytes);

    keel::StaticArray<cmdeck::PhysRange, cmdeck::FdtSummary::kMaxRamRanges> phys_spans{};
    keel::usize span_n = 0u;
    for (keel::usize i = 0u; i < ram_slice.size() && span_n < phys_spans.size(); ++i) {
        if (ram_slice[i].size > 0u) {
            phys_spans[span_n++] = cmdeck::PhysRange{ram_slice[i].base, ram_slice[i].size};
        }
    }
    const keel::Error err = cmdeck::g_boot_pages.init_spans(
        keel::ArrayRef<cmdeck::PhysRange>(phys_spans.data(), span_n),
        keel::MutArrayRef<keel::u64>(cmdeck::g_boot_bitmap, cmdeck::kBootBitmapWords)
    );
    if (err.is_err()) {
        cmdeck::console_write("[KEEL-BARE] FATAL: failed to initialize boot PageBitmapAllocator\n");
        cmdeck::qemu_exit(false);
    }

    // Reserve low [0 .. 2 MiB) (EFI/FDT boot tables), kernel image, early stack, early heap, DTB, and reserved ranges.
    const keel::u64 img_start = reinterpret_cast<keel::u64>(__image_start);
    const keel::u64 boot_end = heap_addr + keel::as<keel::u64>(cmdeck::kBootHeapBytes);
    if (img_start > 0u) {
        cmdeck::g_boot_pages.reserve_range(0u, img_start);
    }
    if (boot_end > img_start) {
        cmdeck::g_boot_pages.reserve_range(img_start, boot_end - img_start);
    }
    if (dtb_phys != 0u && dtb_size > 0u) {
        cmdeck::g_boot_pages.reserve_range(dtb_phys, keel::as<keel::u64>(dtb_size));
    }
    for (keel::usize i = 0u; i < cmdeck::g_fdt_summary.reserved_range_count; ++i) {
        const auto& rsv = cmdeck::g_fdt_summary.reserved_ranges[i];
        cmdeck::g_boot_pages.reserve_range(rsv.base, rsv.size);
    }

    // 3. Switch from DA=1 physical mode to 4-level paged Higher-Half MMU (PGDL/PGDH + W^X + Null trap).
    const keel::Error mmu_err = cmdeck::loongarch64_init_mmu(cmdeck::g_boot_pages, ram_slice);
    if (mmu_err.is_err()) {
        cmdeck::console_write("[KEEL-BARE] FATAL: failed to initialize LoongArch64 4-level MMU\n");
        cmdeck::qemu_exit(false);
    }
    cmdeck::freestanding_bind_page_allocator(cmdeck::g_boot_pages);
    if (cmdeck::g_fdt_summary.pcie_ecam_base != 0u && cmdeck::g_fdt_summary.pcie_ecam_size != 0u) {
        keel::discard(cmdeck::loongarch64_map_mmio_2m_range(
            cmdeck::g_fdt_summary.pcie_ecam_base,
            cmdeck::g_fdt_summary.pcie_ecam_size
        ));
    }

    // 4. Initialize BSP CpuLocal (CSR.SAVE1) and hardware TLS ($tp) before global constructors.
    keel::u64 cpuid = 0u;
    asm volatile("csrrd %0, 0x20" : "=r"(cpuid));
    cmdeck::cpu_init_bsp(keel::as<keel::u32>(cpuid & 0x3FFULL));
    const keel::Error tls_err = cmdeck::tls_init_early_bsp();
    if (tls_err.is_err()) {
        cmdeck::console_write("[KEEL-BARE] FATAL: failed to initialize BSP TLS\n");
        cmdeck::qemu_exit(false);
    }

    // 5. Run global C++ constructors.
    cmdeck::run_global_constructors();

    // 6. Initialize eiointc/pch-msi, select active BoardProfile, and start 1000 Hz periodic hardware timer.
    const keel::Error irq_err = cmdeck::irq_init_controller();
    if (irq_err.is_err()) {
        cmdeck::console_write("[KEEL-BARE] FATAL: failed to initialize LoongArch64 eiointc\n");
        cmdeck::qemu_exit(false);
    }
    const cmdeck::BoardProfile& board = cmdeck::select_board_for_fdt(cmdeck::g_fdt_summary);
    const keel::Error tmr_err = cmdeck::timer_init_periodic(1000u);
    if (tmr_err.is_err()) {
        cmdeck::console_write("[KEEL-BARE] FATAL: failed to start LoongArch64 timer\n");
        cmdeck::qemu_exit(false);
    }

    // 7. Bring up all secondary cores via IOCSR mail_send + IPI.
    const auto smp_res = cmdeck::smp_boot_secondary_cpus(cmdeck::g_boot_pages);
    const keel::u32 online_cpus = smp_res.is_ok() ? smp_res.value() : cmdeck::online_cpu_count();

    // 8. Initialize preemptive SMP scheduler across all online cores.
    const keel::Error sched_err = cmdeck::sched_init(cmdeck::g_boot_pages);
    if (sched_err.is_err()) {
        cmdeck::console_write("[KEEL-BARE] FATAL: failed to initialize SMP scheduler\n");
        cmdeck::qemu_exit(false);
    }

    // 9. Initialize driver loader (.drv) and isolated PLV3 process subsystem (.app).
    cmdeck::drv_loader_init(cmdeck::g_boot_pages);
    cmdeck::process_subsystem_init(cmdeck::g_boot_pages);

    // 10. Optional QEMU fw_cfg + ramfb framebuffer bring-up.
#ifndef KEEL_BARE_RAMFB_WIDTH
#define KEEL_BARE_RAMFB_WIDTH 1280u
#endif
#ifndef KEEL_BARE_RAMFB_HEIGHT
#define KEEL_BARE_RAMFB_HEIGHT 800u
#endif
    bool has_ramfb = false;
    if (cmdeck::g_fdt_summary.fw_cfg_base != 0u) {
        const keel::Error fb_err = cmdeck::ramfb_init_from_fw_cfg(
            cmdeck::g_boot_pages,
            cmdeck::g_fdt_summary.fw_cfg_base,
            KEEL_BARE_RAMFB_WIDTH,
            KEEL_BARE_RAMFB_HEIGHT,
            cmdeck::g_ramfb_dma,
            cmdeck::g_fb_info
        );
        has_ramfb = fb_err.is_ok();
    }

    keel::println("[KEEL-BARE] FDT: board={} ram={}MiB pool_pages={} spans={} cpus={} online_cpus={} uart=0x{:x} fw_cfg=0x{:x} pch_msi=0x{:x} pcie_ecam=0x{:x} tb={}Hz rsv={}",
                  board.name,
                  total_ram_bytes / (1024ULL * 1024ULL),
                  cmdeck::g_boot_pages.total_pages(),
                  cmdeck::g_boot_pages.span_count(),
                  cmdeck::g_fdt_summary.cpu_count,
                  online_cpus,
                  cmdeck::g_fdt_summary.ns16550a_base,
                  cmdeck::g_fdt_summary.fw_cfg_base,
                  cmdeck::g_fdt_summary.pch_msi_base,
                  cmdeck::g_fdt_summary.pcie_ecam_base,
                  cmdeck::g_timer_freq_hz,
                  cmdeck::g_fdt_summary.reserved_range_count);

    const keel::i32 rc = bare_kernel_main(cmdeck::g_boot_pages, has_ramfb ? &cmdeck::g_fb_info : nullptr);
    cmdeck::qemu_exit(rc == 0);
}
