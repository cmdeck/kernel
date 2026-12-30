#pragma once
#include "cmdeck/abi/prelude.h"
#include "cmdeck/abi/driver_abi.h"

#include "cmdeck/kernel/acpi.h"
#include "cmdeck/kernel/audio_hal.h"
#include "cmdeck/kernel/block_cache.h"
#include "cmdeck/kernel/block_device.h"
#include "cmdeck/kernel/driver_registry.h"
#include "cmdeck/kernel/fdt.h"
#include "cmdeck/kernel/framebuffer.h"
#include "cmdeck/kernel/gpu_hal.h"
#include "cmdeck/kernel/input_hal.h"
#include "cmdeck/kernel/laptop_power.h"
#include "cmdeck/kernel/net_device.h"
#include "cmdeck/kernel/page_alloc.h"
#include "cmdeck/kernel/partition.h"
#include "cmdeck/kernel/pcie.h"
#include "keel/array.h"
#include "keel/atomic.h"
#include "keel/core.h"
#include "keel/error.h"
#include "keel/ref.h"
#include "keel/smart_ptr.h"
#include "keel/static_array.h"
#include "keel/string.h"
#include "keel/sync.h"

namespace cmdeck {

struct DeviceManagerConfig {
    bool map_framebuffer = true;
    bool init_3d_gles3 = true;
    bool init_input = true;
    bool mount_data_vfs = true;
    bool format_blank_data_disk = false; // Strictly opt-in via format_blank_data=1
    bool autoload_drivers = true;
    bool init_network = false;
    u32 dhcp_timeout_ms = 2500u;
};

struct UsbDeviceTelemetry {
    u8 bus_id = 0u;
    u8 slot_id = 0u;
    u8 root_port = 0u;
    u8 speed = 0u;
    u16 vendor_id = 0u;
    u16 product_id = 0u;
    u8 dev_class = 0u;
    FixedString<48> manufacturer{};
    FixedString<48> product{};
};

struct DiskCandidateInfo {
    FixedString<32> name{};
    u64 block_count = 0u;
    u32 block_size = 0u;
    bool removable = false;
    bool write_protected = true;
    bool mounted_data = false;
    bool mounted_boot = false;
};

struct RegisteredService {
    FixedString<48> name{};
    void* ptr = nullptr;
};

struct HotplugSummary {
    usize added = 0u;
    usize removed = 0u;
};

using HotplugPollFn = HotplugSummary (*)(void* ctx, PageBitmapAllocator& pages) noexcept;
using NetworkHotplugFn = bool (*)(void* ctx, u32 dhcp_timeout_ms) noexcept;
using Gles3EnsureFn = Error (*)(void* ctx, u32 ctx_id) noexcept;
using Gles3ReleaseFn = void (*)(void* ctx) noexcept;
using UsbTelemetryFn = usize (*)(void* ctx, MutArrayRef<UsbDeviceTelemetry> out, u64& out_irqs) noexcept;
using TouchpadCountFn = usize (*)(void* ctx) noexcept;

#if defined(KEEL_FREESTANDING)

// Pure microkernel hardware/service orchestrator replacing monolithic SystemSession.
// Zero vendor drivers live here: drivers in cmdeck/drivers (builtin or *.drv) register
// devices via CmdeckKernelApi / DeviceManager methods.
class DeviceManager {
public:
    static constexpr usize kMaxKeyboards = 8u;
    static constexpr usize kMaxPointers = 8u;
    static constexpr usize kMaxDisks = 16u;
    static constexpr usize kMaxServices = 32u;
    static constexpr u32 kAudioRtRingFrames = 8192u;

    DeviceManager() noexcept = default;
    ~DeviceManager() noexcept { shutdown(); }

    DeviceManager(const DeviceManager&) = delete;
    DeviceManager& operator=(const DeviceManager&) = delete;

    [[nodiscard]] Error init(PageBitmapAllocator& phys_pages,
                             const FramebufferInfo* fb,
                             const DeviceManagerConfig& cfg = {}) noexcept;
    void shutdown() noexcept;

    [[nodiscard]] bool is_initialized() const noexcept { return m_initialized; }
    [[nodiscard]] const DeviceManagerConfig& config() const noexcept { return m_cfg; }
    [[nodiscard]] PageBitmapAllocator* pages() const noexcept { return m_pages; }
    [[nodiscard]] const CmdeckKernelApi& kernel_api() const noexcept { return m_driver_abi; }
    [[nodiscard]] const PcieBus& pcie_bus() const noexcept { return m_pci; }
    [[nodiscard]] PcieBus& pcie_bus() noexcept { return m_pci; }
    [[nodiscard]] bool is_pcie_ready() const noexcept { return m_pci_ok; }
    [[nodiscard]] usize pcie_device_count() const noexcept { return m_pci.devices().size(); }
    [[nodiscard]] const AcpiInfo* acpi_info() const noexcept;
    [[nodiscard]] const FdtSummary* fdt_summary() const noexcept;

    // --- Display / GPU HAL ---
    [[nodiscard]] bool has_framebuffer() const noexcept { return m_has_fb; }
    [[nodiscard]] const FramebufferInfo& framebuffer_info() const noexcept { return m_fb; }
    [[nodiscard]] MutByteRef vram_wc() const noexcept { return m_vram_wc; }
    void register_display_driver(DisplayDriver* drv, StringRef name) noexcept;
    [[nodiscard]] DisplayDriver* display_driver() noexcept { return m_active_display; }
    [[nodiscard]] const DisplayDriver* display_driver() const noexcept { return m_active_display; }
    void register_gles3_driver(GlEs3Driver* drv, StringRef name) noexcept;
    void register_gles3_hooks(void* ctx, Gles3EnsureFn ensure_fn, Gles3ReleaseFn release_fn) noexcept;
    [[nodiscard]] GlEs3Driver* gles3_driver() noexcept { return m_active_gles3; }
    [[nodiscard]] const GlEs3Driver* gles3_driver() const noexcept { return m_active_gles3; }
    [[nodiscard]] Error ensure_gles3_driver(u32 ctx_id = 1u) noexcept;
    void release_gles3_driver() noexcept;
    [[nodiscard]] ByteRef active_scanout_bytes() const noexcept;
    [[nodiscard]] StringRef active_gpu_name() const noexcept { return m_gpu_name.as_ref(); }
    [[nodiscard]] bool poll_display_resize(bool defer_old_res_unref, u32& out_old_scanout_res_id) noexcept;

    // --- Input HAL ---
    void register_keyboard_source(KeyboardSource* src) noexcept;
    void register_pointer_source(PointerSource* src) noexcept;
    void set_hotplug_poller(void* ctx, HotplugPollFn fn) noexcept { m_hotplug_ctx = ctx; m_hotplug_fn = fn; }
    void set_usb_telemetry_provider(void* ctx, UsbTelemetryFn fn) noexcept { m_usb_tel_ctx = ctx; m_usb_tel_fn = fn; }
    void set_touchpad_count_provider(void* ctx, TouchpadCountFn fn) noexcept { m_tp_cnt_ctx = ctx; m_tp_cnt_fn = fn; }
    [[nodiscard]] HotplugSummary poll_usb_hotplug() noexcept;
    [[nodiscard]] bool poll_ps2_key(Ps2KeyEvent& out) noexcept;
    [[nodiscard]] usize poll_usb_keyboards(MutArrayRef<UsbKeyEvent> out) noexcept;
    [[nodiscard]] usize poll_pointers(MutArrayRef<UsbPointerEvent> out) noexcept;
    [[nodiscard]] usize usb_devices(MutArrayRef<UsbDeviceTelemetry> out, u64& out_irqs) const noexcept;
    [[nodiscard]] usize i2c_touchpad_count() const noexcept;

    // --- Storage / VFS (with strict internal SSD write-protection) ---
    // Ownership stays with the driver or caller until shutdown().
    void register_block_device(UniquePtr<BlockDevice> dev, StringRef name) noexcept;
    [[nodiscard]] bool mount_registered_disks(bool format_blank_data_disk) noexcept;
    void on_hotplug_storage_added() noexcept;
    [[nodiscard]] bool is_data_mounted() const noexcept { return m_data_mounted.load(MemoryOrder::Acquire); }
    [[nodiscard]] bool is_boot_esp_mounted() const noexcept { return m_boot_esp_mounted.load(MemoryOrder::Acquire); }
    [[nodiscard]] StringRef block_device_name() const noexcept { return m_blk_name.as_ref(); }
    [[nodiscard]] usize disk_count() const noexcept { return m_disk_count.load(MemoryOrder::Acquire); }
    [[nodiscard]] const DiskCandidateInfo* disk_info(usize idx) const noexcept {
        return (idx < m_disk_count.load(MemoryOrder::Acquire)) ? &m_disk_infos[idx] : nullptr;
    }
    void sync_storage() noexcept;

    // --- Audio HAL ---
    void register_audio_driver(UniquePtr<AudioDriver> drv, StringRef name) noexcept;
    [[nodiscard]] AudioDriver* audio_driver() noexcept { return m_active_audio.get(); }
    [[nodiscard]] const AudioDriver* audio_driver() const noexcept { return m_active_audio.get(); }
    [[nodiscard]] StringRef audio_name() const noexcept { return m_audio_name.as_ref(); }
    [[nodiscard]] Error start_audio_rt_worker() noexcept;
    void stop_audio_rt_worker() noexcept;
    [[nodiscard]] usize push_audio_rt_frames_f32(ArrayRef<f32> interleaved_stereo) noexcept;
    [[nodiscard]] usize audio_rt_queued_frames() const noexcept;

    // --- Network ---
    void register_nic(UniquePtr<NetDevice> nic, StringRef name) noexcept;
    void set_network_hotplug_fn(void* ctx, NetworkHotplugFn fn) noexcept { m_net_hp_ctx = ctx; m_net_hp_fn = fn; }
    [[nodiscard]] NetDevice* active_nic() noexcept { return m_active_nic.get(); }
    [[nodiscard]] const NetDevice* active_nic() const noexcept { return m_active_nic.get(); }
    [[nodiscard]] bool is_network_up() const noexcept;
    [[nodiscard]] bool is_network_started() const noexcept;
    [[nodiscard]] bool is_network_init_in_progress() const noexcept;
    [[nodiscard]] StringRef nic_name() const noexcept { return m_nic_name.as_ref(); }
    [[nodiscard]] StringRef ip_string() const noexcept { return m_ip_str.as_ref(); }
    [[nodiscard]] StringRef mac_string() const noexcept { return m_mac_str.as_ref(); }
    [[nodiscard]] FixedString<64> network_endpoint_summary(u16 port = 7777u) const noexcept;
    void start_network_async(StringRef cmdline, u32 dhcp_timeout_ms = 2500u) noexcept;
    [[nodiscard]] Error reconfigure_network_ipv4(StringRef ip_cidr_or_dhcp, u32 dhcp_timeout_ms = 2500u) noexcept;
    [[nodiscard]] u32 network_mtu() const noexcept;
    [[nodiscard]] Error reconfigure_network_mtu(u32 new_mtu) noexcept;

    // --- Custom driver ABI service bus (for driver <-> driver / .drv registration) ---
    [[nodiscard]] Error register_service(StringRef name, void* ptr) noexcept;
    [[nodiscard]] void* query_service(StringRef name) const noexcept;

    // --- Telemetry & Diagnostics ---
    [[nodiscard]] LaptopTelemetrySnapshot laptop_telemetry() const noexcept;
    void write_boot_diagnostics(StringRef app_name, StringRef renderer_name) noexcept;
    void flush_boot_log() noexcept;

    // --- Dynamic .drv auto-loader from /data/drivers ---
    [[nodiscard]] usize autoload_drivers_from_dir(StringRef dir_path = "/data/drivers") noexcept;

private:
    struct DiskSlot {
        UniquePtr<BlockDevice> raw_dev{};
        WriteProtectedBlockDevice ro_guard{};
        bool active = false;
    };

    void init_kernel_api() noexcept;
    void try_mount_boot_esp_on_disk(BlockDevice& dev, StringRef dev_name, const PartitionTable& pt) noexcept;
    void bring_up_network_sync(StringRef cmdline, u32 dhcp_timeout_ms) noexcept;

    bool m_initialized = false;
    DeviceManagerConfig m_cfg{};
    PageBitmapAllocator* m_pages = nullptr;
    CmdeckKernelApi m_driver_abi{};

    bool m_has_fb = false;
    FramebufferInfo m_fb{};
    void* m_fb_mapped = nullptr;
    usize m_fb_mapped_bytes = 0u;
    MutByteRef m_vram_wc{};
    UniquePtr<UefiGopDisplayDriver> m_gop_display{};
    DisplayDriver* m_active_display = nullptr;
    GlEs3Driver* m_active_gles3 = nullptr;
    void* m_gles_ctx = nullptr;
    Gles3EnsureFn m_gles_ensure_fn = nullptr;
    Gles3ReleaseFn m_gles_release_fn = nullptr;
    FixedString<48> m_gpu_name{};

    PcieBus m_pci{};
    bool m_pci_ok = false;
    void* m_ecam_virt = nullptr;
    usize m_ecam_bytes = 0u;

    StaticArray<KeyboardSource*, kMaxKeyboards> m_keyboards{};
    usize m_kbd_count = 0u;
    StaticArray<PointerSource*, kMaxPointers> m_pointers{};
    usize m_ptr_count = 0u;
    void* m_hotplug_ctx = nullptr;
    HotplugPollFn m_hotplug_fn = nullptr;
    void* m_usb_tel_ctx = nullptr;
    UsbTelemetryFn m_usb_tel_fn = nullptr;
    void* m_tp_cnt_ctx = nullptr;
    TouchpadCountFn m_tp_cnt_fn = nullptr;

    mutable Mutex m_storage_mu{};
    StaticArray<DiskSlot, kMaxDisks> m_disks{};
    StaticArray<DiskCandidateInfo, kMaxDisks> m_disk_infos{};
    Atomic<usize> m_disk_count{0u};
    PartitionBlockDevice m_data_part{};
    BlockCache m_data_cache{};
    Atomic<bool> m_data_mounted{false};
    PartitionBlockDevice m_boot_part{};
    BlockCache m_boot_cache{};
    Atomic<bool> m_boot_esp_mounted{false};
    FixedString<32> m_blk_name{};

    UniquePtr<AudioDriver> m_active_audio{};
    FixedString<48> m_audio_name{};
    Array<f32> m_audio_rt_ring{};
    Atomic<u32> m_audio_rt_head{0u};
    Atomic<u32> m_audio_rt_tail{0u};
    Atomic<bool> m_audio_rt_stop{false};
    Atomic<bool> m_audio_rt_running{false};
    u64 m_audio_rt_thread = 0u;

    UniquePtr<NetDevice> m_active_nic{};
    void* m_net_hp_ctx = nullptr;
    NetworkHotplugFn m_net_hp_fn = nullptr;
    mutable Mutex m_net_state_mu{};
    bool m_net_started = false;
    bool m_net_up = false;
    bool m_net_init_running = false;
    bool m_net_init_thread_started = false;
    u32 m_net_async_dhcp_ms = 2500u;
    FixedString<128> m_net_async_cmdline{};
    FixedString<32> m_nic_name{};
    FixedString<32> m_ip_str{};
    FixedString<32> m_mac_str{};
    FixedString<48> m_diag_app_name{};
    FixedString<48> m_diag_renderer_name{};

    mutable IrqSpinLock m_svc_lock{};
    StaticArray<RegisteredService, kMaxServices> m_services{};
    usize m_service_count = 0u;
};

#endif // KEEL_FREESTANDING

} // namespace cmdeck
