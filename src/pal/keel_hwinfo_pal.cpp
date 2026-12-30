#include "cmdeck/kernel/console_log.h"
#include "cmdeck/kernel/driver_loader.h"
#include "keel/hwinfo.h"
#include "keel/static_array.h"

namespace keel::hwinfo {

Result<Array<PciDeviceInfo>> pci_devices(Allocator* alloc) {
    return Array<PciDeviceInfo>(alloc);
}

Result<Array<UsbDeviceInfo>> usb_devices(Allocator* alloc) {
    return Array<UsbDeviceInfo>(alloc);
}

Result<Array<GpuAdapterInfo>> gpu_adapters(Allocator* alloc) {
    return Array<GpuAdapterInfo>(alloc);
}

Result<Array<KernelModuleInfo>> kernel_modules(Allocator* alloc) {
    Array<KernelModuleInfo> out(alloc);
    StaticArray<cmdeck::DrvModuleInfo, 16> mods{};
    const usize n = cmdeck::drv_list_loaded(mods.as_mut_ref());
    out.reserve(n);
    for (usize i = 0u; i < n; ++i) {
        KernelModuleInfo m{};
        m.name = String::from(mods[i].name.as_ref(), alloc);
        m.path = String::from(mods[i].path.as_ref(), alloc);
        m.size_bytes = as<u64>(mods[i].mapped_pages) * 4096ULL;
        m.ref_count = mods[i].ref_count;
        out.push_back(keel::move(m));
    }
    return out;
}

Result<String> kernel_log(Allocator* alloc) {
    String out(alloc);
    Array<char> buf(alloc);
    buf.resize(cmdeck::kConsoleLogCapacity, '\0');
    u64 startSeq = 0u;
    u64 nextSeq = 0u;
    const usize n = cmdeck::console_log_read_since(0u, buf.as_mut_ref(), startSeq, nextSeq);
    if (n > 0u) {
        out.assign(StringRef(buf.data(), n));
    }
    return out;
}

Result<Array<NetInterfaceInfo>> net_interfaces(Allocator* alloc) {
    return Array<NetInterfaceInfo>(alloc);
}

Result<Array<NetSocketInfo>> net_sockets(Allocator* alloc) {
    return Array<NetSocketInfo>(alloc);
}

Result<Array<String>> net_resolve_dns(StringRef /*host*/, Allocator* alloc) {
    return Array<String>(alloc);
}

Result<PingReport> net_ping(StringRef host, u32 /*count*/, u32 /*timeout_ms*/, Allocator* alloc) {
    PingReport rep{};
    rep.host = String::from(host, alloc);
    rep.rtt_ms = Array<f64>(alloc);
    return rep;
}

} // namespace keel::hwinfo
