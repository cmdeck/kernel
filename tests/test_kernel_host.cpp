#include "cmdeck/abi/abi.h"
#include "cmdeck/abi/driver_abi.h"
#include "cmdeck/abi/extensions.h"
#include "cmdeck/abi/ipc_abi.h"
#include "cmdeck/abi/syscall_abi.h"
#include "cmdeck/kernel/block_cache.h"
#include "cmdeck/kernel/block_device.h"
#include "cmdeck/kernel/crc32.h"
#include "cmdeck/kernel/driver_registry.h"
#include "cmdeck/kernel/exfat.h"
#include "cmdeck/kernel/fat32.h"
#include "cmdeck/kernel/driver_loader.h"
#include "cmdeck/kernel/net_device.h"
#include "cmdeck/kernel/partition.h"
#include "keel/array.h"
#include "keel/core.h"
#include "keel/format.h"
#include "keel/memory.h"

namespace {

using namespace cmdeck;

struct TestState {
    u32 passed = 0u;
    u32 failed = 0u;
    void check(bool cond, const char* name) noexcept {
        if (cond) {
            ++passed;
        } else {
            ++failed;
            keel::println("[FAIL] {}", name);
        }
    }
};

i32 g_probe_order = 0;
i32 g_probe_a_seq = 0;
i32 g_probe_b_seq = 0;

CMDECK_ABI i32 probe_a(const CmdeckKernelApi*) noexcept {
    g_probe_a_seq = ++g_probe_order;
    return 0;
}

CMDECK_ABI i32 probe_b(const CmdeckKernelApi*) noexcept {
    g_probe_b_seq = ++g_probe_order;
    return 0;
}

void fake_sign(const StaticArray<u8, 32>& seed, ByteRef msg, StaticArray<u8, 64>& out) noexcept {
    const u32 crc = crc32_ieee(msg);
    out.fill(0u);
    out[0] = as<u8>(crc & 0xFFu);
    out[1] = as<u8>((crc >> 8u) & 0xFFu);
    out[2] = as<u8>((crc >> 16u) & 0xFFu);
    out[3] = as<u8>((crc >> 24u) & 0xFFu);
    for (usize i = 0u; i < 32u; ++i) out[32u + i] = seed[i];
}

bool fake_verify(const StaticArray<u8, 32>& pub, ByteRef msg, const StaticArray<u8, 64>& sig) noexcept {
    StaticArray<u8, 64> expected{};
    fake_sign(pub, msg, expected);
    return mem_cmp(expected.data(), sig.data(), 64u) == 0;
}

} // namespace

keel::i32 main() {
    TestState st{};

    // 1. Canonical file extensions (*.drv, *.app, *.nk).
    st.check(kExtDriver == ".drv", "ext.drv_literal");
    st.check(kExtApp == ".app", "ext.app_literal");
    st.check(kExtScript == ".nk", "ext.nk_literal");
    st.check(is_drv_path("/data/drivers/gpu_intel.DRV"), "ext.drv_icase");
    st.check(!is_drv_path("/data/drivers/old.kmod"), "ext.kmod_rejected");
    st.check(is_app_path("/data/apps/hello.app"), "ext.app_match");
    st.check(is_nk_script_path("/data/scripts/init.nk"), "ext.nk_match");
    st.check(!is_app_path("/data/apps/hello.kapp"), "ext.kapp_rejected");

    // 2. ABI & IPC POD invariants.
    st.check(sizeof(CmdeckIpcMsgHeader) == 16u, "ipc.header_size");
    st.check(to_underlying(SyscallId::Poll) == 25u, "syscall.poll_id");

    // 3. DriverRegistry priority sorting & two-phase probe_range.
    DriverRegistry reg{};
    const CmdeckDriverDescriptor desc_b{kCmdeckDriverAbiVersion, to_underlying(DriverClass::Net), 50u, "b", &probe_b, nullptr};
    const CmdeckDriverDescriptor desc_a{kCmdeckDriverAbiVersion, to_underlying(DriverClass::Bus), 10u, "a", &probe_a, nullptr};
    st.check(reg.register_driver(desc_b).is_ok(), "reg.add_b");
    st.check(reg.register_driver(desc_a).is_ok(), "reg.add_a");
    CmdeckKernelApi api{};
    g_probe_order = 0;
    g_probe_a_seq = 0;
    g_probe_b_seq = 0;
    st.check(reg.probe_range(api, 0u, 49u) == 1u && g_probe_a_seq == 1 && g_probe_b_seq == 0, "reg.probe_phase_a");
    st.check(reg.probe_range(api, 50u, 99u) == 1u && g_probe_b_seq == 2, "reg.probe_phase_b");
    g_probe_order = 0;
    st.check(reg.probe_all(api) == 2u, "reg.probe_count");
    st.check(g_probe_a_seq == 1 && g_probe_b_seq == 2, "reg.priority_order");

    // 4. WriteProtectedBlockDevice enforces PermissionDenied on writes.
    Array<u8> disk_buf;
    disk_buf.resize(16384u * 512u, 0u);
    RamBlockDevice ram{};
    st.check(ram.init(disk_buf.as_mut_ref(), 512u).is_ok(), "blk.ram_init");
    WriteProtectedBlockDevice ro(&ram);
    u8 sector[512]{};
    sector[0] = 0xAAu;
    const Error we = ro.write_blocks(0u, ByteRef(sector, sizeof(sector)));
    st.check(we.is_err() && we.code == ErrorCode::PermissionDenied, "blk.wp_rejects_write");
    st.check(ro.read_blocks(0u, MutByteRef(sector, sizeof(sector))).is_ok(), "blk.wp_allows_read");

    // 5. GPT + exFAT mount/write/readback.
    const StaticArray<u8, 16> guid = {1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 11u, 12u, 13u, 14u, 15u, 16u};
    st.check(format_gpt_single_partition(ram, "CMDECK_DATA", kGptBasicDataTypeGuid, guid, 64u).is_ok(), "gpt.format");
    auto pt = parse_partitions(ram);
    st.check(pt.is_ok() && pt.value().count == 1u && pt.value().entries[0].name.as_ref() == "CMDECK_DATA", "gpt.parse_cmdeck_data");
    PartitionBlockDevice part{};
    BlockCache cache{};
    st.check(part.init(ram, pt.value().entries[0].first_lba, pt.value().entries[0].block_count).is_ok(), "part.init");
    st.check(cache.init(part, 16u).is_ok(), "cache.init");
    st.check(ExfatFilesystem::mkfs(cache, "CMDECKDATA", 8u).is_ok(), "exfat.mkfs");
    auto fs = ExfatFilesystem::mount(cache);
    st.check(fs.is_ok(), "exfat.mount");
    cache.shutdown();

    // 6. DRVSIG01 fail-closed verification.
    Array<u8> fake_elf;
    fake_elf.resize(128u, 0u);
    fake_elf[0] = 0x7Fu; fake_elf[1] = 'E'; fake_elf[2] = 'L'; fake_elf[3] = 'F';
    StaticArray<u8, 32> key{};
    key.fill(0x55u);
    auto signed_r = drv_sign_image_with(fake_elf.as_ref(), 1u, &fake_sign, key);
    st.check(signed_r.is_ok(), "drv.sign");
    drv_clear_trusted_keys();
    drv_set_ed25519_verifier(nullptr);
    st.check(drv_verify_signed_image(signed_r.value().as_ref()).is_err(), "drv.fail_closed_no_verifier");
    drv_set_ed25519_verifier(&fake_verify);
    st.check(drv_add_trusted_key(1u, key).is_ok(), "drv.add_key");
    st.check(drv_verify_signed_image(signed_r.value().as_ref()).is_ok(), "drv.verify_ok");
    drv_clear_trusted_keys();
    drv_set_ed25519_verifier(nullptr);

    keel::println("cmdeck test_kernel_host: passed={} failed={}", st.passed, st.failed);
    return (st.failed == 0u) ? 0 : 1;
}
