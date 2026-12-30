#include "cmdeck/kernel/device_manager.h"

#if defined(KEEL_FREESTANDING)

#include "cmdeck/abi/extensions.h"
#include "cmdeck/kernel/acpi.h"
#include "cmdeck/kernel/arch.h"
#include "cmdeck/kernel/console_log.h"
#include "cmdeck/kernel/cpu.h"
#include "cmdeck/kernel/dma.h"
#include "cmdeck/kernel/exfat.h"
#include "cmdeck/kernel/fat32.h"
#include "cmdeck/kernel/fdt.h"
#include "cmdeck/kernel/driver_loader.h"
#include "cmdeck/kernel/mmu.h"
#include "cmdeck/kernel/net_stack.h"
#include "cmdeck/kernel/sched.h"
#include "cmdeck/kernel/smp.h"
#include "cmdeck/kernel/vfs.h"
#include "keel/format.h"
#include "keel/fs.h"
#include "keel/number.h"
#include "keel/time.h"

namespace cmdeck {
using namespace keel;

#if defined(__aarch64__)
const FdtSummary& aarch64_fdt_summary() noexcept;
inline const FdtSummary& arch_fdt_summary() noexcept { return aarch64_fdt_summary(); }
#elif defined(__riscv)
const FdtSummary& riscv64_fdt_summary() noexcept;
inline const FdtSummary& arch_fdt_summary() noexcept { return riscv64_fdt_summary(); }
#elif defined(__loongarch__)
const FdtSummary& loongarch64_fdt_summary() noexcept;
inline const FdtSummary& arch_fdt_summary() noexcept { return loongarch64_fdt_summary(); }
#elif defined(__x86_64__)
const AcpiInfo& x86_64_acpi_info() noexcept;
void x86_64_boot_breadcrumb(StringRef label) noexcept;
#endif

namespace {

constinit DeviceManager* g_abi_dm = nullptr;

[[nodiscard]] bool is_all_zero_bytes(ByteRef buf) noexcept {
    for (usize i = 0u; i < buf.size(); ++i) {
        if (buf[i] != 0u) return false;
    }
    return true;
}

[[nodiscard]] bool bytes_eq_16(const StaticArray<u8, 16>& a, const StaticArray<u8, 16>& b) noexcept {
    for (usize i = 0u; i < 16u; ++i) {
        if (a[i] != b[i]) return false;
    }
    return true;
}

[[nodiscard]] bool is_cmdeck_data_part_name(StringRef name) noexcept {
    return name == "CMDECK_DATA" || name == "KEEL_LIVE";
}

[[nodiscard]] bool parse_ipv4_literal(StringRef s, NetIpv4& out) noexcept {
    u8 octets[4]{};
    usize pos = 0u;
    for (usize part = 0u; part < 4u; ++part) {
        const usize dot = s.find('.', pos);
        if (part < 3u && dot == kInvalidIndex) return false;
        if (part == 3u && dot != kInvalidIndex) return false;
        const StringRef tok = (part < 3u) ? s.substr(pos, dot - pos) : s.substr(pos);
        auto v = parse_u64(tok, 10);
        if (v.is_err() || v.value() > 255u) return false;
        octets[part] = as<u8>(v.value());
        pos = (part < 3u) ? (dot + 1u) : s.size();
    }
    out = NetIpv4(octets[0], octets[1], octets[2], octets[3]);
    return true;
}

[[nodiscard]] bool parse_ipv4_cidr(StringRef spec, NetIpv4& out_ip, NetIpv4& out_mask) noexcept {
    StringRef ip_part = spec;
    u32 prefix = 24u;
    const usize slash = spec.find('/');
    if (slash != kInvalidIndex) {
        ip_part = spec.substr(0u, slash);
        auto pv = parse_u64(spec.substr(slash + 1u), 10);
        if (pv.is_err() || pv.value() > 32u) return false;
        prefix = as<u32>(pv.value());
    }
    if (!parse_ipv4_literal(ip_part, out_ip)) return false;
    const u32 mask_u32 = (prefix == 0u) ? 0u : (0xFFFFFFFFu << (32u - prefix));
    out_mask = NetIpv4(
        as<u8>((mask_u32 >> 24u) & 0xFFu),
        as<u8>((mask_u32 >> 16u) & 0xFFu),
        as<u8>((mask_u32 >> 8u) & 0xFFu),
        as<u8>(mask_u32 & 0xFFu)
    );
    return true;
}

[[nodiscard]] bool extract_cmdline_value(StringRef cmdline, StringRef key, StringRef& out_val) noexcept {
    usize pos = 0u;
    while (pos < cmdline.size()) {
        while (pos < cmdline.size() && (cmdline[pos] == ' ' || cmdline[pos] == '\t' || cmdline[pos] == '\r' || cmdline[pos] == '\n')) ++pos;
        if (pos >= cmdline.size()) break;
        usize end = pos;
        while (end < cmdline.size() && cmdline[end] != ' ' && cmdline[end] != '\t' && cmdline[end] != '\r' && cmdline[end] != '\n') ++end;
        const StringRef tok = cmdline.substr(pos, end - pos);
        if (tok.starts_with(key)) {
            out_val = tok.substr(key.size());
            return !out_val.empty();
        }
        pos = end;
    }
    return false;
}

[[nodiscard]] bool is_qemu_nic(StringRef driver_name, const MacAddr& mac) noexcept {
    if (driver_name.find("virtio") != kInvalidIndex) return true;
    return mac[0] == 0x52u && mac[1] == 0x54u && mac[2] == 0x00u;
}

// ============================================================================
// CMDECK_ABI Trampolines (sysv_abi on x86_64)
// ============================================================================

CMDECK_ABI void abi_log_write(const char* ptr, usize len) noexcept {
    if (ptr && len > 0u) console_write(StringRef(ptr, len));
}

CMDECK_ABI u64 abi_monotonic_ns() noexcept { return monotonic_ns(); }
CMDECK_ABI void abi_sleep_us(u32 us) noexcept { sleep_us(us); }

CMDECK_ABI void* abi_alloc_heap(usize size, usize align) noexcept {
    return default_allocator()->try_alloc_bytes(size, align);
}

CMDECK_ABI void abi_free_heap(void* ptr, usize size, usize align) noexcept {
    if (ptr && size > 0u) default_allocator()->free_bytes(ptr, size, align);
}

CMDECK_ABI i32 abi_alloc_dma_pages(usize pages, u8 dma32_only, u64* out_phys, void** out_virt) noexcept {
    if (!g_abi_dm || !g_abi_dm->pages() || pages == 0u || !out_phys || !out_virt) return -1;
    const u64 max_phys = (dma32_only != 0u) ? 0xFFFFFFFFULL : Limits<u64>::kMax;
    const u64 phys = g_abi_dm->pages()->alloc_pages(pages, 1u, max_phys);
    if (phys == 0u) return -as<i32>(to_underlying(ErrorCode::OutOfRange));
    *out_phys = phys;
    *out_virt = phys_to_virt(phys);
    mem_zero(*out_virt, pages * kPageSize);
    return 0;
}

CMDECK_ABI void abi_free_dma_pages(u64 phys, void* virt, usize pages) noexcept {
    keel::discard(virt);
    if (!g_abi_dm || !g_abi_dm->pages() || phys == 0u || pages == 0u) return;
    keel::discard(g_abi_dm->pages()->free_pages(phys, pages));
}

CMDECK_ABI void* abi_map_mmio(u64 phys, usize bytes) noexcept {
    auto r = mmu_map_mmio(phys, bytes);
    return r.is_ok() ? r.value() : nullptr;
}

CMDECK_ABI void abi_unmap_mmio(void* virt, usize bytes) noexcept {
    if (virt && bytes > 0u) mmu_unmap_mmio(virt, bytes);
}

CMDECK_ABI void* abi_map_wc(u64 phys, usize bytes) noexcept {
    auto r = mmu_map_wc(phys, bytes);
    return r.is_ok() ? r.value() : nullptr;
}

CMDECK_ABI void abi_unmap_wc(void* virt, usize bytes) noexcept {
    if (virt && bytes > 0u) mmu_unmap_wc(virt, bytes);
}

CMDECK_ABI usize abi_read_boot_cmdline(char* dst, usize cap) noexcept {
    const StringRef cmd = boot_cmdline();
    if (!dst || cap == 0u) return cmd.size();
    const usize n = (cmd.size() < cap - 1u) ? cmd.size() : (cap - 1u);
    if (n > 0u) mem_copy(dst, cmd.data(), n);
    dst[n] = '\0';
    return n;
}

CMDECK_ABI i32 abi_vfs_read_file_alloc(const char* path, usize path_len, u8** out_ptr, usize* out_len) noexcept {
    if (!path || path_len == 0u || !out_ptr || !out_len) return -1;
    auto r = fs_read_file(StringRef(path, path_len));
    if (r.is_err()) return -as<i32>(to_underlying(r.error().code));
    const usize sz = r.value().size();
    if (sz == 0u) {
        *out_ptr = nullptr;
        *out_len = 0u;
        return 0;
    }
    void* buf = default_allocator()->try_alloc_bytes(sz, 16u);
    if (!buf) return -1;
    mem_copy(buf, r.value().data(), sz);
    *out_ptr = static_cast<u8*>(buf);
    *out_len = sz;
    return 0;
}

CMDECK_ABI void abi_vfs_free_buf(u8* ptr, usize len) noexcept {
    if (ptr && len > 0u) default_allocator()->free_bytes(ptr, len, 16u);
}

CMDECK_ABI i32 abi_register_service(const char* name, void* ptr) noexcept {
    if (!g_abi_dm || !name) return -1;
    return g_abi_dm->register_service(StringRef(name), ptr).is_ok() ? 0 : -1;
}

CMDECK_ABI void* abi_query_service(const char* name) noexcept {
    if (!g_abi_dm || !name) return nullptr;
    return g_abi_dm->query_service(StringRef(name));
}

} // namespace

void DeviceManager::init_kernel_api() noexcept {
    g_abi_dm = this;
    m_driver_abi = CmdeckKernelApi{};
    m_driver_abi.abi_version = kCmdeckDriverAbiVersion;
    m_driver_abi.struct_size = as<u32>(sizeof(CmdeckKernelApi));
    m_driver_abi.device_manager = this;
    m_driver_abi.log_write = &abi_log_write;
    m_driver_abi.monotonic_ns = &abi_monotonic_ns;
    m_driver_abi.sleep_us = &abi_sleep_us;
    m_driver_abi.alloc_heap = &abi_alloc_heap;
    m_driver_abi.free_heap = &abi_free_heap;
    m_driver_abi.alloc_dma_pages = &abi_alloc_dma_pages;
    m_driver_abi.free_dma_pages = &abi_free_dma_pages;
    m_driver_abi.map_mmio = &abi_map_mmio;
    m_driver_abi.unmap_mmio = &abi_unmap_mmio;
    m_driver_abi.map_wc = &abi_map_wc;
    m_driver_abi.unmap_wc = &abi_unmap_wc;
    m_driver_abi.read_boot_cmdline = &abi_read_boot_cmdline;
    m_driver_abi.vfs_read_file_alloc = &abi_vfs_read_file_alloc;
    m_driver_abi.vfs_free_buf = &abi_vfs_free_buf;
    m_driver_abi.register_service = &abi_register_service;
    m_driver_abi.query_service = &abi_query_service;
    drv_set_kernel_api(&m_driver_abi);
}

const AcpiInfo* DeviceManager::acpi_info() const noexcept {
#if defined(__x86_64__)
    return &x86_64_acpi_info();
#else
    return nullptr;
#endif
}

const FdtSummary* DeviceManager::fdt_summary() const noexcept {
#if defined(__aarch64__) || defined(__riscv) || defined(__loongarch__)
    return &arch_fdt_summary();
#else
    return nullptr;
#endif
}

Error DeviceManager::init(PageBitmapAllocator& phys_pages,
                          const FramebufferInfo* fb,
                          const DeviceManagerConfig& cfg) noexcept {
    shutdown();
    m_cfg = cfg;
    m_pages = &phys_pages;
    init_kernel_api();

    if (cfg.map_framebuffer && fb && fb->is_valid()) {
        auto wc_r = mmu_map_wc(fb->phys_base, fb->byte_size());
        if (wc_r.is_ok()) {
            m_fb = *fb;
            m_fb_mapped = wc_r.value();
            m_fb_mapped_bytes = fb->byte_size();
            m_vram_wc = MutByteRef(static_cast<u8*>(m_fb_mapped), m_fb_mapped_bytes);
            m_has_fb = true;
            m_gop_display = make_unique<UefiGopDisplayDriver>();
            if (m_gop_display) {
                m_gop_display->bind(m_fb, m_vram_wc);
                m_active_display = m_gop_display.get();
                m_gpu_name.assign(m_gop_display->backend_name());
            }
        }
    }

    const BootVideoOverride vid_ov = parse_boot_video_cmdline(boot_cmdline());
    if (m_has_fb && vid_ov.dpi > 0u) {
        m_fb.dpi_hint = vid_ov.dpi;
    }

#if defined(__aarch64__) || defined(__riscv) || defined(__loongarch__)
    const FdtSummary& fdt = arch_fdt_summary();
    if (fdt.pcie_ecam_base != 0u && fdt.pcie_ecam_size != 0u) {
        const u8 bus_end = as<u8>((fdt.pcie_ecam_size > 0x01000000ULL) ? 15u : ((fdt.pcie_ecam_size >> 20) - 1u));
        m_ecam_bytes = as<usize>(as<u32>(bus_end) + 1u) * (1024u * 1024u);
        auto ecam_r = mmu_map_mmio(fdt.pcie_ecam_base, m_ecam_bytes);
        if (ecam_r.is_ok()) {
            m_ecam_virt = ecam_r.value();
            if (m_pci.init(PcieConfigOps::from_ecam(m_ecam_virt, 0u), 0u, bus_end,
                           fdt.pcie_mmio32, fdt.pcie_mmio64).is_ok()) {
                m_pci_ok = m_pci.enumerate().is_ok();
            }
        }
    }
#elif defined(__x86_64__)
    x86_64_boot_breadcrumb("[CMDECK] PCIe ECAM");
    const AcpiInfo& acpi = x86_64_acpi_info();
    if (acpi.pcie_ecam_phys != 0u && acpi.pcie_bus_end >= acpi.pcie_bus_start) {
        m_ecam_bytes = as<usize>(as<u32>(acpi.pcie_bus_end - acpi.pcie_bus_start) + 1u) * (1024u * 1024u);
        auto ecam_r = mmu_map_mmio(acpi.pcie_ecam_phys, m_ecam_bytes);
        if (ecam_r.is_ok()) {
            m_ecam_virt = ecam_r.value();
            if (m_pci.init(PcieConfigOps::from_ecam(m_ecam_virt, acpi.pcie_bus_start),
                           acpi.pcie_bus_start, acpi.pcie_bus_end).is_ok()) {
                m_pci_ok = m_pci.enumerate().is_ok();
            }
        }
    }
#endif

    // Phase A (priority 0..49): buses, input, storage, and wired/USB NICs (before VFS mount).
    const usize probed_early = global_driver_registry().probe_range(m_driver_abi, 0u, 49u);

    if (cfg.mount_data_vfs) {
        keel::discard(mount_registered_disks(cfg.format_blank_data_disk));
    }

    // Phase B (priority 50..0xFFFF): display/GPU (can load /data/firmware/...) and audio drivers.
    const usize probed_late = global_driver_registry().probe_range(m_driver_abi, 50u, 0xFFFFu);
    keel::println("[CMDECK] Kernel DeviceManager: pcie={} drivers_probed={}+{}",
                  m_pci.devices().size(), probed_early, probed_late);

    if (cfg.init_3d_gles3) {
        keel::discard(ensure_gles3_driver(1u));
    }

    // Phase C: dynamically load signed *.drv drivers from /data/drivers.
    if (cfg.autoload_drivers && is_data_mounted()) {
        keel::discard(autoload_drivers_from_dir("/data/drivers"));
    }

    if (cfg.init_network) {
        bring_up_network_sync(boot_cmdline(), cfg.dhcp_timeout_ms);
    }

    m_initialized = true;
    return Error::ok();
}

void DeviceManager::register_display_driver(DisplayDriver* drv, StringRef name) noexcept {
    if (!drv) return;
    if (drv != m_gop_display.get()) {
        if (m_fb_mapped && m_fb_mapped_bytes > 0u) {
            mmu_unmap_wc(m_fb_mapped, m_fb_mapped_bytes);
            m_fb_mapped = nullptr;
            m_fb_mapped_bytes = 0u;
        }
        m_gop_display.reset();
    }
    m_active_display = drv;
    m_fb = drv->display_fb_info();
    m_vram_wc = drv->display_scanout_bytes();
    m_has_fb = m_fb.is_valid();
    m_gpu_name.assign(name.empty() ? drv->backend_name() : name);
}

void DeviceManager::register_gles3_driver(GlEs3Driver* drv, StringRef name) noexcept {
    m_active_gles3 = drv;
    if (drv && !name.empty()) {
        m_gpu_name.assign(name);
    }
}

void DeviceManager::register_gles3_hooks(void* ctx, Gles3EnsureFn ensure_fn, Gles3ReleaseFn release_fn) noexcept {
    m_gles_ctx = ctx;
    m_gles_ensure_fn = ensure_fn;
    m_gles_release_fn = release_fn;
}

Error DeviceManager::ensure_gles3_driver(u32 ctx_id) noexcept {
    if (m_active_gles3 && m_active_gles3->gles_is_initialized()) return Error::ok();
    if (m_gles_ensure_fn) {
        return m_gles_ensure_fn(m_gles_ctx, ctx_id);
    }
    return Error{ErrorCode::NotSupported, 0};
}

void DeviceManager::release_gles3_driver() noexcept {
    if (m_gles_release_fn) {
        m_gles_release_fn(m_gles_ctx);
    }
    m_active_gles3 = nullptr;
}

ByteRef DeviceManager::active_scanout_bytes() const noexcept {
    if (m_active_display) {
        return m_active_display->scanout_bytes(m_active_display->active_scanout_index());
    }
    return ByteRef(m_vram_wc.data(), m_vram_wc.size());
}

bool DeviceManager::poll_display_resize(bool defer_old_res_unref, u32& out_old_scanout_res_id) noexcept {
    out_old_scanout_res_id = 0u;
    if (!m_initialized || !m_pages || !m_active_display) return false;
    if (!m_active_display->poll_resize(*m_pages, defer_old_res_unref, out_old_scanout_res_id)) return false;
    m_fb = m_active_display->display_fb_info();
    m_vram_wc = m_active_display->display_scanout_bytes();
    return true;
}

void DeviceManager::register_keyboard_source(KeyboardSource* src) noexcept {
    if (!src) return;
    for (usize i = 0u; i < m_kbd_count; ++i) {
        if (m_keyboards[i] == src) return;
    }
    if (m_kbd_count < kMaxKeyboards) {
        m_keyboards[m_kbd_count++] = src;
    }
}

void DeviceManager::register_pointer_source(PointerSource* src) noexcept {
    if (!src) return;
    for (usize i = 0u; i < m_ptr_count; ++i) {
        if (m_pointers[i] == src) return;
    }
    if (m_ptr_count < kMaxPointers) {
        m_pointers[m_ptr_count++] = src;
    }
}

HotplugSummary DeviceManager::poll_usb_hotplug() noexcept {
    if (m_hotplug_fn && m_pages) {
        return m_hotplug_fn(m_hotplug_ctx, *m_pages);
    }
    return {};
}

bool DeviceManager::poll_ps2_key(Ps2KeyEvent& out) noexcept {
    for (usize i = 0u; i < m_kbd_count; ++i) {
        if (m_keyboards[i] && m_keyboards[i]->poll_ps2_key(out)) {
            return true;
        }
    }
    return false;
}

usize DeviceManager::poll_usb_keyboards(MutArrayRef<UsbKeyEvent> out) noexcept {
    usize written = 0u;
    for (usize i = 0u; i < m_kbd_count && written < out.size(); ++i) {
        if (!m_keyboards[i]) continue;
        written += m_keyboards[i]->poll_usb_keys(
            MutArrayRef<UsbKeyEvent>(out.data() + written, out.size() - written));
    }
    return written;
}

usize DeviceManager::poll_pointers(MutArrayRef<UsbPointerEvent> out) noexcept {
    usize written = 0u;
    for (usize i = 0u; i < m_ptr_count && written < out.size(); ++i) {
        if (!m_pointers[i]) continue;
        written += m_pointers[i]->poll_pointers(
            MutArrayRef<UsbPointerEvent>(out.data() + written, out.size() - written));
    }
    return written;
}

usize DeviceManager::usb_devices(MutArrayRef<UsbDeviceTelemetry> out, u64& out_irqs) const noexcept {
    out_irqs = 0u;
    if (!m_usb_tel_fn) return 0u;
    return m_usb_tel_fn(m_usb_tel_ctx, out, out_irqs);
}

usize DeviceManager::i2c_touchpad_count() const noexcept {
    return m_tp_cnt_fn ? m_tp_cnt_fn(m_tp_cnt_ctx) : 0u;
}

void DeviceManager::register_block_device(UniquePtr<BlockDevice> dev, StringRef name) noexcept {
    LockGuard<Mutex> lk(m_storage_mu);
    const usize idx = m_disk_count.load(MemoryOrder::Relaxed);
    if (!dev || idx >= kMaxDisks) return;
    const bool rem = dev->is_removable();
    m_disks[idx].raw_dev = keel::move(dev);
    m_disks[idx].ro_guard.reset(m_disks[idx].raw_dev.get());
    m_disks[idx].active = true;

    DiskCandidateInfo& info = m_disk_infos[idx];
    info.name.assign(name);
    info.block_count = m_disks[idx].raw_dev->block_count();
    info.block_size = m_disks[idx].raw_dev->block_size();
    info.removable = rem;
    // Internal fixed disks start write-protected by kernel policy.
    info.write_protected = !rem;
    info.mounted_data = false;
    info.mounted_boot = false;
    m_disk_count.store(idx + 1u, MemoryOrder::Release);
}

void DeviceManager::try_mount_boot_esp_on_disk(BlockDevice& dev, StringRef dev_name, const PartitionTable& pt) noexcept {
    if (m_boot_esp_mounted.load(MemoryOrder::Acquire)) return;
    for (usize i = 0u; i < pt.count; ++i) {
        const PartitionEntry& pe = pt.entries[i];
        const bool is_gpt_esp = (pe.scheme == PartitionScheme::Gpt) &&
                                bytes_eq_16(pe.type_guid, kGptEfiSystemTypeGuid);
        const bool is_mbr_esp = (pe.scheme == PartitionScheme::Mbr) &&
                                (pe.mbr_type == 0xEFu || pe.mbr_type == 0x0Bu || pe.mbr_type == 0x0Cu);
        if (!is_gpt_esp && !is_mbr_esp) continue;
        if (pe.block_count < 2048u) continue;
        if (m_boot_part.init(dev, pe.first_lba, pe.block_count).is_err()) continue;
        if (m_boot_cache.init(m_boot_part, 32u).is_err()) {
            m_boot_part.reset();
            continue;
        }
        auto fs_r = Fat32Filesystem::mount(m_boot_cache);
        if (fs_r.is_ok()) {
            const auto efi_stat = fs_r.value()->stat("/EFI/BOOT");
            if (is_gpt_esp || (efi_stat.is_ok() && efi_stat.value().is_dir)) {
                if (kernel_vfs().mount("/boot", keel::move(fs_r.value())).is_ok()) {
                    m_boot_esp_mounted.store(true, MemoryOrder::Release);
                    keel::println("[CMDECK] Mounted /boot (FAT32 ESP) on {} (lba={}, blocks={})",
                                  dev_name, pe.first_lba, pe.block_count);
                    return;
                }
            }
        }
        m_boot_cache.shutdown();
        m_boot_part.reset();
    }
}

bool DeviceManager::mount_registered_disks(bool format_blank_data_disk) noexcept {
    LockGuard<Mutex> lk(m_storage_mu);
    if (m_data_mounted.load(MemoryOrder::Acquire)) return true;

    auto try_slot = [&](usize idx, bool allow_format) noexcept -> bool {
        DiskSlot& slot = m_disks[idx];
        DiskCandidateInfo& info = m_disk_infos[idx];
        if (!slot.active || !slot.raw_dev) return false;
        BlockDevice* raw = slot.raw_dev.get();
        if (raw->block_size() != 512u || raw->block_count() < 8192u) return false;

        // Pass 1 never touches internal disks for writing unless they explicitly carry CMDECK_DATA/KEEL_LIVE.
        BlockDevice* active_io = (info.removable || allow_format) ? raw : static_cast<BlockDevice*>(&slot.ro_guard);

        bool found_part = false;
        u64 first_lba = 0u;
        u64 part_blocks = 0u;
        bool freshly_formatted = false;

        auto pt = parse_partitions(*active_io);
        if (pt.is_ok()) {
            for (usize i = 0u; i < pt.value().count; ++i) {
                const StringRef pname = pt.value().entries[i].name.as_ref();
                if (is_cmdeck_data_part_name(pname)) {
                    first_lba = pt.value().entries[i].first_lba;
                    part_blocks = pt.value().entries[i].block_count;
                    found_part = true;
                    // Explicitly labeled CMDECK_DATA/KEEL_LIVE partition on removable media is read-write.
                    if (info.removable) {
                        active_io = raw;
                        info.write_protected = false;
                    } else {
                        // Never allow writes to fixed internal SSDs unless opt-in format_blank_data_disk was set.
                        active_io = &slot.ro_guard;
                        info.write_protected = true;
                    }
                    break;
                }
            }
        }

        if (!found_part && allow_format && !info.removable) {
            u8 probe[4096]{};
            if (raw->read_blocks(0u, MutByteRef(probe, sizeof(probe))).is_ok() &&
                is_all_zero_bytes(ByteRef(probe, sizeof(probe)))) {
                const StaticArray<u8, 16> data_guid = {
                    0x43u, 0x4Du, 0x44u, 0x45u, 0x43u, 0x4Bu, 0x44u, 0x41u,
                    0x54u, 0x41u, 0x33u, 0x44u, 0x55u, 0x66u, 0x77u, 0x88u,
                };
                if (format_gpt_single_partition(*raw, "CMDECK_DATA", kGptBasicDataTypeGuid, data_guid, 64u).is_ok()) {
                    auto pt2 = parse_partitions(*raw);
                    if (pt2.is_ok() && pt2.value().count > 0u) {
                        first_lba = pt2.value().entries[0].first_lba;
                        part_blocks = pt2.value().entries[0].block_count;
                        found_part = true;
                        freshly_formatted = true;
                        active_io = raw;
                        info.write_protected = false;
                    }
                }
            }
        }

        if (!found_part) return false;

        if (m_data_part.init(*active_io, first_lba, part_blocks).is_ok() &&
            m_data_cache.init(m_data_part, 64u).is_ok()) {
            if (freshly_formatted) {
                keel::discard(ExfatFilesystem::mkfs(m_data_cache, "CMDECKDATA", 8u));
            }
            auto fs_r = ExfatFilesystem::mount(m_data_cache);
            if (fs_r.is_ok() && kernel_vfs().mount("/data", keel::move(fs_r.value())).is_ok()) {
                m_blk_name.assign(info.name.as_ref());
                m_data_mounted.store(true, MemoryOrder::Release);
                info.mounted_data = true;
                keel::println("[CMDECK] Mounted /data (exFAT) on {} (rw={})",
                              info.name.as_ref(), info.write_protected ? "no" : "yes");
                if (!freshly_formatted && pt.is_ok()) {
                    try_mount_boot_esp_on_disk(*active_io, info.name.as_ref(), pt.value());
                    if (m_boot_esp_mounted.load(MemoryOrder::Acquire)) {
                        info.mounted_boot = true;
                    }
                }
                if (freshly_formatted) {
                    keel::discard(fs_create_dirs("/data/drivers"));
                    keel::discard(fs_create_dirs("/data/apps"));
                    keel::discard(fs_create_dirs("/data/scripts"));
                    keel::discard(fs_create_dirs("/data/etc"));
                    keel::discard(fs_write_text("/data/scripts/welcome.m", "% cmdeck welcome script\n"));
                    keel::discard(kernel_vfs().sync_all());
                }
                return true;
            }
        }
        m_data_cache.shutdown();
        m_data_part.reset();
        return false;
    };

    // Pass 1: removable media (USB flash drives, SD cards).
    const usize count = m_disk_count.load(MemoryOrder::Acquire);
    for (usize i = 0u; i < count; ++i) {
        if (m_disk_infos[i].removable && try_slot(i, false)) return true;
    }
    // Pass 2: fixed disks carrying an existing CMDECK_DATA / KEEL_LIVE label (still write-protected!).
    for (usize i = 0u; i < count; ++i) {
        if (!m_disk_infos[i].removable && try_slot(i, false)) return true;
    }
    // Pass 3: explicit opt-in format of all-zero blank disk (QEMU test disks only).
    if (format_blank_data_disk) {
        for (usize i = 0u; i < count; ++i) {
            if (!m_disk_infos[i].removable && try_slot(i, true)) return true;
        }
    }
    return false;
}

void DeviceManager::on_hotplug_storage_added() noexcept {
    if (!m_initialized || !m_cfg.mount_data_vfs || is_data_mounted()) return;
    if (mount_registered_disks(false)) {
        if (m_cfg.autoload_drivers && is_data_mounted()) {
            keel::discard(autoload_drivers_from_dir("/data/drivers"));
        }
        if (!m_diag_app_name.empty()) {
            write_boot_diagnostics(m_diag_app_name.as_ref(), m_diag_renderer_name.as_ref());
        }
    }
}

void DeviceManager::sync_storage() noexcept {
    LockGuard<Mutex> lk(m_storage_mu);
    const bool data_ok = m_data_mounted.load(MemoryOrder::Acquire);
    const bool boot_ok = m_boot_esp_mounted.load(MemoryOrder::Acquire);
    if (!data_ok && !boot_ok) return;
    keel::discard(kernel_vfs().sync_all());
    if (data_ok) keel::discard(m_data_cache.flush());
    if (boot_ok) keel::discard(m_boot_cache.flush());
}

void DeviceManager::register_audio_driver(UniquePtr<AudioDriver> drv, StringRef name) noexcept {
    if (!drv || m_active_audio) return;
    m_audio_name.assign(name);
    m_active_audio = keel::move(drv);
}

Error DeviceManager::start_audio_rt_worker() noexcept {
    if (m_audio_rt_running.load(MemoryOrder::Acquire)) {
        return Error::ok();
    }
    if (!m_active_audio) {
        return Error{ErrorCode::NotFound, 0};
    }
    const Error se = m_active_audio->start();
    if (se.is_err()) return se;

    m_audio_rt_ring.resize(as<usize>(kAudioRtRingFrames) * 2u, 0.0f);
    m_audio_rt_head.store(0u, MemoryOrder::Relaxed);
    m_audio_rt_tail.store(0u, MemoryOrder::Relaxed);
    m_audio_rt_stop.store(false, MemoryOrder::Release);
    if (!sched_is_active()) {
        return Error::ok();
    }

    m_audio_rt_running.store(true, MemoryOrder::Release);
    const auto spawned = sched_spawn_thread_ex(
        [](void* arg) noexcept {
            auto* self = static_cast<DeviceManager*>(arg);
            static constexpr usize kBurstFrames = 512u;
            StaticArray<f32, kBurstFrames * 2u> burst{};
            while (!self->m_audio_rt_stop.load(MemoryOrder::Acquire)) {
                AudioDriver* ad = self->m_active_audio.get();
                if (!ad || !ad->is_running()) break;
                const u32 head = self->m_audio_rt_head.load(MemoryOrder::Acquire);
                const u32 tail = self->m_audio_rt_tail.load(MemoryOrder::Relaxed);
                const u32 avail = head - tail;
                if (avail > 0u) {
                    const u32 take = (avail < as<u32>(kBurstFrames)) ? avail : as<u32>(kBurstFrames);
                    for (u32 i = 0u; i < take; ++i) {
                        const usize idx = as<usize>((tail + i) % kAudioRtRingFrames) * 2u;
                        burst[as<usize>(i) * 2u + 0u] = self->m_audio_rt_ring[idx + 0u];
                        burst[as<usize>(i) * 2u + 1u] = self->m_audio_rt_ring[idx + 1u];
                    }
                    const usize written = ad->write_playback_f32(ArrayRef<f32>(burst.data(), as<usize>(take) * 2u));
                    if (written > 0u) {
                        self->m_audio_rt_tail.store(tail + as<u32>(written), MemoryOrder::Release);
                    }
                }
                ad->poll_service();
                sched_sleep_ns(4000000ULL);
            }
            self->m_audio_rt_running.store(false, MemoryOrder::Release);
        },
        this,
        SchedThreadOptions{.name = "cmdeck_audio_rt", .stack_pages = 16u, .priority = SchedPriority::RealTime}
    );
    if (spawned.is_err()) {
        m_audio_rt_running.store(false, MemoryOrder::Release);
        return spawned.error();
    }
    m_audio_rt_thread = spawned.value();
    return Error::ok();
}

void DeviceManager::stop_audio_rt_worker() noexcept {
    if (m_audio_rt_running.load(MemoryOrder::Acquire) || m_audio_rt_thread != 0u) {
        m_audio_rt_stop.store(true, MemoryOrder::Release);
        if (m_audio_rt_thread != 0u) {
            keel::discard(sched_join_thread(m_audio_rt_thread));
            m_audio_rt_thread = 0u;
        }
        m_audio_rt_running.store(false, MemoryOrder::Release);
    }
    m_audio_rt_head.store(0u, MemoryOrder::Relaxed);
    m_audio_rt_tail.store(0u, MemoryOrder::Relaxed);
}

usize DeviceManager::push_audio_rt_frames_f32(ArrayRef<f32> interleaved_stereo) noexcept {
    const usize frames = interleaved_stereo.size() / 2u;
    if (frames == 0u || m_audio_rt_ring.size() < as<usize>(kAudioRtRingFrames) * 2u) return 0u;
    if (!m_audio_rt_running.load(MemoryOrder::Acquire) && m_active_audio) {
        const usize w = m_active_audio->write_playback_f32(interleaved_stereo);
        m_active_audio->poll_service();
        return w;
    }
    const u32 head = m_audio_rt_head.load(MemoryOrder::Relaxed);
    const u32 tail = m_audio_rt_tail.load(MemoryOrder::Acquire);
    const u32 used = head - tail;
    if (used >= kAudioRtRingFrames) return 0u;
    const u32 free_f = kAudioRtRingFrames - used;
    const u32 take = (as<u32>(frames) < free_f) ? as<u32>(frames) : free_f;
    for (u32 i = 0u; i < take; ++i) {
        const usize dst = as<usize>((head + i) % kAudioRtRingFrames) * 2u;
        m_audio_rt_ring[dst + 0u] = interleaved_stereo[as<usize>(i) * 2u + 0u];
        m_audio_rt_ring[dst + 1u] = interleaved_stereo[as<usize>(i) * 2u + 1u];
    }
    m_audio_rt_head.store(head + take, MemoryOrder::Release);
    return as<usize>(take);
}

usize DeviceManager::audio_rt_queued_frames() const noexcept {
    const u32 head = m_audio_rt_head.load(MemoryOrder::Acquire);
    const u32 tail = m_audio_rt_tail.load(MemoryOrder::Acquire);
    return as<usize>(head - tail);
}

void DeviceManager::register_nic(UniquePtr<NetDevice> nic, StringRef name) noexcept {
    if (!nic || m_active_nic) return;
    LockGuard<Mutex> lk(m_net_state_mu);
    m_nic_name.assign(name.empty() ? nic->driver_name() : name);
    const MacAddr mac = nic->mac_addr();
    format_into(m_mac_str, "{:02x}:{:02x}:{:02x}:{:02x}:{:02x}:{:02x}",
                mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    m_active_nic = keel::move(nic);
}

void DeviceManager::bring_up_network_sync(StringRef cmdline, u32 dhcp_timeout_ms) noexcept {
    if (!m_active_nic && m_net_hp_fn) {
        keel::discard(m_net_hp_fn(m_net_hp_ctx, dhcp_timeout_ms));
    }
    if (!m_active_nic) {
        keel::println("[CMDECK] Network: no supported NIC registered");
        return;
    }

    auto& net = kernel_net_stack();
    if (!m_net_started) {
        const Error ne = net.init(*m_active_nic, nullptr);
        if (ne.is_err()) {
            keel::println("[CMDECK] NetStack init failed: code={}", as<i32>(ne.code));
            return;
        }
        const Error we = net.start_worker();
        if (we.is_err()) {
            keel::println("[CMDECK] NetStack start_worker failed: code={}", as<i32>(we.code));
            net.shutdown();
            return;
        }
        m_net_started = true;
    }

    FixedString<256> eff_cmd{};
    eff_cmd.assign(cmdline);
    if (eff_cmd.as_ref().find("ip=") == kInvalidIndex || eff_cmd.as_ref().find("mtu=") == kInvalidIndex) {
        const StringRef bcmd = boot_cmdline();
        if (!bcmd.empty()) {
            if (!eff_cmd.empty() && eff_cmd.size() < 255u) eff_cmd.append(" ");
            eff_cmd.append(bcmd);
        }
    }
    if (eff_cmd.as_ref().find("ip=") == kInvalidIndex || eff_cmd.as_ref().find("mtu=") == kInvalidIndex) {
        static constexpr StringRef kCmdlinePaths[2] = {
            "/boot/cmdline.txt",
            "/data/cmdline.txt",
        };
        for (StringRef cp : kCmdlinePaths) {
            auto fr = fs_read_file(cp);
            if (fr.is_err() || fr.value().empty()) continue;
            const auto& bytes = fr.value();
            bool prev_space = eff_cmd.empty();
            if (!eff_cmd.empty() && eff_cmd.size() < 255u) {
                eff_cmd.append(" ");
                prev_space = true;
            }
            for (usize i = 0u; i < bytes.size() && eff_cmd.size() < 255u; ++i) {
                const u8 b = bytes[i];
                if (b == 0u) break;
                if (b == ' ' || b == '\t' || b == '\r' || b == '\n') {
                    if (!prev_space) {
                        eff_cmd.append(" ");
                        prev_space = true;
                    }
                } else if (b >= 0x21u && b <= 0x7Eu) {
                    const char c = as<char>(b);
                    eff_cmd.append(StringRef(&c, 1u));
                    prev_space = false;
                }
            }
            if (eff_cmd.as_ref().find("ip=") != kInvalidIndex &&
                eff_cmd.as_ref().find("mtu=") != kInvalidIndex) {
                break;
            }
        }
    }

    // Apply optional boot-time MTU (e.g. `mtu=9000` or `mtu=jumbo` for OEM-PA mini / FMC DAQ links).
    u32 active_mtu = net.mtu();
    StringRef mtu_spec{};
    if (extract_cmdline_value(eff_cmd.as_ref(), "mtu=", mtu_spec)) {
        u32 req_mtu = 0u;
        if (mtu_spec == "jumbo") {
            req_mtu = kJumboEthernetMtu;
        } else if (auto mv = parse_u64(mtu_spec, 10); mv.is_ok()) {
            req_mtu = as<u32>(mv.value());
        }
        if (req_mtu >= kMinEthernetMtu) {
            const u32 clamped = (req_mtu > net.max_mtu()) ? net.max_mtu() : req_mtu;
            if (net.set_mtu(clamped).is_ok()) {
                active_mtu = clamped;
            }
        }
    }

    StringRef ip_spec{};
    const bool has_cmd_ip = extract_cmdline_value(eff_cmd.as_ref(), "ip=", ip_spec);

    if (has_cmd_ip && !ip_spec.empty() && ip_spec != "dhcp") {
        NetIpv4 ip{};
        NetIpv4 mask{};
        if (parse_ipv4_cidr(ip_spec, ip, mask)) {
            NetIpv4 gw(0u, 0u, 0u, 0u);
            StringRef tok{};
            if (extract_cmdline_value(eff_cmd.as_ref(), "mask=", tok)) keel::discard(parse_ipv4_literal(tok, mask));
            if (extract_cmdline_value(eff_cmd.as_ref(), "gw=", tok)) keel::discard(parse_ipv4_literal(tok, gw));
            net.configure_static(NetInterfaceConfig{ip, mask, gw, NetIpv4(0u, 0u, 0u, 0u), 50u, active_mtu});
        }
    } else if (ip_spec == "dhcp" || is_qemu_nic(m_nic_name.as_ref(), m_active_nic->mac_addr())) {
        if (net.dhcp_configure(dhcp_timeout_ms).is_err()) {
            net.configure_static(NetInterfaceConfig{
                NetIpv4(192u, 168u, 1u, 77u),
                NetIpv4(255u, 255u, 255u, 0u),
                NetIpv4(0u, 0u, 0u, 0u),
                NetIpv4(0u, 0u, 0u, 0u),
                50u,
                active_mtu,
            });
        }
    } else {
        // Real hardware without explicit ip= tries DHCP briefly, then falls back to 169.254.77.77.
        if (net.dhcp_configure(dhcp_timeout_ms).is_err()) {
            net.configure_static(NetInterfaceConfig{
                NetIpv4(169u, 254u, 77u, 77u),
                NetIpv4(255u, 255u, 0u, 0u),
                NetIpv4(0u, 0u, 0u, 0u),
                NetIpv4(0u, 0u, 0u, 0u),
                50u,
                active_mtu,
            });
        }
    }

    const NetIpv4 ip = net.config().local_ip;
    {
        LockGuard<Mutex> lk(m_net_state_mu);
        format_into(m_ip_str, "{}.{}.{}.{}", ip.octets[0], ip.octets[1], ip.octets[2], ip.octets[3]);
        m_net_up = true;
    }
    keel::println("[CMDECK] Network ready: {} ip={}.{}.{}.{} mtu={}",
                  m_nic_name.as_ref(), ip.octets[0], ip.octets[1], ip.octets[2], ip.octets[3], net.mtu());
    if (is_data_mounted() && !m_diag_app_name.empty()) {
        write_boot_diagnostics(m_diag_app_name.as_ref(), m_diag_renderer_name.as_ref());
    }
}

void DeviceManager::start_network_async(StringRef cmdline, u32 dhcp_timeout_ms) noexcept {
    {
        LockGuard<Mutex> lk(m_net_state_mu);
        if (m_net_up || m_net_init_running || m_net_init_thread_started) return;
        m_net_async_cmdline.assign(cmdline);
        m_net_async_dhcp_ms = dhcp_timeout_ms;
        m_net_init_running = true;
        m_net_init_thread_started = true;
    }
    if (!sched_is_active()) {
        bring_up_network_sync(cmdline, dhcp_timeout_ms);
        LockGuard<Mutex> lk(m_net_state_mu);
        m_net_init_running = false;
        return;
    }
    const auto spawned = sched_spawn_thread_ex(
        [](void* arg) noexcept {
            auto* self = static_cast<DeviceManager*>(arg);
            self->bring_up_network_sync(self->m_net_async_cmdline.as_ref(), self->m_net_async_dhcp_ms);
            LockGuard<Mutex> lk(self->m_net_state_mu);
            self->m_net_init_running = false;
        },
        this,
        SchedThreadOptions{.name = "cmdeck_net_init", .stack_pages = 32u, .priority = SchedPriority::Normal}
    );
    if (spawned.is_ok()) {
        keel::discard(sched_detach_thread(spawned.value()));
    } else {
        LockGuard<Mutex> lk(m_net_state_mu);
        m_net_init_running = false;
        m_net_init_thread_started = false;
    }
}

Error DeviceManager::reconfigure_network_ipv4(StringRef ip_cidr_or_dhcp, u32 dhcp_timeout_ms) noexcept {
    if (!m_net_started) {
        return Error{ErrorCode::InvalidData, 0};
    }
    auto& net = kernel_net_stack();
    if (ip_cidr_or_dhcp == "dhcp") {
        const Error de = net.dhcp_configure(dhcp_timeout_ms);
        if (de.is_err()) return de;
    } else {
        NetIpv4 ip{};
        NetIpv4 mask{};
        if (!parse_ipv4_cidr(ip_cidr_or_dhcp, ip, mask)) {
            return Error{ErrorCode::InvalidArgument, 0};
        }
        net.configure_static(NetInterfaceConfig{
            ip, mask, NetIpv4(0u, 0u, 0u, 0u), NetIpv4(0u, 0u, 0u, 0u), 50u, net.mtu()
        });
    }
    const NetIpv4 ip = net.config().local_ip;
    LockGuard<Mutex> lk(m_net_state_mu);
    format_into(m_ip_str, "{}.{}.{}.{}", ip.octets[0], ip.octets[1], ip.octets[2], ip.octets[3]);
    m_net_up = true;
    return Error::ok();
}

u32 DeviceManager::network_mtu() const noexcept {
    if (!m_net_started) {
        return m_active_nic ? m_active_nic->mtu() : kDefaultEthernetMtu;
    }
    return kernel_net_stack().mtu();
}

Error DeviceManager::reconfigure_network_mtu(u32 new_mtu) noexcept {
    if (!m_net_started) {
        return m_active_nic ? m_active_nic->set_mtu(new_mtu) : Error{ErrorCode::InvalidData, 0};
    }
    return kernel_net_stack().set_mtu(new_mtu);
}

bool DeviceManager::is_network_up() const noexcept {
    LockGuard<Mutex> lk(m_net_state_mu);
    return m_net_up;
}

bool DeviceManager::is_network_started() const noexcept {
    LockGuard<Mutex> lk(m_net_state_mu);
    return m_net_started;
}

bool DeviceManager::is_network_init_in_progress() const noexcept {
    LockGuard<Mutex> lk(m_net_state_mu);
    return m_net_init_running;
}

FixedString<64> DeviceManager::network_endpoint_summary(u16 port) const noexcept {
    FixedString<64> out{};
    LockGuard<Mutex> lk(m_net_state_mu);
    if (m_net_up && !m_ip_str.empty()) {
        const char* lnk = (m_active_nic && m_active_nic->is_link_up()) ? "up" : "down";
        StringRef short_name = m_nic_name.as_ref();
        if (short_name == "realtek-r8168") short_name = "r8168";
        else if (short_name == "realtek-r8125") short_name = "r8125";
        format_into(out, "{}:{} ({} {}", m_ip_str.as_ref(), port, short_name, lnk);
        if (m_active_nic) {
            m_active_nic->append_diag(out);
        }
        out.append(")");
    } else if (m_net_init_running) {
        out.assign("connecting...");
    } else {
        const PcieDeviceInfo* nic_dev = nullptr;
        if (m_pci_ok) {
            const auto devs = m_pci.devices();
            for (usize i = 0u; i < devs.size(); ++i) {
                if (devs[i].class_code == 0x02u && devs[i].subclass == 0x00u) {
                    nic_dev = &devs[i];
                    break;
                }
                if (devs[i].class_code == 0x02u && !nic_dev) {
                    nic_dev = &devs[i];
                }
            }
        }
        if (nic_dev) {
            format_into(out, "no-drv {:04x}:{:04x}", nic_dev->vendor_id, nic_dev->device_id);
        } else {
            out.assign("no-nic");
        }
    }
    return out;
}

Error DeviceManager::register_service(StringRef name, void* ptr) noexcept {
    if (name.empty()) return Error{ErrorCode::InvalidArgument, 0};
    IrqSpinLockGuard guard(m_svc_lock);
    for (usize i = 0u; i < m_service_count; ++i) {
        if (m_services[i].name.as_ref() == name) {
            m_services[i].ptr = ptr;
            return Error::ok();
        }
    }
    if (m_service_count >= kMaxServices) {
        return Error{ErrorCode::Overflow, 0};
    }
    m_services[m_service_count].name.assign(name);
    m_services[m_service_count].ptr = ptr;
    ++m_service_count;
    return Error::ok();
}

void* DeviceManager::query_service(StringRef name) const noexcept {
    IrqSpinLockGuard guard(m_svc_lock);
    for (usize i = 0u; i < m_service_count; ++i) {
        if (m_services[i].name.as_ref() == name) {
            return m_services[i].ptr;
        }
    }
    return nullptr;
}

LaptopTelemetrySnapshot DeviceManager::laptop_telemetry() const noexcept {
    const u8 bl = m_active_display ? m_active_display->display_backlight_percent() : 100u;
    return sample_laptop_telemetry(bl);
}

usize DeviceManager::autoload_drivers_from_dir(StringRef dir_path) noexcept {
    Array<String> found_paths{};
    const Error re = kernel_vfs().read_dir(dir_path, [&](const FsDirItem& ent) -> bool {
        if (ent.is_file && is_drv_path(ent.name)) {
            String full_path{};
            full_path.append(dir_path);
            if (!dir_path.empty() && dir_path.back() != '/') full_path.push_back('/');
            full_path.append(ent.name);
            found_paths.push_back(keel::move(full_path));
        }
        return true;
    });
    if (re.is_err()) return 0u;
    usize loaded = 0u;
    for (usize i = 0u; i < found_paths.size(); ++i) {
        const StringRef p = found_paths[i].as_ref();
        auto lr = drv_load_file(p, kDrvFlagGlobal);
        if (lr.is_ok()) {
            ++loaded;
            keel::println("[CMDECK] Loaded driver: {}", p);
        } else {
            keel::println("[CMDECK] Driver load failed: {} (code={})",
                          p, as<i32>(lr.error().code));
        }
    }
    return loaded;
}

void DeviceManager::flush_boot_log() noexcept {
    const bool data_ok = is_data_mounted();
    const bool boot_ok = is_boot_esp_mounted();
    if (!data_ok && !boot_ok) return;
    static char log_buf[kConsoleLogCapacity];
    u64 start_seq = 0u;
    u64 next_seq = 0u;
    const usize n = console_log_read_since(0u, MutArrayRef<char>(log_buf, sizeof(log_buf)), start_seq, next_seq);
    if (n > 0u) {
        const StringRef txt(log_buf, n);
        if (data_ok) {
            keel::discard(fs_create_dirs("/data/logs"));
            keel::discard(fs_write_text("/data/logs/boot.log", txt));
        }
        if (boot_ok) {
            keel::discard(fs_create_dirs("/boot/logs"));
            keel::discard(fs_write_text("/boot/logs/boot.log", txt));
        }
    }
    sync_storage();
}

void DeviceManager::write_boot_diagnostics(StringRef app_name, StringRef renderer_name) noexcept {
    if (!app_name.empty()) m_diag_app_name.assign(app_name);
    if (!renderer_name.empty()) m_diag_renderer_name.assign(renderer_name);
    const bool data_ok = is_data_mounted();
    const bool boot_ok = is_boot_esp_mounted();
    if (!data_ok && !boot_ok) return;
    const LaptopTelemetrySnapshot tel = laptop_telemetry();
    String json{};
    json.reserve(1024u);
    char buf[192]{};
    json.append(format_buf(buf, "{\"os\":\"cmdeck\",\"app\":\"{}\",\"gpu\":\"{}\",\"renderer\":\"{}\",\"fb\":[{},{}]",
                           app_name, m_gpu_name.as_ref(), renderer_name, m_fb.width, m_fb.height));
    json.append(format_buf(buf, ",\"dataMounted\":{},\"espMounted\":{},\"blk\":\"{}\"",
                           data_ok ? "true" : "false",
                           boot_ok ? "true" : "false",
                           m_blk_name.as_ref()));
    json.append(format_buf(buf, ",\"netUp\":{},\"nic\":\"{}\",\"ip\":\"{}\",\"cpuTempC\":{}}\n",
                           m_net_up ? "true" : "false",
                           m_nic_name.as_ref(),
                           m_ip_str.as_ref(),
                           tel.cpu_temp_c));
    if (data_ok) {
        keel::discard(fs_create_dirs("/data/logs"));
        keel::discard(fs_write_text("/data/logs/boot_diag.json", json.as_ref()));
    }
    flush_boot_log();
}

void DeviceManager::shutdown() noexcept {
    if (!m_initialized && !m_fb_mapped && !m_ecam_virt) return;
    while (m_net_init_running) {
        sched_sleep_ns(1000000ULL);
    }
    m_net_init_thread_started = false;
    if (m_net_started) {
        kernel_net_stack().stop_worker();
        kernel_net_stack().shutdown();
        m_net_started = false;
    }
    m_net_up = false;
    m_active_nic.reset();
    stop_audio_rt_worker();
    if (m_active_audio) {
        m_active_audio->stop();
        m_active_audio.reset();
    }

    if (m_data_mounted.load(MemoryOrder::Acquire) || m_boot_esp_mounted.load(MemoryOrder::Acquire)) {
        keel::discard(kernel_vfs().sync_all());
        kernel_vfs().clear_mounts();
        m_data_mounted.store(false, MemoryOrder::Release);
        m_boot_esp_mounted.store(false, MemoryOrder::Release);
    }
    m_boot_cache.shutdown();
    m_boot_part.reset();
    m_data_cache.shutdown();
    m_data_part.reset();

    global_driver_registry().remove_all(m_driver_abi);

    const usize count = m_disk_count.load(MemoryOrder::Acquire);
    for (usize i = 0u; i < count; ++i) {
        m_disks[i].ro_guard.reset(nullptr);
        m_disks[i].raw_dev.reset();
        m_disks[i].active = false;
    }
    m_disk_count.store(0u, MemoryOrder::Release);
    m_kbd_count = 0u;
    m_ptr_count = 0u;
    m_active_gles3 = nullptr;
    m_active_display = nullptr;
    m_gop_display.reset();
    if (m_fb_mapped && m_fb_mapped_bytes > 0u) {
        mmu_unmap_wc(m_fb_mapped, m_fb_mapped_bytes);
        m_fb_mapped = nullptr;
        m_fb_mapped_bytes = 0u;
    }
    if (m_ecam_virt && m_ecam_bytes > 0u) {
        mmu_unmap_mmio(m_ecam_virt, m_ecam_bytes);
        m_ecam_virt = nullptr;
        m_ecam_bytes = 0u;
    }
    m_pci_ok = false;
    m_has_fb = false;
    m_pages = nullptr;
    if (g_abi_dm == this) {
        drv_set_kernel_api(nullptr);
        g_abi_dm = nullptr;
    }
    m_initialized = false;
}

} // namespace cmdeck

#endif // KEEL_FREESTANDING
