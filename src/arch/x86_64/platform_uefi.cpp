#include "cmdeck/kernel/acpi.h"
#include "cmdeck/kernel/arch.h"
#include "cmdeck/kernel/console_log.h"
#include "cmdeck/kernel/board.h"
#include "cmdeck/kernel/cpu.h"
#include "cmdeck/kernel/edid.h"
#include "cmdeck/kernel/framebuffer.h"
#include "cmdeck/kernel/irq.h"
#include "cmdeck/kernel/driver_loader.h"
#include "cmdeck/kernel/laptop_power.h"
#include "cmdeck/kernel/mmu.h"
#include "cmdeck/kernel/page_alloc.h"
#include "cmdeck/kernel/process.h"
#include "cmdeck/kernel/random.h"
#include "cmdeck/kernel/sched.h"
#include "cmdeck/kernel/smp.h"
#include "cmdeck/kernel/tls.h"
#include "keel/atomic.h"
#include "keel/format.h"
#include "keel/memory.h"
#include "mmu_x86_64_init.h"

namespace cmdeck {
using namespace keel;
void freestanding_init_heap(void* base, usize size_bytes) noexcept;
void freestanding_bind_page_allocator(PageBitmapAllocator& pages) noexcept;
void x86_64_init_gdt_idt() noexcept;
const AcpiInfo& x86_64_acpi_info() noexcept;
} // namespace cmdeck

extern "C" {
keel::i32 bare_kernel_main(cmdeck::PageBitmapAllocator& phys_pages,
                           const cmdeck::FramebufferInfo* fb) noexcept;
}

// PE/COFF C++ dynamic initializer section sentinels (.CRT$XCA < .CRT$XCU < .CRT$XCZ) and PE ImageBase.
using KeelBareCtorFn = void (*)();
extern "C" {
extern keel::u8 __ImageBase[];
__attribute__((section(".CRT$XCA"), used)) KeelBareCtorFn g_keel_xc_a[1] = {nullptr};
__attribute__((section(".CRT$XCZ"), used)) KeelBareCtorFn g_keel_xc_z[1] = {nullptr};
__attribute__((section(".ctors"), used)) KeelBareCtorFn g_keel_ctors_a[1] = {nullptr};
__attribute__((section(".ctors$zzz"), used)) KeelBareCtorFn g_keel_ctors_z[1] = {nullptr};
}

namespace cmdeck {
using namespace keel;

namespace {

// ============================================================================
// Minimal self-contained UEFI definitions (zero external SDK dependency)
// ============================================================================
using EfiStatus = usize;
using EfiHandle = void*;
using EfiPhysicalAddress = u64;

constexpr EfiStatus kEfiSuccess = 0u;
constexpr u32 kAllocateAnyPages = 0u;
constexpr u32 kAllocateMaxAddress = 1u;
constexpr u32 kEfiLoaderData = 2u;

[[nodiscard]] constexpr bool is_harvestable_ram_type(u32 type) noexcept {
    // Strictly harvest free conventional RAM and reclaimed UEFI Boot Services memory.
    // NEVER harvest EfiLoaderCode/Data, EfiACPIReclaimMemory, EfiACPIMemoryNVS, or RuntimeServices*.
    return type == 3u /* EfiBootServicesCode */ ||
           type == 4u /* EfiBootServicesData */ ||
           type == 7u /* EfiConventionalMemory */;
}

[[nodiscard]] constexpr bool is_usable_ram_type(u32 type) noexcept {
    switch (type) {
    case 1u: // EfiLoaderCode
    case 2u: // EfiLoaderData
    case 3u: // EfiBootServicesCode
    case 4u: // EfiBootServicesData
    case 7u: // EfiConventionalMemory
    case 9u: // EfiACPIReclaimMemory
        return true;
    default:
        return false;
    }
}

struct EfiGuid {
    u32 data1;
    u16 data2;
    u16 data3;
    u8 data4[8];

    [[nodiscard]] constexpr bool equals(const EfiGuid& o) const noexcept {
        if (data1 != o.data1 || data2 != o.data2 || data3 != o.data3) return false;
        for (usize i = 0u; i < 8u; ++i) {
            if (data4[i] != o.data4[i]) return false;
        }
        return true;
    }
};

struct EfiTableHeader {
    u64 signature;
    u32 revision;
    u32 header_size;
    u32 crc32;
    u32 reserved;
};

struct EfiMemoryDescriptor {
    u32 type;
    u32 pad;
    EfiPhysicalAddress physical_start;
    u64 virtual_start;
    u64 number_of_pages;
    u64 attribute;
};

struct EfiGraphicsOutputModeInformation {
    u32 version;
    u32 horizontal_resolution;
    u32 vertical_resolution;
    u32 pixel_format;
    u32 pixel_bitmask[4];
    u32 pixels_per_scan_line;
};

struct EfiGraphicsOutputProtocolMode {
    u32 max_mode;
    u32 mode;
    EfiGraphicsOutputModeInformation* info;
    usize size_of_info;
    EfiPhysicalAddress frame_buffer_base;
    usize frame_buffer_size;
};

#define EFIAPI __attribute__((ms_abi))

struct EfiGraphicsOutputProtocol {
    EfiStatus(EFIAPI* query_mode)(EfiGraphicsOutputProtocol* self,
                                  u32 mode_number,
                                  usize* size_of_info,
                                  EfiGraphicsOutputModeInformation** info);
    EfiStatus(EFIAPI* set_mode)(EfiGraphicsOutputProtocol* self, u32 mode_number);
    void* blt;
    EfiGraphicsOutputProtocolMode* mode;
};

struct EfiConfigurationTable {
    EfiGuid vendor_guid;
    void* vendor_table;
};

struct EfiBootServices {
    EfiTableHeader hdr;
    void* raise_tpl;
    void* restore_tpl;
    EfiStatus(EFIAPI* allocate_pages)(u32 type, u32 memory_type, usize pages, EfiPhysicalAddress* memory);
    void* free_pages;
    EfiStatus(EFIAPI* get_memory_map)(usize* memory_map_size, EfiMemoryDescriptor* memory_map,
                                      usize* map_key, usize* descriptor_size, u32* descriptor_version);
    void* allocate_pool;
    void* free_pool;
    void* create_event;
    void* set_timer;
    void* wait_for_event;
    void* signal_event;
    void* close_event;
    void* check_event;
    void* install_protocol_interface;
    void* reinstall_protocol_interface;
    void* uninstall_protocol_interface;
    EfiStatus(EFIAPI* handle_protocol)(EfiHandle handle, const EfiGuid* protocol, void** interface);
    void* reserved;
    void* register_protocol_notify;
    void* locate_handle;
    void* locate_device_path;
    void* install_configuration_table;
    void* load_image;
    void* start_image;
    void* exit;
    void* unload_image;
    EfiStatus(EFIAPI* exit_boot_services)(EfiHandle image_handle, usize map_key);
    void* get_next_monotonic_count;
    EfiStatus(EFIAPI* stall)(usize microseconds);
    EfiStatus(EFIAPI* set_watchdog_timer)(usize timeout, u64 watchdog_code, usize data_size, u16* watchdog_data);
    void* connect_controller;
    void* disconnect_controller;
    void* open_protocol;
    void* close_protocol;
    void* open_protocol_information;
    void* protocols_per_handle;
    void* locate_handle_buffer;
    EfiStatus(EFIAPI* locate_protocol)(const EfiGuid* protocol, void* registration, void** interface);
};

struct EfiRuntimeServices {
    EfiTableHeader hdr;
    void* get_time;
    void* set_time;
    void* get_wakeup_time;
    void* set_wakeup_time;
    void* set_virtual_address_map;
    void* convert_pointer;
    EfiStatus(EFIAPI* get_variable)(const u16* variable_name,
                                    const EfiGuid* vendor_guid,
                                    u32* attributes,
                                    usize* data_size,
                                    void* data);
    void* get_next_variable_name;
    EfiStatus(EFIAPI* set_variable)(const u16* variable_name,
                                    const EfiGuid* vendor_guid,
                                    u32 attributes,
                                    usize data_size,
                                    const void* data);
    void* get_next_high_mono_count;
    void(EFIAPI* reset_system)(u32 reset_type,
                               EfiStatus reset_status,
                               usize data_size,
                               const void* reset_data);
};
static_assert(__builtin_offsetof(EfiRuntimeServices, get_variable) == 72u, "UEFI GetVariable offset");
static_assert(__builtin_offsetof(EfiRuntimeServices, set_variable) == 88u, "UEFI SetVariable offset");
static_assert(__builtin_offsetof(EfiRuntimeServices, reset_system) == 104u, "UEFI ResetSystem offset");

constexpr u64 kEfiRuntimeServicesSig = 0x56524553544E5552ULL; // "RUNTSERV"
constexpr u32 kEfiVarNvBsRt = 0x00000007u;
constexpr u32 kEfiResetWarm = 1u;
constexpr EfiStatus kEfiNotFound = (usize{1} << 63) | 14u;
constexpr EfiGuid kEfiGlobalVariableGuid{
    0x8BE4DF61u, 0x93CAu, 0x11D2u,
    {0xAAu, 0x0Du, 0x00u, 0xE0u, 0x98u, 0x03u, 0x2Bu, 0x8Cu}
};

struct EfiRtScratch {
    u16 var_name[16];
    EfiGuid guid;
    u32 attrs;
    usize data_size;
    u16 val16;
    EfiStatus status;
    u8 op;
};

constinit EfiRuntimeServices* g_efi_rt = nullptr;
constinit bool g_has_boot_current = false;
constinit u16 g_boot_current = 0u;
constinit Atomic<bool> g_efi_rt_busy{false};
constinit Atomic<bool> g_efi_rt_done{false};
constinit IrqSpinLock g_efi_rt_call_lock{};
constinit EfiRtScratch g_efi_rt_scratch{};
alignas(16) constinit u8 g_efi_rt_stack[65536]{};

} // namespace

// Zero-parameter freestanding dispatcher invoked after switching CR3, CR4.PGE, and RSP
// to a 1:1 lower-half stack so no higher-half frame locals are touched inside firmware code.
extern "C" __attribute__((noinline, used)) void cmdeck_efi_rt_dispatch_1to1() noexcept {
    if (!g_efi_rt) {
        g_efi_rt_scratch.status = (usize{1} << 63) | 3u;
        return;
    }
    const u8 op = g_efi_rt_scratch.op;
    if (op == 1u && g_efi_rt->get_variable) {
        g_efi_rt_scratch.status = g_efi_rt->get_variable(
            g_efi_rt_scratch.var_name,
            &g_efi_rt_scratch.guid,
            &g_efi_rt_scratch.attrs,
            &g_efi_rt_scratch.data_size,
            &g_efi_rt_scratch.val16
        );
    } else if (op == 2u && g_efi_rt->set_variable) {
        g_efi_rt_scratch.status = g_efi_rt->set_variable(
            g_efi_rt_scratch.var_name,
            &g_efi_rt_scratch.guid,
            kEfiVarNvBsRt,
            sizeof(u16),
            &g_efi_rt_scratch.val16
        );
    } else if (op == 3u && g_efi_rt->set_variable) {
        g_efi_rt_scratch.status = g_efi_rt->set_variable(
            g_efi_rt_scratch.var_name,
            &g_efi_rt_scratch.guid,
            kEfiVarNvBsRt,
            0u,
            nullptr
        );
    } else if (op == 4u && g_efi_rt->reset_system) {
        g_efi_rt->reset_system(kEfiResetWarm, kEfiSuccess, 0u, nullptr);
        g_efi_rt_scratch.status = (usize{1} << 63) | 7u;
    } else {
        g_efi_rt_scratch.status = (usize{1} << 63) | 3u;
    }
}

namespace {

void efi_rt_exec_on_current_cpu() noexcept {
    IrqSpinLockGuard lk(g_efi_rt_call_lock);
    if (online_cpu_count() > 1u && current_cpu_id() != 0u) {
        g_efi_rt_scratch.status = (usize{1} << 63) | 3u;
        return;
    }
    const u64 rt_cr3 = x86_64_prepare_efi_rt_cr3();
    if (rt_cr3 == 0u || !g_efi_rt) {
        g_efi_rt_scratch.status = (usize{1} << 63) | 3u; // EFI_UNSUPPORTED
        return;
    }

    const u64 rt_rsp = ((reinterpret_cast<u64>(g_efi_rt_stack) + sizeof(g_efi_rt_stack)) & ~u64{0xFu}) - 64ULL;
    u64 old_cr3 = 0u;
    u64 old_cr0 = 0u;
    u64 old_cr4 = 0u;
    asm volatile(
        "mov %%cr3, %0\n"
        "mov %%cr0, %1\n"
        "mov %%cr4, %2\n"
        : "=r"(old_cr3), "=r"(old_cr0), "=r"(old_cr4)
        :
        : "memory"
    );
    const u64 rt_cr0 = old_cr0 & ~(u64{1} << 16); // Clear CR0.WP for UEFI runtime code globals
    const u64 rt_cr4 = old_cr4 & ~(u64{1} << 7);  // Clear CR4.PGE to flush all Global TLB entries
    asm volatile(
        "mov %0, %%cr0\n"
        "mov %1, %%cr4\n"
        "mov %2, %%cr3\n"
        :
        : "r"(rt_cr0), "r"(rt_cr4), "r"(rt_cr3)
        : "memory"
    );

    asm volatile(
        "mov %%rsp, %%r12\n"
        "mov %0, %%rsp\n"
        "call cmdeck_efi_rt_dispatch_1to1\n"
        "mov %%r12, %%rsp\n"
        :
        : "r"(rt_rsp)
        : "rax", "rcx", "rdx", "r8", "r9", "r10", "r11", "r12",
          "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "cc", "memory"
    );

    asm volatile(
        "mov %0, %%cr3\n"
        "mov %1, %%cr4\n"
        "mov %2, %%cr0\n"
        :
        : "r"(old_cr3), "r"(old_cr4), "r"(old_cr0)
        : "memory"
    );
}

void efi_rt_thread_entry(void* /*arg*/) noexcept {
    efi_rt_exec_on_current_cpu();
    g_efi_rt_done.store(true, MemoryOrder::Release);
}

void run_efi_rt_op_on_bsp(u8 op, u16 arg_val, u16& out_val, u64& out_status) noexcept {
    out_val = 0u;
    out_status = (usize{1} << 63) | 3u;
    if (!g_efi_rt) {
        return;
    }
    if (g_efi_rt_busy.exchange(true, MemoryOrder::Acquire)) {
        // Bounded wait (up to 500 ms) so emergency reboots from an AP core never deadlock if BSP is wedged.
        const u64 wait_start_ticks = monotonic_ticks();
        const u64 freq_hz = monotonic_freq_hz();
        const u64 max_wait_ticks = (freq_hz > 0u) ? (freq_hz / 2u) : 1000000000ULL;
        while (g_efi_rt_busy.exchange(true, MemoryOrder::Acquire)) {
            if ((monotonic_ticks() - wait_start_ticks) >= max_wait_ticks) {
                out_status = (usize{1} << 63) | 18u; // EFI_TIMEOUT
                return;
            }
            if (sched_is_active()) {
                sched_sleep_ns(1000000ULL);
            } else {
                cpu_relax();
            }
        }
    }
    bool release_busy = true;
    struct BusyGuard {
        bool* release_ptr;
        ~BusyGuard() noexcept {
            if (release_ptr && *release_ptr) {
                g_efi_rt_busy.store(false, MemoryOrder::Release);
            }
        }
    } busy_guard{&release_busy};
    static constexpr u16 kBootNextName[] = {
        u'B', u'o', u'o', u't', u'N', u'e', u'x', u't', u'\0'
    };
    g_efi_rt_scratch = EfiRtScratch{};
    for (usize i = 0u; i < 9u; ++i) {
        g_efi_rt_scratch.var_name[i] = kBootNextName[i];
    }
    g_efi_rt_scratch.guid = kEfiGlobalVariableGuid;
    g_efi_rt_scratch.attrs = kEfiVarNvBsRt;
    g_efi_rt_scratch.data_size = sizeof(u16);
    g_efi_rt_scratch.val16 = arg_val;
    g_efi_rt_scratch.status = (usize{1} << 63) | 3u;
    g_efi_rt_scratch.op = op;
    g_efi_rt_done.store(false, MemoryOrder::Release);

    if (!sched_is_active() || current_cpu_id() == 0u) {
        efi_rt_exec_on_current_cpu();
    } else {
        SchedThreadOptions opts{};
        opts.name = "efi_rt_bsp";
        opts.stack_pages = 16u; // 64 KiB kernel stack for thread frame before switching to 1:1 stack
        opts.priority = SchedPriority::RealTime;
        opts.cpu_affinity_mask = u64{1};
        auto sp = sched_spawn_thread_ex(&efi_rt_thread_entry, nullptr, opts);
        if (sp.is_ok()) {
            const u64 t0 = monotonic_ticks();
            const u64 freq_hz = monotonic_freq_hz();
            const u64 timeout_ticks = (freq_hz > 0u) ? (freq_hz / 2u) : 1000000000ULL;
            bool finished = false;
            while ((monotonic_ticks() - t0) < timeout_ticks) {
                if (g_efi_rt_done.load(MemoryOrder::Acquire)) {
                    finished = true;
                    break;
                }
                sched_sleep_ns(1000000ULL);
            }
            if (finished) {
                keel::discard(sched_join_thread(sp.value()));
            } else {
                // BSP (CPU 0) did not schedule `efi_rt_bsp` within 500 ms (e.g., halted after panic);
                // keep `g_efi_rt_busy` latched and return EFI_TIMEOUT so hardware reset proceeds.
                release_busy = false;
                out_status = (usize{1} << 63) | 18u; // EFI_TIMEOUT
                return;
            }
        } else {
            return;
        }
    }
    out_val = g_efi_rt_scratch.val16;
    out_status = as<u64>(g_efi_rt_scratch.status);
}

struct EfiSystemTable {
    EfiTableHeader hdr;
    u16* firmware_vendor;
    u32 firmware_revision;
    EfiHandle console_in_handle;
    void* con_in;
    EfiHandle console_out_handle;
    void* con_out;
    EfiHandle standard_error_handle;
    void* std_err;
    void* runtime_services;
    EfiBootServices* boot_services;
    usize number_of_table_entries;
    EfiConfigurationTable* configuration_table;
};

constexpr EfiGuid kGopGuid{
    0x9042A9DEu, 0x23DCu, 0x4A38u,
    {0x96u, 0xFBu, 0x7Au, 0xDEu, 0xD0u, 0x80u, 0x51u, 0x6Au}
};
constexpr EfiGuid kAcpi20Guid{
    0x8868E871u, 0xE4F1u, 0x11D3u,
    {0xBCu, 0x22u, 0x00u, 0x80u, 0xC7u, 0x3Cu, 0x88u, 0x81u}
};
constexpr EfiGuid kAcpi10Guid{
    0xEB9D2D30u, 0x2D88u, 0x11D3u,
    {0x9Au, 0x16u, 0x00u, 0x90u, 0x27u, 0x3Fu, 0xC1u, 0x4Du}
};
constexpr EfiGuid kLoadedImageGuid{
    0x5B1B31A1u, 0x9562u, 0x11D2u,
    {0x8Eu, 0x3Fu, 0x00u, 0xA0u, 0xC9u, 0x69u, 0x72u, 0x3Bu}
};
constexpr EfiGuid kSimpleFileSystemGuid{
    0x964E5B22u, 0x6459u, 0x11D2u,
    {0x8Eu, 0x39u, 0x00u, 0xA0u, 0xC9u, 0x69u, 0x72u, 0x3Bu}
};
constexpr EfiGuid kEdidActiveGuid{
    0xBD8C1056u, 0x9F36u, 0x44ECu,
    {0x92u, 0xA8u, 0xA6u, 0x33u, 0x7Fu, 0x81u, 0x79u, 0x86u}
};
constexpr EfiGuid kEdidDiscoveredGuid{
    0x1C0C34F6u, 0xD380u, 0x41FAu,
    {0xA0u, 0x49u, 0x8Au, 0xD0u, 0x6Cu, 0x1Au, 0x66u, 0xAAu}
};
constexpr EfiGuid kSmbios3Guid{
    0xF2FD1544u, 0x9794u, 0x4A2Cu,
    {0x99u, 0x2Eu, 0xE5u, 0xBBu, 0xCFu, 0x20u, 0xE3u, 0x94u}
};
constexpr EfiGuid kSmbiosGuid{
    0xEB9D2D31u, 0x2D88u, 0x11D3u,
    {0x9Au, 0x16u, 0x00u, 0x90u, 0x27u, 0x3Fu, 0xC1u, 0x4Du}
};

struct EfiEdidProtocol {
    u32 size_of_edid;
    u8* edid;
};

struct EfiLoadedImageProtocol {
    u32 revision;
    EfiHandle parent_handle;
    EfiSystemTable* system_table;
    EfiHandle device_handle;
    void* file_path;
    void* reserved;
    u32 load_options_size;
    void* load_options;
    void* image_base;
    u64 image_size;
    u32 image_code_type;
    u32 image_data_type;
    void* unload;
};

struct EfiFileProtocol {
    u64 revision;
    EfiStatus(EFIAPI* open)(EfiFileProtocol* self, EfiFileProtocol** new_handle,
                            const u16* file_name, u64 open_mode, u64 attributes);
    EfiStatus(EFIAPI* close)(EfiFileProtocol* self);
    void* delete_file;
    EfiStatus(EFIAPI* read)(EfiFileProtocol* self, usize* buffer_size, void* buffer);
};

struct EfiSimpleFileSystemProtocol {
    u64 revision;
    EfiStatus(EFIAPI* open_volume)(EfiSimpleFileSystemProtocol* self, EfiFileProtocol** root);
};

// ============================================================================
// Port I/O, COM1 Serial, CPUID, RDRAND/RDSEED, HPET TSC Calibration
// ============================================================================
inline void outb(u16 port, u8 val) noexcept {
    asm volatile("outb %0, %1" : : "a"(val), "Nd"(port));
}

inline void outl(u16 port, u32 val) noexcept {
    asm volatile("outl %0, %1" : : "a"(val), "Nd"(port));
}

inline u8 inb(u16 port) noexcept {
    u8 ret = 0u;
    asm volatile("inb %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}

inline void cpuid(u32 leaf, u32 subleaf, u32& eax, u32& ebx, u32& ecx, u32& edx) noexcept {
    asm volatile("cpuid"
                 : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx)
                 : "a"(leaf), "c"(subleaf));
}

constexpr u16 kCom1Port = 0x3F8u;
constexpr u16 kDebugExitPort = 0xF4u;
constexpr u16 kPciResetPort = 0xCF9u;

constinit bool g_serial_present = false;
constinit bool g_acpi_valid = false;
constinit u64 g_uefi_stall_tsc_hz = 0u;

void serial_init() noexcept {
    // Probe COM1 presence before touching UART FIFO/TX on modern laptops without LPC/eSPI UART.
    const u8 lsr = inb(kCom1Port + 5u);
    if (lsr == 0xFFu) {
        g_serial_present = false;
        return;
    }
    const u8 old_scr = inb(kCom1Port + 7u);
    outb(kCom1Port + 7u, 0x5Au);
    const bool ok1 = (inb(kCom1Port + 7u) == 0x5Au);
    outb(kCom1Port + 7u, 0xA5u);
    const bool ok2 = (inb(kCom1Port + 7u) == 0xA5u);
    outb(kCom1Port + 7u, old_scr);
    if (!ok1 || !ok2) {
        g_serial_present = false;
        return;
    }

    outb(kCom1Port + 1u, 0x00u);
    outb(kCom1Port + 3u, 0x80u);
    outb(kCom1Port + 0u, 0x01u);
    outb(kCom1Port + 1u, 0x00u);
    outb(kCom1Port + 3u, 0x03u);
    outb(kCom1Port + 2u, 0xC7u);
    outb(kCom1Port + 4u, 0x0Bu);
    g_serial_present = true;
}

void serial_put_char(char c) noexcept {
    if (!g_serial_present) {
        return;
    }
    u32 spins = 0u;
    while ((inb(kCom1Port + 5u) & 0x20u) == 0u) {
        if (++spins >= 65536u) {
            g_serial_present = false;
            return;
        }
        cpu_relax();
    }
    outb(kCom1Port, as<u8>(c));
}

[[nodiscard]] bool is_hypervisor_present() noexcept {
    u32 eax = 0u, ebx = 0u, ecx = 0u, edx = 0u;
    cpuid(1u, 0u, eax, ebx, ecx, edx);
    return (ecx & (u32{1} << 31)) != 0u;
}

void run_global_constructors() noexcept {
    for (KeelBareCtorFn* fn = g_keel_xc_a + 1; fn < g_keel_xc_z; ++fn) {
        if (*fn) {
            (*fn)();
        }
    }
    // Under `/lldmingw`, `lld-link` merges `.ctors` into `.rdata`; walk `[g_keel_ctors_a + 1, g_keel_ctors_z)`.
    for (KeelBareCtorFn* fn = g_keel_ctors_a + 1; fn < g_keel_ctors_z; ++fn) {
        const KeelBareCtorFn f = *fn;
        const usize raw = reinterpret_cast<usize>(f);
        if (raw != 0u && raw != ~usize{0}) {
            f();
        }
    }
}

constinit u64 g_tsc_freq_hz = 0u;
constinit AcpiInfo g_acpi_info{};
constinit FixedString<256> g_boot_cmdline{};

void append_boot_cmdline_token(StringRef tok) noexcept {
    if (tok.empty()) return;
    if (!g_boot_cmdline.empty()) {
        g_boot_cmdline.append(" ");
    }
    g_boot_cmdline.append(tok);
}

void harvest_uefi_esp_cmdline_file(EfiBootServices* bs, EfiHandle device_handle) noexcept {
    if (!bs || !device_handle) return;
    void* fs_raw = nullptr;
    if (bs->handle_protocol(device_handle, &kSimpleFileSystemGuid, &fs_raw) != kEfiSuccess || !fs_raw) {
        return;
    }
    auto* fs = static_cast<EfiSimpleFileSystemProtocol*>(fs_raw);
    if (!fs->open_volume) return;
    EfiFileProtocol* root = nullptr;
    if (fs->open_volume(fs, &root) != kEfiSuccess || !root || !root->open || !root->close) {
        return;
    }
    static constexpr u16 kPathRoot[] = {
        u'\\', u'c', u'm', u'd', u'l', u'i', u'n', u'e', u'.', u't', u'x', u't', u'\0'
    };
    static constexpr u16 kPathEfiBoot[] = {
        u'\\', u'E', u'F', u'I', u'\\', u'B', u'O', u'O', u'T', u'\\',
        u'c', u'm', u'd', u'l', u'i', u'n', u'e', u'.', u't', u'x', u't', u'\0'
    };
    EfiFileProtocol* file = nullptr;
    constexpr u64 kEfiFileModeRead = 1ULL;
    if (root->open(root, &file, kPathRoot, kEfiFileModeRead, 0u) != kEfiSuccess || !file) {
        file = nullptr;
        keel::discard(root->open(root, &file, kPathEfiBoot, kEfiFileModeRead, 0u));
    }
    if (file && file->read && file->close) {
        u8 buf[240]{};
        usize sz = sizeof(buf);
        if (file->read(file, &sz, buf) == kEfiSuccess && sz > 0u) {
            bool prev_space = g_boot_cmdline.empty();
            if (!g_boot_cmdline.empty() && g_boot_cmdline.size() < 255u) {
                const char sp = ' ';
                g_boot_cmdline.append(StringRef(&sp, 1u));
                prev_space = true;
            }
            for (usize i = 0u; i < sz && g_boot_cmdline.size() < 255u; ++i) {
                const u8 b = buf[i];
                if (b == 0u) break;
                if (b == ' ' || b == '\t' || b == '\r' || b == '\n') {
                    if (!prev_space) {
                        const char sp = ' ';
                        g_boot_cmdline.append(StringRef(&sp, 1u));
                        prev_space = true;
                    }
                } else if (b >= 0x21u && b <= 0x7Eu) {
                    const char c = as<char>(b);
                    g_boot_cmdline.append(StringRef(&c, 1u));
                    prev_space = false;
                }
            }
        }
        keel::discard(file->close(file));
    }
    keel::discard(root->close(root));
}

void harvest_smbios_oem_video_args(const EfiSystemTable* st) noexcept {
    if (!st || !st->configuration_table) return;
    const u8* table_ptr = nullptr;
    usize table_len = 0u;
    for (usize i = 0u; i < st->number_of_table_entries; ++i) {
        const auto& e = st->configuration_table[i];
        if (e.vendor_guid.equals(kSmbios3Guid) && e.vendor_table) {
            const u8* ep = static_cast<const u8*>(e.vendor_table);
            if (ep[0] == '_' && ep[1] == 'S' && ep[2] == 'M' && ep[3] == '3' && ep[4] == '_') {
                u32 max_sz = 0u;
                u64 addr = 0u;
                mem_copy(&max_sz, ep + 12u, 4u);
                mem_copy(&addr, ep + 16u, 8u);
                if (addr != 0u && max_sz >= 4u) {
                    table_ptr = reinterpret_cast<const u8*>(as<usize>(addr));
                    table_len = (max_sz > 65536u) ? 65536u : as<usize>(max_sz);
                    break;
                }
            }
        }
    }
    if (!table_ptr) {
        for (usize i = 0u; i < st->number_of_table_entries; ++i) {
            const auto& e = st->configuration_table[i];
            if (e.vendor_guid.equals(kSmbiosGuid) && e.vendor_table) {
                const u8* ep = static_cast<const u8*>(e.vendor_table);
                if (ep[0] == '_' && ep[1] == 'S' && ep[2] == 'M' && ep[3] == '_') {
                    u16 max_sz = 0u;
                    u32 addr = 0u;
                    mem_copy(&max_sz, ep + 0x16u, 2u);
                    mem_copy(&addr, ep + 0x18u, 4u);
                    if (addr != 0u && max_sz >= 4u) {
                        table_ptr = reinterpret_cast<const u8*>(as<usize>(addr));
                        table_len = as<usize>(max_sz);
                        break;
                    }
                }
            }
        }
    }
    if (!table_ptr || table_len < 4u) return;

    usize pos = 0u;
    while (pos + 4u <= table_len) {
        const u8 stype = table_ptr[pos];
        const usize flen = as<usize>(table_ptr[pos + 1u]);
        if (flen < 4u || pos + flen > table_len) break;
        const usize str_start = pos + flen;
        usize cur = str_start;
        if (stype == 11u) {
            while (cur < table_len) {
                if (table_ptr[cur] == 0u) {
                    if (cur == str_start) {
                        ++cur;
                        break;
                    }
                    break;
                }
                const usize s0 = cur;
                while (cur < table_len && table_ptr[cur] != 0u) {
                    ++cur;
                }
                const StringRef s(reinterpret_cast<const char*>(table_ptr + s0), cur - s0);
                if (s.starts_with("video=") || s.starts_with("keel.video=")) {
                    append_boot_cmdline_token(s);
                }
                if (cur < table_len) ++cur;
                if (cur < table_len && table_ptr[cur] == 0u) {
                    ++cur;
                    break;
                }
            }
        } else {
            while (cur + 1u < table_len) {
                if (table_ptr[cur] == 0u && table_ptr[cur + 1u] == 0u) {
                    cur += 2u;
                    break;
                }
                ++cur;
            }
        }
        if (stype == 127u) break;
        if (cur <= pos) break;
        pos = cur;
    }
}

void calibrate_tsc_freq() noexcept {
    // 1. Fast path: CPUID leaf 0x15 (TSC / core crystal clock ratio). Per Intel SDM Vol. 3B §19.7.3,
    //    leaf 0x16 base MHz is only safe as an immediate TSC source when 0x15 returned a valid ratio
    //    with ECX == 0 (Intel 6th-10th Gen Skylake-Comet Lake). When denom == 0 (e.g. hypervisors),
    //    prefer HPET and UEFI Stall calibration before falling back to leaf 0x16.
    u32 max_leaf = 0u, ebx = 0u, ecx = 0u, edx = 0u;
    cpuid(0u, 0u, max_leaf, ebx, ecx, edx);
    u32 cpuid16_mhz = 0u;
    if (max_leaf >= 0x16u) {
        u32 base_mhz = 0u, max_mhz = 0u, bus_mhz = 0u, unused_edx = 0u;
        cpuid(0x16u, 0u, base_mhz, max_mhz, bus_mhz, unused_edx);
        cpuid16_mhz = base_mhz & 0xFFFFu;
    }
    if (max_leaf >= 0x15u) {
        u32 denom = 0u, numer = 0u, crystal_hz = 0u, unused_edx = 0u;
        cpuid(0x15u, 0u, denom, numer, crystal_hz, unused_edx);
        if (denom != 0u && numer != 0u && crystal_hz != 0u) {
            g_tsc_freq_hz = (as<u64>(crystal_hz) * as<u64>(numer)) / as<u64>(denom);
            return;
        }
        if (denom != 0u && numer != 0u && crystal_hz == 0u && cpuid16_mhz >= 100u) {
            g_tsc_freq_hz = as<u64>(cpuid16_mhz) * 1000000ULL;
            return;
        }
    }

    // 2. Fallback: measure 10 ms against ACPI HPET main counter via HHDM.
    if (g_acpi_info.hpet_phys != 0u) {
        volatile u64* hpet_cap = reinterpret_cast<volatile u64*>(as<usize>(kHhdmOffset + g_acpi_info.hpet_phys + 0x00u));
        volatile u64* hpet_cfg = reinterpret_cast<volatile u64*>(as<usize>(kHhdmOffset + g_acpi_info.hpet_phys + 0x10u));
        volatile u64* hpet_cnt = reinterpret_cast<volatile u64*>(as<usize>(kHhdmOffset + g_acpi_info.hpet_phys + 0xF0u));

        const u64 period_fs = (*hpet_cap) >> 32; // femtoseconds per tick
        if (period_fs > 0u && period_fs < 100000000000ULL) {
            *hpet_cfg |= 1ULL; // Enable main counter
            const u64 target_ticks = 10000000000000ULL / period_fs; // 10 ms in HPET ticks
            const u64 h0 = *hpet_cnt;
            const u64 t0 = monotonic_ticks();
            u32 spins = 0u;
            while ((*hpet_cnt - h0) < target_ticks) {
                if (++spins >= 50000000u) {
                    break;
                }
                cpu_relax();
            }
            const u64 t1 = monotonic_ticks();
            const u64 h1 = *hpet_cnt;
            const u64 dt_hpet = h1 - h0;
            if (spins < 50000000u && dt_hpet > 0u && t1 > t0) {
                const u64 dt_tsc = t1 - t0;
                // Overflow-safe 64-bit computation (avoids __udivti3 128-bit runtime libcalls).
                const u64 q_h = dt_hpet / 1000000ULL;
                const u64 r_h = dt_hpet % 1000000ULL;
                u64 elapsed_ns = q_h * period_fs + (r_h * period_fs) / 1000000ULL;
                u64 scaled_tsc = dt_tsc;
                while (scaled_tsc > Limits<u64>::kMax / 1000000000ULL && elapsed_ns > 1u) {
                    scaled_tsc >>= 1u;
                    elapsed_ns >>= 1u;
                }
                if (elapsed_ns > 0u) {
                    g_tsc_freq_hz = (scaled_tsc * 1000000000ULL) / elapsed_ns;
                    return;
                }
            }
        }
    }

    // 3. Fallback: early UEFI BootServices->Stall(25 ms) measurement (covers AMD Ryzen & HPET-less PCs).
    if (g_uefi_stall_tsc_hz >= 100000000ULL && g_uefi_stall_tsc_hz <= 20000000000ULL) {
        g_tsc_freq_hz = g_uefi_stall_tsc_hz;
        return;
    }

    // 4. Standalone CPUID 0x16 base frequency fallback when neither HPET nor UEFI Stall succeeded.
    if (cpuid16_mhz >= 100u) {
        g_tsc_freq_hz = as<u64>(cpuid16_mhz) * 1000000ULL;
        return;
    }

    // 5. Last-resort safe nominal frequency so timer math never divides by zero.
    g_tsc_freq_hz = 2000000000ULL;
}

bool try_rdrand64(u64& out) noexcept {
    for (u32 i = 0u; i < 16u; ++i) {
        u64 val = 0u;
        u8 ok = 0u;
        asm volatile(
            "rdrand %0\n"
            "setc %1\n"
            : "=r"(val), "=qm"(ok)
            :
            : "cc"
        );
        if (ok != 0u) {
            out = val;
            return true;
        }
    }
    return false;
}

constexpr usize kBootHeapBytes = 8u * 1024u * 1024u;
constexpr usize kBootHeapPages = kBootHeapBytes / kPageSize;
constexpr usize kBootBitmapWords = 65536u; // 512 KiB .bss -> manages up to 16 GiB of 4 KiB pages

alignas(64) u64 g_boot_bitmap[kBootBitmapWords]{};
alignas(64) PhysRange g_harvested_ranges[PageBitmapAllocator::kMaxRawRanges]{};
alignas(16) u8 g_mem_map_buf[262144]{};
constinit PageBitmapAllocator g_boot_pages{};

constinit FramebufferInfo g_early_gop_fb{};
constinit bool g_early_gop_valid = false;
constinit u64 g_early_pe_base = 0u;
constinit bool g_panic_rendered = false;

// Standard 8x8 ASCII bitmap font (0x20..0x7E, MSB-left per row) for early panic diagnostics.
constexpr u8 kPanicFont8x8[95][8] = {
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, // ' '
    {0x18,0x3C,0x3C,0x18,0x18,0x00,0x18,0x00}, // '!'
    {0x6C,0x6C,0x48,0x00,0x00,0x00,0x00,0x00}, // '"'
    {0x6C,0x6C,0xFE,0x6C,0xFE,0x6C,0x6C,0x00}, // '#'
    {0x18,0x3E,0x60,0x3C,0x06,0x7C,0x18,0x00}, // '$'
    {0x00,0xC6,0xCC,0x18,0x30,0x66,0xC6,0x00}, // '%'
    {0x38,0x6C,0x38,0x76,0xDC,0xCC,0x76,0x00}, // '&'
    {0x18,0x18,0x30,0x00,0x00,0x00,0x00,0x00}, // '''
    {0x0C,0x18,0x30,0x30,0x30,0x18,0x0C,0x00}, // '('
    {0x30,0x18,0x0C,0x0C,0x0C,0x18,0x30,0x00}, // ')'
    {0x00,0x66,0x3C,0xFF,0x3C,0x66,0x00,0x00}, // '*'
    {0x00,0x18,0x18,0x7E,0x18,0x18,0x00,0x00}, // '+'
    {0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x30}, // ','
    {0x00,0x00,0x00,0x7E,0x00,0x00,0x00,0x00}, // '-'
    {0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x00}, // '.'
    {0x06,0x0C,0x18,0x30,0x60,0xC0,0x80,0x00}, // '/'
    {0x7C,0xC6,0xCE,0xDE,0xF6,0xE6,0x7C,0x00}, // '0'
    {0x18,0x38,0x18,0x18,0x18,0x18,0x7E,0x00}, // '1'
    {0x7C,0xC6,0x06,0x1C,0x70,0xC0,0xFE,0x00}, // '2'
    {0x7C,0xC6,0x06,0x3C,0x06,0xC6,0x7C,0x00}, // '3'
    {0x0C,0x1C,0x3C,0x6C,0xFE,0x0C,0x0C,0x00}, // '4'
    {0xFE,0xC0,0xFC,0x06,0x06,0xC6,0x7C,0x00}, // '5'
    {0x38,0x60,0xC0,0xFC,0xC6,0xC6,0x7C,0x00}, // '6'
    {0xFE,0xC6,0x0C,0x18,0x30,0x30,0x30,0x00}, // '7'
    {0x7C,0xC6,0xC6,0x7C,0xC6,0xC6,0x7C,0x00}, // '8'
    {0x7C,0xC6,0xC6,0x7E,0x06,0x0C,0x78,0x00}, // '9'
    {0x00,0x18,0x18,0x00,0x00,0x18,0x18,0x00}, // ':'
    {0x00,0x18,0x18,0x00,0x00,0x18,0x18,0x30}, // ';'
    {0x0C,0x18,0x30,0x60,0x30,0x18,0x0C,0x00}, // '<'
    {0x00,0x00,0x7E,0x00,0x7E,0x00,0x00,0x00}, // '='
    {0x30,0x18,0x0C,0x06,0x0C,0x18,0x30,0x00}, // '>'
    {0x7C,0xC6,0x0C,0x18,0x18,0x00,0x18,0x00}, // '?'
    {0x7C,0xC6,0xDE,0xDE,0xDC,0xC0,0x7C,0x00}, // '@'
    {0x38,0x6C,0xC6,0xFE,0xC6,0xC6,0xC6,0x00}, // 'A'
    {0xFC,0x66,0x66,0x7C,0x66,0x66,0xFC,0x00}, // 'B'
    {0x3C,0x66,0xC0,0xC0,0xC0,0x66,0x3C,0x00}, // 'C'
    {0xF8,0x6C,0x66,0x66,0x66,0x6C,0xF8,0x00}, // 'D'
    {0xFE,0x62,0x68,0x78,0x68,0x62,0xFE,0x00}, // 'E'
    {0xFE,0x62,0x68,0x78,0x68,0x60,0xF0,0x00}, // 'F'
    {0x3C,0x66,0xC0,0xCE,0xC6,0x66,0x3E,0x00}, // 'G'
    {0xC6,0xC6,0xC6,0xFE,0xC6,0xC6,0xC6,0x00}, // 'H'
    {0x3C,0x18,0x18,0x18,0x18,0x18,0x3C,0x00}, // 'I'
    {0x1E,0x0C,0x0C,0x0C,0xCC,0xCC,0x78,0x00}, // 'J'
    {0xE6,0x66,0x6C,0x78,0x6C,0x66,0xE6,0x00}, // 'K'
    {0xF0,0x60,0x60,0x60,0x62,0x66,0xFE,0x00}, // 'L'
    {0xC6,0xEE,0xFE,0xFE,0xD6,0xC6,0xC6,0x00}, // 'M'
    {0xC6,0xE6,0xF6,0xDE,0xCE,0xC6,0xC6,0x00}, // 'N'
    {0x7C,0xC6,0xC6,0xC6,0xC6,0xC6,0x7C,0x00}, // 'O'
    {0xFC,0x66,0x66,0x7C,0x60,0x60,0xF0,0x00}, // 'P'
    {0x7C,0xC6,0xC6,0xC6,0xD6,0xDE,0x7C,0x06}, // 'Q'
    {0xFC,0x66,0x66,0x7C,0x6C,0x66,0xE6,0x00}, // 'R'
    {0x7C,0xC6,0xE0,0x78,0x0E,0xC6,0x7C,0x00}, // 'S'
    {0x7E,0x5A,0x18,0x18,0x18,0x18,0x3C,0x00}, // 'T'
    {0xC6,0xC6,0xC6,0xC6,0xC6,0xC6,0x7C,0x00}, // 'U'
    {0xC6,0xC6,0xC6,0xC6,0x6C,0x38,0x10,0x00}, // 'V'
    {0xC6,0xC6,0xD6,0xFE,0xFE,0xEE,0xC6,0x00}, // 'W'
    {0xC6,0x6C,0x38,0x38,0x6C,0xC6,0xC6,0x00}, // 'X'
    {0x66,0x66,0x66,0x3C,0x18,0x18,0x3C,0x00}, // 'Y'
    {0xFE,0xC6,0x8C,0x18,0x32,0x66,0xFE,0x00}, // 'Z'
    {0x3C,0x30,0x30,0x30,0x30,0x30,0x3C,0x00}, // '['
    {0xC0,0x60,0x30,0x18,0x0C,0x06,0x02,0x00}, // '\'
    {0x3C,0x0C,0x0C,0x0C,0x0C,0x0C,0x3C,0x00}, // ']'
    {0x10,0x38,0x6C,0xC6,0x00,0x00,0x00,0x00}, // '^'
    {0x00,0x00,0x00,0x00,0x00,0x00,0xFF,0x00}, // '_'
    {0x30,0x18,0x0C,0x00,0x00,0x00,0x00,0x00}, // '`'
    {0x00,0x00,0x78,0x0C,0x7C,0xCC,0x76,0x00}, // 'a'
    {0xE0,0x60,0x7C,0x66,0x66,0x66,0xDC,0x00}, // 'b'
    {0x00,0x00,0x7C,0xC6,0xC0,0xC6,0x7C,0x00}, // 'c'
    {0x1C,0x0C,0x7C,0xCC,0xCC,0xCC,0x76,0x00}, // 'd'
    {0x00,0x00,0x7C,0xC6,0xFE,0xC0,0x7C,0x00}, // 'e'
    {0x38,0x6C,0x60,0xF0,0x60,0x60,0xF0,0x00}, // 'f'
    {0x00,0x00,0x76,0xCC,0xCC,0x7C,0x0C,0xF8}, // 'g'
    {0xE0,0x60,0x6C,0x76,0x66,0x66,0xE6,0x00}, // 'h'
    {0x18,0x00,0x38,0x18,0x18,0x18,0x3C,0x00}, // 'i'
    {0x06,0x00,0x06,0x06,0x06,0x66,0x66,0x3C}, // 'j'
    {0xE0,0x60,0x66,0x6C,0x78,0x6C,0xE6,0x00}, // 'k'
    {0x38,0x18,0x18,0x18,0x18,0x18,0x3C,0x00}, // 'l'
    {0x00,0x00,0xEC,0xFE,0xD6,0xD6,0xC6,0x00}, // 'm'
    {0x00,0x00,0xDC,0x66,0x66,0x66,0x66,0x00}, // 'n'
    {0x00,0x00,0x7C,0xC6,0xC6,0xC6,0x7C,0x00}, // 'o'
    {0x00,0x00,0xDC,0x66,0x66,0x7C,0x60,0xF0}, // 'p'
    {0x00,0x00,0x76,0xCC,0xCC,0x7C,0x0C,0x1E}, // 'q'
    {0x00,0x00,0xDC,0x76,0x60,0x60,0xF0,0x00}, // 'r'
    {0x00,0x00,0x7C,0xC0,0x7C,0x06,0xFC,0x00}, // 's'
    {0x30,0x30,0xFC,0x30,0x30,0x36,0x1C,0x00}, // 't'
    {0x00,0x00,0xCC,0xCC,0xCC,0xCC,0x76,0x00}, // 'u'
    {0x00,0x00,0xC6,0xC6,0xC6,0x6C,0x38,0x00}, // 'v'
    {0x00,0x00,0xC6,0xD6,0xD6,0xFE,0x6C,0x00}, // 'w'
    {0x00,0x00,0xC6,0x6C,0x38,0x6C,0xC6,0x00}, // 'x'
    {0x00,0x00,0xC6,0xC6,0xC6,0x7E,0x06,0x7C}, // 'y'
    {0x00,0x00,0xFE,0x8C,0x18,0x32,0xFE,0x00}, // 'z'
    {0x0E,0x18,0x18,0x70,0x18,0x18,0x0E,0x00}, // '{'
    {0x18,0x18,0x18,0x00,0x18,0x18,0x18,0x00}, // '|'
    {0x70,0x18,0x18,0x0E,0x18,0x18,0x70,0x00}, // '}'
    {0x76,0xDC,0x00,0x00,0x00,0x00,0x00,0x00}, // '~'
};

[[nodiscard]] volatile u8* early_gop_bytes() noexcept {
    if (!g_early_gop_valid) return nullptr;
    const u64 va = mmu_is_active()
                       ? (kHhdmOffset + g_early_gop_fb.phys_base)
                       : g_early_gop_fb.phys_base;
    return reinterpret_cast<volatile u8*>(as<usize>(va));
}

void early_gop_fill_rect(u32 x0, u32 y0, u32 w, u32 h, u32 color) noexcept {
    volatile u8* base = early_gop_bytes();
    if (!base) return;
    const u32 fb_w = g_early_gop_fb.width;
    const u32 fb_h = g_early_gop_fb.height;
    if (x0 >= fb_w || y0 >= fb_h) return;
    const u32 x1 = ((x0 + w) < fb_w) ? (x0 + w) : fb_w;
    const u32 y1 = ((y0 + h) < fb_h) ? (y0 + h) : fb_h;
    const usize pitch = as<usize>(g_early_gop_fb.pitch_bytes);
    for (u32 y = y0; y < y1; ++y) {
        auto* row = reinterpret_cast<volatile u32*>(base + as<usize>(y) * pitch);
        for (u32 x = x0; x < x1; ++x) {
            row[x] = color;
        }
    }
}

void early_gop_draw_text(u32 x0, u32 y0, StringRef text, u32 fg, u32 bg, u32 scale) noexcept;

void early_gop_draw_breadcrumb(StringRef label) noexcept {
    if (!g_early_gop_valid || g_panic_rendered || g_early_gop_fb.width < 64u || g_early_gop_fb.height < 28u) {
        return;
    }
    const u32 bg = g_early_gop_fb.encode_rgb(0x0Fu, 0x17u, 0x2Au);
    const u32 fg = g_early_gop_fb.encode_rgb(0xF8u, 0xFAu, 0xFCu);
    const u32 w = (g_early_gop_fb.width < 560u) ? g_early_gop_fb.width : 560u;
    early_gop_fill_rect(0u, 4u, w, 20u, bg);
    early_gop_draw_text(8u, 10u, label, fg, bg, 1u);
}

void early_gop_draw_stage(u32 stage_1_to_8) noexcept {
    if (!g_early_gop_valid || g_early_gop_fb.width < 16u || g_early_gop_fb.height < 8u) return;
    constexpr u32 kTotalStages = 8u;
    const u32 seg_w = g_early_gop_fb.width / kTotalStages;
    const u32 lit = (stage_1_to_8 >= kTotalStages)
                        ? g_early_gop_fb.encode_rgb(0x22u, 0xC5u, 0x5Eu)
                        : g_early_gop_fb.encode_rgb(0x38u, 0xBDu, 0xF8u);
    const u32 dim = g_early_gop_fb.encode_rgb(0x1Eu, 0x29u, 0x3Bu);
    for (u32 s = 0u; s < kTotalStages; ++s) {
        const u32 x0 = s * seg_w;
        const u32 w = (s + 1u == kTotalStages) ? (g_early_gop_fb.width - x0) : (seg_w > 2u ? seg_w - 2u : seg_w);
        early_gop_fill_rect(x0, 0u, w, 4u, (s < stage_1_to_8) ? lit : dim);
    }
    static constexpr StringRef kLabels[8] = {
        "[1/8] UEFI GOP",
        "[2/8] ACPI & Stall",
        "[3/8] ExitBootServices",
        "[4/8] GDT/IDT & Pages",
        "[5/8] MMU CR3 Active",
        "[6/8] Ctors & VT-d",
        "[7/8] SMP Online",
        "[8/8] Kernel Main",
    };
    if (stage_1_to_8 >= 1u && stage_1_to_8 <= 8u) {
        early_gop_draw_breadcrumb(kLabels[stage_1_to_8 - 1u]);
    }
}

void early_gop_draw_char(u32 x0, u32 y0, char ch, u32 fg, u32 bg, u32 scale) noexcept {
    volatile u8* base = early_gop_bytes();
    if (!base) return;
    const u8 code = (ch >= 0x20 && ch <= 0x7E) ? as<u8>(ch - 0x20) : 0u;
    const u8* rows = kPanicFont8x8[code];
    const usize pitch = as<usize>(g_early_gop_fb.pitch_bytes);
    for (u32 ry = 0u; ry < 8u; ++ry) {
        const u8 bits = rows[ry];
        for (u32 rx = 0u; rx < 8u; ++rx) {
            const u32 color = ((bits & (u8{0x80u} >> rx)) != 0u) ? fg : bg;
            for (u32 sy = 0u; sy < scale; ++sy) {
                const u32 py = y0 + ry * scale + sy;
                if (py >= g_early_gop_fb.height) continue;
                auto* row = reinterpret_cast<volatile u32*>(base + as<usize>(py) * pitch);
                for (u32 sx = 0u; sx < scale; ++sx) {
                    const u32 px = x0 + rx * scale + sx;
                    if (px < g_early_gop_fb.width) {
                        row[px] = color;
                    }
                }
            }
        }
    }
}

void early_gop_draw_text(u32 x0, u32 y0, StringRef text, u32 fg, u32 bg, u32 scale) noexcept {
    if (!g_early_gop_valid || scale == 0u) return;
    const u32 step = 8u * scale;
    u32 x = x0;
    for (usize i = 0u; i < text.size(); ++i) {
        if (x + step > g_early_gop_fb.width) break;
        const char c = text[i];
        if (c == '\r' || c == '\n') break;
        early_gop_draw_char(x, y0, c, fg, bg, scale);
        x += step;
    }
}

void quiesce_intel_vtd_dmar() noexcept {
    for (u32 i = 0u; i < g_acpi_info.dmar_drhd_count && i < AcpiInfo::kMaxDmarUnits; ++i) {
        const u64 drhd_pa = g_acpi_info.dmar_drhd_phys[i];
        if (drhd_pa == 0u) continue;
        keel::discard(x86_64_ensure_mmio_uc(drhd_pa, kPageSize));
        auto* regs = static_cast<volatile u32*>(phys_to_virt(drhd_pa));
        if (!regs) continue;
        const u32 gsts = regs[0x1Cu / 4u];
        if (gsts == 0xFFFFFFFFu) continue;

        // Disable Intel VT-d Protected Memory Regions (PMEN) if firmware left Pre-Boot DMA Protection on.
        const u32 pmen = regs[0x64u / 4u];
        if ((pmen & (1u << 31)) != 0u) {
            regs[0x64u / 4u] = 0u;
            for (u32 spin = 0u; spin < 100000u && (regs[0x64u / 4u] & 1u) != 0u; ++spin) {
                cpu_relax();
            }
        }

        // Disable DMA translation (TES, bit 31) and Interrupt Remapping (IRES, bit 25) cleanly.
        constexpr u32 kGstsActiveMask = (1u << 31) | (1u << 25);
        if ((gsts & kGstsActiveMask) != 0u) {
            const u32 cmd_state = gsts & 0x96FFFFFFu; // Clear one-shot command bits per VT-d §11.4.4.
            regs[0x18u / 4u] = cmd_state & ~kGstsActiveMask;
            for (u32 spin = 0u; spin < 200000u && (regs[0x1Cu / 4u] & kGstsActiveMask) != 0u; ++spin) {
                cpu_relax();
            }
        }
    }
}

} // namespace

const AcpiInfo& x86_64_acpi_info() noexcept { return g_acpi_info; }

BootNextStatus x86_64_efi_query_boot_next() noexcept {
    BootNextStatus out{};
    out.supported = (g_efi_rt != nullptr && g_efi_rt->get_variable != nullptr);
    out.has_boot_current = g_has_boot_current;
    out.boot_current = g_boot_current;
    if (!out.supported) {
        return out;
    }
    u16 val = 0u;
    u64 est = 0u;
    run_efi_rt_op_on_bsp(1u, 0u, val, est);
    out.last_efi_status = est;
    if (est == as<u64>(kEfiSuccess)) {
        out.has_boot_next = true;
        out.boot_next = val;
    }
    return out;
}

Error x86_64_efi_arm_boot_next_self(u64* out_status) noexcept {
    if (out_status) *out_status = (u64{1} << 63) | 3u;
    if (!g_efi_rt || !g_efi_rt->set_variable || !g_has_boot_current) {
        return Error{ErrorCode::NotSupported, 0};
    }
    u16 dummy = 0u;
    u64 est = 0u;
    run_efi_rt_op_on_bsp(2u, g_boot_current, dummy, est);
    if (out_status) *out_status = est;
    return (est == as<u64>(kEfiSuccess)) ? Error::ok() : Error{ErrorCode::IoError, as<i32>(est & 0xFFu)};
}

Error x86_64_efi_clear_boot_next(u64* out_status) noexcept {
    if (out_status) *out_status = (u64{1} << 63) | 3u;
    if (!g_efi_rt || !g_efi_rt->set_variable) {
        return Error{ErrorCode::NotSupported, 0};
    }
    u16 dummy = 0u;
    u64 est = 0u;
    run_efi_rt_op_on_bsp(3u, 0u, dummy, est);
    if (out_status) *out_status = est;
    if (est == as<u64>(kEfiSuccess) || est == as<u64>(kEfiNotFound)) {
        return Error::ok();
    }
    return Error{ErrorCode::IoError, as<i32>(est & 0xFFu)};
}

void x86_64_efi_try_warm_reset() noexcept {
    if (!g_efi_rt || !g_efi_rt->reset_system) {
        return;
    }
    u16 dummy = 0u;
    u64 est = 0u;
    run_efi_rt_op_on_bsp(4u, 0u, dummy, est);
}

void x86_64_boot_breadcrumb(StringRef label) noexcept {
    early_gop_draw_breadcrumb(label);
}

StringRef boot_cmdline() noexcept { return g_boot_cmdline.as_ref(); }

void console_write(StringRef text) noexcept {
    console_log_append(text);
    for (usize i = 0u; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '\n') {
            serial_put_char('\r');
        }
        serial_put_char(c);
    }
}

u64 monotonic_ticks() noexcept {
    u32 lo = 0u;
    u32 hi = 0u;
    asm volatile(
        "lfence\n"
        "rdtsc\n"
        : "=a"(lo), "=d"(hi)
        :
        : "memory"
    );
    return as<u64>(lo) | (as<u64>(hi) << 32);
}

u64 monotonic_freq_hz() noexcept { return g_tsc_freq_hz; }

Error hw_random_bytes(MutByteRef out) noexcept {
    if (out.empty()) return Error::ok();
    u32 eax = 0u, ebx = 0u, ecx = 0u, edx = 0u;
    cpuid(1u, 0u, eax, ebx, ecx, edx);
    if ((ecx & (1u << 30)) == 0u) {
        return Error{ErrorCode::NotSupported, 0};
    }
    usize pos = 0u;
    while (pos < out.size()) {
        u64 val = 0u;
        if (!try_rdrand64(val)) {
            return Error{ErrorCode::IoError, 0};
        }
        const usize take = ((out.size() - pos) < 8u) ? (out.size() - pos) : 8u;
        mem_copy(out.data() + pos, &val, take);
        pos += take;
    }
    return Error::ok();
}

[[noreturn]] void halt_forever() noexcept {
    asm volatile("cli");
    for (;;) {
        asm volatile("hlt");
    }
}

void x86_64_render_panic_screen(StringRef headline) noexcept {
    if (!g_early_gop_valid || g_panic_rendered) return;
    g_panic_rendered = true;

    const u32 bg = g_early_gop_fb.encode_rgb(0x28u, 0x0Au, 0x10u);
    const u32 bar = g_early_gop_fb.encode_rgb(0x5Cu, 0x14u, 0x20u);
    const u32 amber = g_early_gop_fb.encode_rgb(0xFBu, 0xBFu, 0x24u);
    const u32 white = g_early_gop_fb.encode_rgb(0xF8u, 0xFAu, 0xFCu);
    const u32 cyan = g_early_gop_fb.encode_rgb(0x67u, 0xE8u, 0xF9u);
    const u32 gray = g_early_gop_fb.encode_rgb(0xE2u, 0xE8u, 0xF0u);

    early_gop_fill_rect(0u, 0u, g_early_gop_fb.width, g_early_gop_fb.height, bg);
    early_gop_fill_rect(0u, 0u, g_early_gop_fb.width, 44u, bar);

    const u32 scale = (g_early_gop_fb.width >= 1024u) ? 2u : 1u;
    const u32 line_h = 8u * scale + 6u;
    const u32 pad_x = 16u;
    u32 y = 14u;

    early_gop_draw_text(pad_x, y, "CMDECK x86_64 HARDWARE DIAGNOSTIC HALT", amber, bar, scale);
    y = 56u;
    early_gop_draw_text(pad_x, y, headline, white, bg, scale);
    y += line_h;

    char base_buf[96]{};
    const usize bn = format_buf(base_buf, sizeof(base_buf), "image_base=0x{:x} (RVA = rip - image_base)", g_early_pe_base);
    early_gop_draw_text(pad_x, y, StringRef(base_buf, bn), cyan, bg, scale);
    y += line_h + 6u;

    const u32 log_scale = (g_early_gop_fb.width >= 1600u) ? 2u : 1u;
    const u32 log_line_h = 8u * log_scale + 4u;
    const u32 max_lines = (y < g_early_gop_fb.height) ? ((g_early_gop_fb.height - y) / log_line_h) : 0u;
    if (max_lines == 0u) return;

    static char log_tail[4096]{};
    const u64 end_seq = console_log_write_seq();
    const u64 since = (end_seq > sizeof(log_tail)) ? (end_seq - sizeof(log_tail)) : 0u;
    u64 start_seq = 0u;
    u64 next_seq = 0u;
    const usize n = console_log_read_since(since, MutArrayRef<char>(log_tail, sizeof(log_tail)), start_seq, next_seq);
    if (n == 0u) return;

    // Collect line spans and show the last `max_lines` lines.
    usize line_starts[64]{};
    usize line_lens[64]{};
    usize line_cnt = 0u;
    usize ls = 0u;
    for (usize i = 0u; i <= n && line_cnt < 64u; ++i) {
        if (i == n || log_tail[i] == '\n') {
            if (i > ls) {
                line_starts[line_cnt] = ls;
                line_lens[line_cnt] = i - ls;
                ++line_cnt;
            }
            ls = i + 1u;
        }
    }
    const usize first_line = (line_cnt > as<usize>(max_lines)) ? (line_cnt - as<usize>(max_lines)) : 0u;
    for (usize i = first_line; i < line_cnt && y + log_line_h <= g_early_gop_fb.height; ++i) {
        early_gop_draw_text(pad_x, y, StringRef(log_tail + line_starts[i], line_lens[i]), gray, bg, log_scale);
        y += log_line_h;
    }
}

[[noreturn]] void qemu_exit(bool success) noexcept {
    // Only poke QEMU's isa-debug-exit port when running under a hypervisor.
    if (is_hypervisor_present()) {
        // isa-debug-exit exits QEMU with `(val << 1) | 1`: 0x10 -> 33, 0x11 -> 35.
        outl(kDebugExitPort, success ? 0x10u : 0x11u);
    }
    // On real physical hardware, NEVER reboot silently — show the diagnostic screen and halt.
    // Explicit remote `sys.reboot` calls `system_reboot()` directly.
    if (!is_hypervisor_present()) {
        x86_64_render_panic_screen(
            success ? "KERNEL EXITED (halted on bare metal)"
                    : "FATAL: early kernel abort (see log below)"
        );
        halt_forever();
    }
    // On real hardware clean shutdown/exit (or if hypervisor exit returned), use ACPI FADT ResetReg then PCI 0xCF9.
    if (g_acpi_valid && g_acpi_info.has_reset_reg) {
        if (g_acpi_info.reset_reg_space == 1u) {
            outb(as<u16>(g_acpi_info.reset_reg_addr), g_acpi_info.reset_value);
        } else if (g_acpi_info.reset_reg_space == 0u) {
            volatile u8* reg = static_cast<volatile u8*>(phys_to_virt(g_acpi_info.reset_reg_addr));
            if (reg) {
                *reg = g_acpi_info.reset_value;
            }
        }
    }
    outb(kPciResetPort, 0x06u);
    halt_forever();
}

} // namespace cmdeck

extern "C" keel::usize EFIAPI efi_main(void* image_handle, void* system_table_ptr) noexcept {
    cmdeck::serial_init();
    cmdeck::console_write("[CMDECK] UEFI x86_64 entry reached\n");

    auto* st = static_cast<cmdeck::EfiSystemTable*>(system_table_ptr);
    if (!st || !st->boot_services) {
        cmdeck::console_write("[CMDECK] FATAL: invalid UEFI SystemTable\n");
        cmdeck::qemu_exit(false);
    }
    auto* bs = st->boot_services;
    // Disarm UEFI boot watchdog timer immediately so InsydeH2O/EC never resets during bring-up.
    if (bs->set_watchdog_timer != nullptr) {
        keel::discard(bs->set_watchdog_timer(0u, 0u, 0u, nullptr));
    }

    // 1. Discover ACPI RSDP from UEFI Configuration Table and capture read-only BootCurrent.
    if (st->runtime_services) {
        auto* rt = static_cast<cmdeck::EfiRuntimeServices*>(st->runtime_services);
        if (rt->hdr.signature == cmdeck::kEfiRuntimeServicesSig && rt->get_variable) {
            cmdeck::g_efi_rt = rt;
            static constexpr keel::u16 kBootCurrentName[] = {
                u'B', u'o', u'o', u't', u'C', u'u', u'r', u'r', u'e', u'n', u't', u'\0'
            };
            keel::u16 bc = 0u;
            keel::usize bc_sz = sizeof(bc);
            keel::u32 bc_attr = 0u;
            if (rt->get_variable(kBootCurrentName, &cmdeck::kEfiGlobalVariableGuid, &bc_attr, &bc_sz, &bc) == cmdeck::kEfiSuccess &&
                bc_sz == sizeof(keel::u16)) {
                cmdeck::g_boot_current = bc;
                cmdeck::g_has_boot_current = true;
            }
        }
    }
    keel::u64 rsdp_phys = 0u;
    if (st->configuration_table) {
        for (keel::usize i = 0u; i < st->number_of_table_entries; ++i) {
            const auto& entry = st->configuration_table[i];
            if (entry.vendor_guid.equals(cmdeck::kAcpi20Guid) && entry.vendor_table) {
                rsdp_phys = reinterpret_cast<keel::u64>(entry.vendor_table);
                break;
            }
            if (entry.vendor_guid.equals(cmdeck::kAcpi10Guid) && entry.vendor_table && rsdp_phys == 0u) {
                rsdp_phys = reinterpret_cast<keel::u64>(entry.vendor_table);
            }
        }
    }

    // 2. Query loaded PE image base/size for strict per-section W^X and collect boot command line.
    cmdeck::X86PeImageRange kernel_pe{};
    void* loaded_raw = nullptr;
    if (bs->handle_protocol(image_handle, &cmdeck::kLoadedImageGuid, &loaded_raw) == cmdeck::kEfiSuccess &&
        loaded_raw) {
        auto* loaded = static_cast<cmdeck::EfiLoadedImageProtocol*>(loaded_raw);
        if (loaded->image_base && loaded->image_size >= keel::as<keel::u64>(cmdeck::kPageSize)) {
            kernel_pe.image_base = reinterpret_cast<keel::u64>(loaded->image_base);
            kernel_pe.image_size = loaded->image_size;
            cmdeck::g_early_pe_base = kernel_pe.image_base;
        }
        if (loaded->load_options && loaded->load_options_size >= 2u) {
            const auto* wchars = static_cast<const keel::u16*>(loaded->load_options);
            const keel::usize nchars = keel::as<keel::usize>(loaded->load_options_size) / 2u;
            for (keel::usize i = 0u; i < nchars && cmdeck::g_boot_cmdline.size() < 255u; ++i) {
                const keel::u16 ch = wchars[i];
                if (ch == 0u) break;
                if (ch >= 0x20u && ch <= 0x7Eu) {
                    const char c = keel::as<char>(ch);
                    cmdeck::g_boot_cmdline.append(keel::StringRef(&c, 1u));
                }
            }
        }
        cmdeck::harvest_uefi_esp_cmdline_file(bs, loaded->device_handle);
    }
    cmdeck::harvest_smbios_oem_video_args(st);
    const cmdeck::BootVideoOverride vid_ov =
        cmdeck::parse_boot_video_cmdline(cmdeck::g_boot_cmdline.as_ref());

    // 2b. Query UEFI EDID (real bare-metal display native resolution and physical mm).
    cmdeck::EdidInfo uefi_edid{};
    void* edid_raw = nullptr;
    if (bs->locate_protocol(&cmdeck::kEdidActiveGuid, nullptr, &edid_raw) != cmdeck::kEfiSuccess || !edid_raw) {
        keel::discard(bs->locate_protocol(&cmdeck::kEdidDiscoveredGuid, nullptr, &edid_raw));
    }
    if (edid_raw) {
        auto* edid_proto = static_cast<cmdeck::EfiEdidProtocol*>(edid_raw);
        if (edid_proto->edid && edid_proto->size_of_edid >= 128u) {
            auto er = cmdeck::parse_edid(keel::ByteRef(edid_proto->edid, keel::as<keel::usize>(edid_proto->size_of_edid)));
            if (er.is_ok()) {
                uefi_edid = er.value();
            }
        }
    }

    // 3. Query GOP framebuffer metadata (optional under -display none), upgrading to native 1:1 desktop mode.
    cmdeck::FramebufferInfo fb_info{};
    bool has_gop = false;
    void* gop_raw = nullptr;
    if (bs->locate_protocol(&cmdeck::kGopGuid, nullptr, &gop_raw) == cmdeck::kEfiSuccess && gop_raw) {
        auto* gop = static_cast<cmdeck::EfiGraphicsOutputProtocol*>(gop_raw);
        if (gop->mode && gop->mode->info && gop->mode->info->pixel_format <= 2u &&
            gop->query_mode && gop->set_mode && gop->mode->max_mode > 0u) {
            const keel::u32 want_w = vid_ov.has_resolution
                ? vid_ov.width
                : ((uefi_edid.preferred_width >= 640u && uefi_edid.preferred_height >= 480u)
                       ? uefi_edid.preferred_width
                       : 0u);
            const keel::u32 want_h = vid_ov.has_resolution
                ? vid_ov.height
                : ((uefi_edid.preferred_width >= 640u && uefi_edid.preferred_height >= 480u)
                       ? uefi_edid.preferred_height
                       : 0u);
            const keel::u32 cur_w = gop->mode->info->horizontal_resolution;
            const keel::u32 cur_h = gop->mode->info->vertical_resolution;

            if (want_w > 0u && want_h > 0u) {
                if (cur_w != want_w || cur_h != want_h) {
                    for (keel::u32 m = 0u; m < gop->mode->max_mode; ++m) {
                        keel::usize info_sz = 0u;
                        cmdeck::EfiGraphicsOutputModeInformation* minfo = nullptr;
                        if (gop->query_mode(gop, m, &info_sz, &minfo) != cmdeck::kEfiSuccess || !minfo) {
                            continue;
                        }
                        if (minfo->pixel_format <= 2u &&
                            minfo->horizontal_resolution == want_w &&
                            minfo->vertical_resolution == want_h) {
                            if (m != gop->mode->mode) {
                                keel::discard(gop->set_mode(gop, m));
                            }
                            break;
                        }
                    }
                }
            } else if (cur_w < 1024u) {
                keel::u64 best_score = 0u;
                keel::u32 best_mode = gop->mode->mode;
                for (keel::u32 m = 0u; m < gop->mode->max_mode; ++m) {
                    keel::usize info_sz = 0u;
                    cmdeck::EfiGraphicsOutputModeInformation* minfo = nullptr;
                    if (gop->query_mode(gop, m, &info_sz, &minfo) != cmdeck::kEfiSuccess || !minfo) {
                        continue;
                    }
                    if (minfo->pixel_format > 2u) {
                        continue;
                    }
                    const keel::u32 mw = minfo->horizontal_resolution;
                    const keel::u32 mh = minfo->vertical_resolution;
                    if (mw < 1024u || mh < 600u || mw > 3840u || mh > 2400u) {
                        continue;
                    }
                    const keel::u64 bonus = (mw >= 1280u && mh >= 720u) ? 100000000ULL : 0ULL;
                    const keel::u64 sc = bonus + keel::as<keel::u64>(mw) * keel::as<keel::u64>(mh);
                    if (sc > best_score) {
                        best_score = sc;
                        best_mode = m;
                    }
                }
                if (best_score > 0u && best_mode != gop->mode->mode) {
                    keel::discard(gop->set_mode(gop, best_mode));
                }
            }
        }
        if (gop->mode && gop->mode->info && gop->mode->frame_buffer_base != 0u) {
            const auto* info = gop->mode->info;
            fb_info.phys_base = gop->mode->frame_buffer_base;
            fb_info.width = info->horizontal_resolution;
            fb_info.height = info->vertical_resolution;
            fb_info.pitch_bytes = info->pixels_per_scan_line * 4u;
            if (uefi_edid.preferred_width == fb_info.width && uefi_edid.preferred_height == fb_info.height) {
                fb_info.width_mm = uefi_edid.width_mm;
                fb_info.height_mm = uefi_edid.height_mm;
            }
            fb_info.dpi_hint = (vid_ov.dpi > 0u)
                ? vid_ov.dpi
                : ((uefi_edid.preferred_width == fb_info.width && uefi_edid.preferred_height == fb_info.height)
                       ? uefi_edid.computed_dpi()
                       : 0u);
            if (info->pixel_format == 0u) {
                fb_info.format = cmdeck::PixelFormat::Rgba8888;
            } else if (info->pixel_format == 1u) {
                fb_info.format = cmdeck::PixelFormat::Bgra8888;
            } else if (info->pixel_format == 2u) {
                keel::discard(fb_info.configure_bitmasks(
                    info->pixel_bitmask[0], info->pixel_bitmask[1],
                    info->pixel_bitmask[2], info->pixel_bitmask[3]));
            } else {
                // PixelBltOnly (>= 3) has no linear framebuffer base.
                fb_info.format = cmdeck::PixelFormat::Unknown;
            }
            has_gop = fb_info.is_valid();
            if (has_gop) {
                cmdeck::g_early_gop_fb = fb_info;
                cmdeck::g_early_gop_valid = true;
                cmdeck::early_gop_draw_stage(1u);
            }
        }
    }

    // 4. Allocate contiguous physical region (< 4 GiB) for the 8 MiB early bootstrap slab pool,
    //    a 2 MiB EfiLoaderData pool for bootstrap page tables (always RW in UEFI CR3),
    //    plus a 4 KiB AP trampoline page below 640 KiB.
    cmdeck::EfiPhysicalAddress alloc_base = 0xFFFFFFFFULL;
    if (bs->allocate_pages(cmdeck::kAllocateMaxAddress,
                           cmdeck::kEfiLoaderData,
                           cmdeck::kBootHeapPages,
                           &alloc_base) != cmdeck::kEfiSuccess) {
        alloc_base = 0u;
        if (bs->allocate_pages(cmdeck::kAllocateAnyPages,
                               cmdeck::kEfiLoaderData,
                               cmdeck::kBootHeapPages,
                               &alloc_base) != cmdeck::kEfiSuccess) {
            cmdeck::console_write("[CMDECK] FATAL: UEFI AllocatePages failed\n");
            cmdeck::qemu_exit(false);
        }
    }

    constexpr keel::usize kBootPtPoolPages = 512u; // 2 MiB below 4 GiB for initial 4-level page tables
    cmdeck::EfiPhysicalAddress pt_pool_base = 0xFFFFFFFFULL;
    if (bs->allocate_pages(cmdeck::kAllocateMaxAddress,
                           cmdeck::kEfiLoaderData,
                           kBootPtPoolPages,
                           &pt_pool_base) != cmdeck::kEfiSuccess) {
        pt_pool_base = 0u;
    }

    cmdeck::EfiPhysicalAddress tramp_phys = 0x9FFFFULL;
    if (bs->allocate_pages(cmdeck::kAllocateMaxAddress,
                           cmdeck::kEfiLoaderData,
                           1u,
                           &tramp_phys) != cmdeck::kEfiSuccess) {
        tramp_phys = 0u;
    }
    cmdeck::x86_64_set_ap_trampoline_phys(tramp_phys);

    // 4b. Parse ACPI tables and calibrate TSC via BootServices->Stall BEFORE ExitBootServices
    //     while UEFI's full identity map covers EfiReservedMemoryType / ACPI regions safely.
    if (rsdp_phys != 0u) {
        const auto acpi_res = cmdeck::parse_acpi_tables(
            rsdp_phys,
            [](keel::u64 pa, keel::usize len) noexcept -> keel::ByteRef {
                return keel::ByteRef(reinterpret_cast<const keel::u8*>(keel::as<keel::usize>(pa)), len);
            }
        );
        if (acpi_res.is_ok()) {
            cmdeck::g_acpi_info = acpi_res.value();
            cmdeck::g_acpi_valid = true;
        }
    }
    if (bs->stall != nullptr) {
        const keel::u64 t0 = cmdeck::monotonic_ticks();
        const auto st_stall = bs->stall(25000u); // 25 ms = 1/40 s
        const keel::u64 t1 = cmdeck::monotonic_ticks();
        if (st_stall == cmdeck::kEfiSuccess && t1 > t0) {
            const keel::u64 est_hz = (t1 - t0) * 40ULL;
            if (est_hz >= 100000000ULL && est_hz <= 20000000000ULL) {
                cmdeck::g_uefi_stall_tsc_hz = est_hz;
            }
        }
    }

    cmdeck::early_gop_draw_stage(2u);

    // 5. Get memory map and call ExitBootServices.
    keel::usize map_entries = 0u;
    keel::usize map_desc_size = 0u;
    keel::u64 usable_ram_bytes = 0u;
    bool exited = false;
    for (keel::u32 attempt = 0u; attempt < 8u; ++attempt) {
        keel::usize map_size = sizeof(cmdeck::g_mem_map_buf);
        keel::usize map_key = 0u;
        keel::usize desc_size = 0u;
        keel::u32 desc_ver = 0u;
        const auto mstatus = bs->get_memory_map(
            &map_size,
            reinterpret_cast<cmdeck::EfiMemoryDescriptor*>(cmdeck::g_mem_map_buf),
            &map_key,
            &desc_size,
            &desc_ver
        );
        if (mstatus != cmdeck::kEfiSuccess || desc_size == 0u) {
            break;
        }
        map_entries = map_size / desc_size;
        map_desc_size = desc_size;
        usable_ram_bytes = 0u;
        for (keel::usize i = 0u; i < map_entries; ++i) {
            auto* desc = reinterpret_cast<const cmdeck::EfiMemoryDescriptor*>(
                cmdeck::g_mem_map_buf + i * desc_size
            );
            if (cmdeck::is_usable_ram_type(desc->type)) {
                const keel::u64 bytes = desc->number_of_pages * 4096ULL;
                usable_ram_bytes += bytes;
            }
        }
        if (bs->exit_boot_services(image_handle, map_key) == cmdeck::kEfiSuccess) {
            exited = true;
            break;
        }
    }

    if (!exited) {
        cmdeck::console_write("[CMDECK] FATAL: ExitBootServices failed\n");
        cmdeck::qemu_exit(false);
    }
    cmdeck::early_gop_draw_stage(3u);

    // 5. Install 64-bit GDT, TSS (IST1/IST2), and 256-entry IDT before switching CR3.
    cmdeck::x86_64_init_gdt_idt();
    // Initialize BSP CpuLocal (IA32_GS_BASE / IA32_KERNEL_GS_BASE) right after segment reloads.
    cmdeck::cpu_init_bsp(0u);

    // 6. Initialize early freestanding heap and harvest all usable physical RAM spans >= 1 MiB.
    cmdeck::freestanding_init_heap(reinterpret_cast<void*>(keel::as<keel::usize>(alloc_base)),
                                       cmdeck::kBootHeapBytes);

    keel::usize harvest_count = 0u;
    constexpr keel::u64 kMinHarvestPhys = 0x100000ULL; // Keep low 1 MiB BIOS/AP trampoline untouched
    for (keel::usize i = 0u; i < map_entries; ++i) {
        auto* desc = reinterpret_cast<const cmdeck::EfiMemoryDescriptor*>(
            cmdeck::g_mem_map_buf + i * map_desc_size
        );
        if (!cmdeck::is_harvestable_ram_type(desc->type) || desc->number_of_pages == 0u) {
            continue;
        }
        keel::u64 d_start = desc->physical_start;
        const keel::u64 d_bytes = desc->number_of_pages * 4096ULL;
        const keel::u64 d_end = (d_bytes > keel::Limits<keel::u64>::kMax - d_start)
                                    ? keel::Limits<keel::u64>::kMax
                                    : (d_start + d_bytes);
        if (d_end <= kMinHarvestPhys) continue;
        if (d_start < kMinHarvestPhys) d_start = kMinHarvestPhys;
        const keel::u64 seg_size = d_end - d_start;
        if (seg_size == 0u) continue;
        if (harvest_count < cmdeck::PageBitmapAllocator::kMaxRawRanges) {
            cmdeck::g_harvested_ranges[harvest_count++] = cmdeck::PhysRange{d_start, seg_size};
        } else {
            keel::usize min_idx = 0u;
            for (keel::usize j = 1u; j < cmdeck::PageBitmapAllocator::kMaxRawRanges; ++j) {
                if (cmdeck::g_harvested_ranges[j].size < cmdeck::g_harvested_ranges[min_idx].size) min_idx = j;
            }
            if (seg_size > cmdeck::g_harvested_ranges[min_idx].size) {
                cmdeck::g_harvested_ranges[min_idx] = cmdeck::PhysRange{d_start, seg_size};
            }
        }
    }

    const keel::Error err = cmdeck::g_boot_pages.init_spans(
        keel::ArrayRef<cmdeck::PhysRange>(cmdeck::g_harvested_ranges, harvest_count),
        keel::MutArrayRef<keel::u64>(cmdeck::g_boot_bitmap, cmdeck::kBootBitmapWords)
    );
    if (err.is_err()) {
        cmdeck::console_write("[CMDECK] FATAL: failed to initialize boot PageBitmapAllocator\n");
        cmdeck::qemu_exit(false);
    }

    // Defensively reserve low 1 MiB, early heap, PE image, AP trampoline, and live BSP UEFI stack.
    cmdeck::g_boot_pages.reserve_range(0u, kMinHarvestPhys);
    cmdeck::g_boot_pages.reserve_range(alloc_base, keel::as<keel::u64>(cmdeck::kBootHeapBytes));
    if (pt_pool_base != 0u) {
        cmdeck::g_boot_pages.reserve_range(pt_pool_base, keel::as<keel::u64>(kBootPtPoolPages * cmdeck::kPageSize));
    }
    if (kernel_pe.image_base != 0u && kernel_pe.image_size > 0u) {
        cmdeck::g_boot_pages.reserve_range(kernel_pe.image_base, kernel_pe.image_size);
    }
    if (tramp_phys != 0u) {
        cmdeck::g_boot_pages.reserve_range(tramp_phys, cmdeck::kPageSize);
    }
    {
        keel::u64 cur_rsp = 0u;
        asm volatile("mov %%rsp, %0" : "=r"(cur_rsp));
        const keel::u64 stack_guard_lo = (cur_rsp > (256ULL * 1024ULL)) ? (cur_rsp - 256ULL * 1024ULL) : 0u;
        cmdeck::g_boot_pages.reserve_range(stack_guard_lo, 512ULL * 1024ULL);
    }

    // 7. Switch to 4-level Higher-Half MMU (UEFI-accurate MMIO UC + HHDM + PE W^X + Null trap + CR0.WP + PAT WC).
    cmdeck::early_gop_draw_stage(4u);
    const cmdeck::X86EfiMemMapView mem_map_view{
        cmdeck::g_mem_map_buf,
        map_entries,
        map_desc_size,
    };
    cmdeck::X86BootPtPool boot_pt_pool{
        pt_pool_base,
        (pt_pool_base != 0u) ? kBootPtPoolPages : 0u,
        0u,
    };
    const keel::Error mmu_err = cmdeck::x86_64_init_mmu(
        cmdeck::g_boot_pages,
        mem_map_view,
        kernel_pe,
        has_gop ? &fb_info : nullptr,
        (pt_pool_base != 0u) ? &boot_pt_pool : nullptr
    );
    if (mmu_err.is_err()) {
        cmdeck::console_write("[CMDECK] FATAL: failed to initialize x86_64 4-level MMU\n");
        cmdeck::qemu_exit(false);
    }
    cmdeck::freestanding_bind_page_allocator(cmdeck::g_boot_pages);
    cmdeck::early_gop_draw_stage(5u);

    // 8. Initialize BSP hardware TLS (%gs:0x58 + IA32_FS_BASE) before global C++ constructors.
    const keel::Error tls_err = cmdeck::tls_init_early_bsp();
    if (tls_err.is_err()) {
        cmdeck::console_write("[CMDECK] FATAL: failed to initialize BSP TLS\n");
        cmdeck::qemu_exit(false);
    }

    // 9. Run global C++ constructors in .CRT$XCU after heap, page pool, MMU, and TLS are live.
    cmdeck::run_global_constructors();
    // Eagerly run .CRT$XDU dynamic thread_local initializers for the BSP thread.
    cmdeck::tls_run_current_thread_inits();

    // 9. Enforce UC MMIO on ACPI regions parsed before ExitBootServices (or fallback via HHDM)
    //    and calibrate TSC frequency.
    if (!cmdeck::g_acpi_valid && rsdp_phys != 0u) {
        const auto acpi_res = cmdeck::parse_acpi_tables(
            rsdp_phys,
            [](keel::u64 pa, keel::usize len) noexcept -> keel::ByteRef {
                return keel::ByteRef(static_cast<const keel::u8*>(cmdeck::phys_to_virt(pa)), len);
            }
        );
        if (acpi_res.is_ok()) {
            cmdeck::g_acpi_info = acpi_res.value();
            cmdeck::g_acpi_valid = true;
        }
    }
    if (cmdeck::g_acpi_valid) {
        keel::discard(cmdeck::x86_64_ensure_mmio_uc(cmdeck::g_acpi_info.hpet_phys, cmdeck::kPageSize));
        keel::discard(cmdeck::x86_64_ensure_mmio_uc(cmdeck::g_acpi_info.lapic_phys, cmdeck::kPageSize));
        keel::discard(cmdeck::x86_64_ensure_mmio_uc(cmdeck::g_acpi_info.ioapic_phys, cmdeck::kPageSize));
        if (cmdeck::g_acpi_info.has_reset_reg && cmdeck::g_acpi_info.reset_reg_space == 0u) {
            keel::discard(cmdeck::x86_64_ensure_mmio_uc(cmdeck::g_acpi_info.reset_reg_addr, cmdeck::kPageSize));
        }
        if (cmdeck::g_acpi_info.pcie_ecam_phys != 0u &&
            cmdeck::g_acpi_info.pcie_bus_end >= cmdeck::g_acpi_info.pcie_bus_start) {
            const keel::usize bus_count =
                keel::as<keel::usize>(keel::as<keel::u32>(cmdeck::g_acpi_info.pcie_bus_end -
                                                          cmdeck::g_acpi_info.pcie_bus_start) + 1u);
            keel::discard(cmdeck::x86_64_ensure_mmio_uc(
                cmdeck::g_acpi_info.pcie_ecam_phys,
                bus_count * (1024u * 1024u)
            ));
        }
    }
    cmdeck::quiesce_intel_vtd_dmar();
    cmdeck::calibrate_tsc_freq();
    cmdeck::early_gop_draw_stage(6u);

    // 10. Initialize Local APIC (disable legacy 8259 PIC), select BoardProfile, and start 1000 Hz periodic timer.
    cmdeck::early_gop_draw_breadcrumb("[6.1] LAPIC & IOAPIC");
    const keel::Error irq_err = cmdeck::irq_init_controller();
    if (irq_err.is_err()) {
        cmdeck::console_write("[CMDECK] FATAL: failed to initialize Local APIC\n");
        cmdeck::qemu_exit(false);
    }
    const cmdeck::BoardProfile& board = cmdeck::select_board_for_acpi(cmdeck::g_acpi_info);
    cmdeck::early_gop_draw_breadcrumb("[6.2] LAPIC Timer");
    const keel::Error tmr_err = cmdeck::timer_init_periodic(1000u);
    if (tmr_err.is_err()) {
        cmdeck::console_write("[CMDECK] FATAL: failed to start LAPIC timer\n");
        cmdeck::qemu_exit(false);
    }

    // 11. Bring up all secondary AP cores via INIT-SIPI-SIPI.
    cmdeck::early_gop_draw_breadcrumb("[6.3] SMP AP Bringup");
    const auto smp_res = cmdeck::smp_boot_secondary_cpus(cmdeck::g_boot_pages);
    const keel::u32 online_cpus = smp_res.is_ok() ? smp_res.value() : cmdeck::online_cpu_count();
    cmdeck::early_gop_draw_stage(7u);

    // 12. Initialize preemptive SMP scheduler across all online cores.
    cmdeck::early_gop_draw_breadcrumb("[7.1] Scheduler Init");
    const keel::Error sched_err = cmdeck::sched_init(cmdeck::g_boot_pages);
    if (sched_err.is_err()) {
        cmdeck::console_write("[CMDECK] FATAL: failed to initialize SMP scheduler\n");
        cmdeck::qemu_exit(false);
    }

    // 13. Initialize driver loader (.drv) and isolated user process subsystem (.app).
    cmdeck::drv_loader_init(cmdeck::g_boot_pages);
    cmdeck::process_subsystem_init(cmdeck::g_boot_pages);

    keel::println("[CMDECK] ExitBootServices ok: board={} map_entries={} ram_mib={} pool_pages={} spans={} gop={}",
                  board.name,
                  map_entries,
                  usable_ram_bytes / (1024ULL * 1024ULL),
                  cmdeck::g_boot_pages.total_pages(),
                  cmdeck::g_boot_pages.span_count(),
                  has_gop ? "yes" : "no");
    if (cmdeck::g_has_boot_current) {
        keel::println("[CMDECK-UEFI] BootCurrent=0x{:04x} (efi_rt={})",
                      cmdeck::g_boot_current,
                      cmdeck::g_efi_rt ? "yes" : "no");
    }
    keel::println("[CMDECK] ACPI: cpus={} online_cpus={} lapic=0x{:x} ecam=0x{:x} hpet=0x{:x} tsc_hz={}",
                  cmdeck::g_acpi_info.cpu_count,
                  online_cpus,
                  cmdeck::g_acpi_info.lapic_phys,
                  cmdeck::g_acpi_info.pcie_ecam_phys,
                  cmdeck::g_acpi_info.hpet_phys,
                  cmdeck::g_tsc_freq_hz);

    cmdeck::early_gop_draw_stage(8u);
    const keel::i32 rc = bare_kernel_main(cmdeck::g_boot_pages, has_gop ? &fb_info : nullptr);
    cmdeck::qemu_exit(rc == 0);
}
