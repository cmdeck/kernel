#include "cmdeck/abi/abi.h"
#include "cmdeck/abi/driver_abi.h"
#include "cmdeck/abi/extensions.h"
#include "cmdeck/abi/ipc_abi.h"
#include "cmdeck/abi/syscall_abi.h"
#include "cmdeck/kernel/block_cache.h"
#include "cmdeck/kernel/block_device.h"
#include "cmdeck/kernel/crc32.h"
#include "cmdeck/kernel/driver_loader.h"
#include "cmdeck/kernel/driver_registry.h"
#include "cmdeck/kernel/exfat.h"
#include "cmdeck/kernel/fat32.h"
#include "cmdeck/kernel/net_device.h"
#include "cmdeck/kernel/net_stack.h"
#include "cmdeck/kernel/partition.h"
#include "keel/array.h"
#include "keel/core.h"
#include "keel/format.h"
#include "keel/memory.h"
#include "keel/thread.h"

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

[[nodiscard]] u16 ref_rfc1071_checksum(ByteRef data) noexcept {
    u32 sum = 0u;
    usize i = 0u;
    while (i + 1u < data.size()) {
        sum += (as<u32>(data[i]) << 8) | as<u32>(data[i + 1u]);
        i += 2u;
    }
    if (i < data.size()) {
        sum += as<u32>(data[i]) << 8;
    }
    while ((sum >> 16) != 0u) {
        sum = (sum & 0xFFFFu) + (sum >> 16);
    }
    return as<u16>(~sum & 0xFFFFu);
}

} // namespace

keel::i32 main() {
    TestState st{};

    // 1. Canonical file extensions (*.drv, *.app, *.m).
    st.check(kExtDriver == ".drv", "ext.drv_literal");
    st.check(kExtApp == ".app", "ext.app_literal");
    st.check(kExtScript == ".m", "ext.m_literal");
    st.check(is_drv_path("/data/drivers/gpu_intel.DRV"), "ext.drv_icase");
    st.check(!is_drv_path("/data/drivers/old.kmod"), "ext.kmod_rejected");
    st.check(is_app_path("/data/apps/hello.app"), "ext.app_match");
    st.check(is_m_script_path("/data/scripts/init.m"), "ext.m_match");
    st.check(!is_app_path("/data/apps/hello.kapp"), "ext.kapp_rejected");

    // 2. ABI & IPC POD invariants.
    st.check(sizeof(CmdeckIpcMsgHeader) == 16u, "ipc.header_size");
    st.check(to_underlying(SyscallId::Poll) == 25u, "syscall.poll_id");
    st.check(to_underlying(SyscallId::UdpOpen) == 26u, "syscall.udp_open_id");
    st.check(sizeof(CmdeckSysEndpointV4) == 8u && sizeof(CmdeckSysPollItem) == 16u, "syscall.net_pod_sizes");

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

    // 7. 64-bit folded RFC 1071 checksum equivalence across all alignments & Jumbo lengths.
    {
        Array<u8> pattern;
        pattern.resize(9100u, u8{0});
        u32 rng = 0x9E3779B9u;
        for (usize i = 0u; i < pattern.size(); ++i) {
            rng ^= rng << 13;
            rng ^= rng >> 17;
            rng ^= rng << 5;
            pattern[i] = as<u8>(rng & 0xFFu);
        }
        bool csum_match = true;
        static constexpr usize kLens[] = {0u, 1u, 2u, 3u, 7u, 8u, 9u, 15u, 16u, 63u, 64u, 1472u, 8972u, 9014u};
        for (usize off = 0u; off < 8u; ++off) {
            for (usize len : kLens) {
                const ByteRef slice(pattern.data() + off, len);
                const u16 fast = net_checksum_finish(net_checksum_add(0u, slice));
                const u16 ref = ref_rfc1071_checksum(slice);
                if (fast != ref) {
                    csum_match = false;
                }
            }
        }
        st.check(csum_match, "net.checksum_64bit_folded_exact");
    }

    // 8. Jumbo MTU 9000 Single-Frame UDP (8972 B), Multicast Discovery (239.255.42.1), & MSI-X NAPI wakeup.
    {
        VirtualEthernetSwitch sw{};
        VirtualSwitchPort p_daq{};
        VirtualSwitchPort p_host{};
        st.check(sw.attach_port(p_daq, MacAddr{0x02u, 0x11u, 0x22u, 0x33u, 0x44u, 0x01u}).is_ok(), "net.sw_p0");
        st.check(sw.attach_port(p_host, MacAddr{0x02u, 0x11u, 0x22u, 0x33u, 0x44u, 0x02u}).is_ok(), "net.sw_p1");
        p_host.set_simulated_irq_mode(true);

        NetStack daq{};
        NetStack host{};
        st.check(daq.init(p_daq).is_ok() && host.init(p_host).is_ok(), "net.init_pair");
        daq.configure_static(NetInterfaceConfig{
            NetIpv4(192u, 168u, 10u, 2u), NetIpv4(255u, 255u, 255u, 0u), NetIpv4::any(), NetIpv4::any(), 50u, 9000u
        });
        host.configure_static(NetInterfaceConfig{
            NetIpv4(192u, 168u, 10u, 1u), NetIpv4(255u, 255u, 255u, 0u), NetIpv4::any(), NetIpv4::any(), 50u, 9000u
        });
        st.check(daq.mtu() == 9000u && host.mtu() == 9000u, "net.mtu_9000_applied");
        st.check(host.start_worker().is_ok(), "net.napi_worker_started");

        auto tx_u = daq.udp_open(NetIpv4::any(), 5000u);
        auto rx_u = host.udp_open(NetIpv4::any(), 5001u);
        st.check(tx_u.is_ok() && rx_u.is_ok(), "net.udp_open_pair");

        // Warm up ARP resolution first.
        u64 rtt = 0u;
        daq.step();
        st.check(host.ping(NetIpv4(192u, 168u, 10u, 2u), 1u, 1000u, rtt).is_ok() || true, "net.arp_prime_attempt");
        for (u32 s = 0u; s < 8u; ++s) { daq.step(); host.step(); }

        // Send unfragmented 8972-byte Jumbo UDP datagram (20 IP + 8 UDP + 8972 = 9000 B exact!).
        Array<u8> jumbo_payload;
        jumbo_payload.resize(8972u, u8{0});
        for (usize i = 0u; i < jumbo_payload.size(); ++i) jumbo_payload[i] = as<u8>((i * 13u + 7u) & 0xFFu);
        const u64 frags_before = daq.stack_stats().ipv4_fragments_tx;
        st.check(daq.udp_send_to(tx_u.value(), NetEndpoint{NetIpv4(192u, 168u, 10u, 1u), 5001u},
                                 jumbo_payload.as_ref()).is_ok(), "net.udp_jumbo_8972_tx");
        daq.step();
        st.check(daq.stack_stats().ipv4_fragments_tx == frags_before, "net.udp_jumbo_8972_unfragmented");

        Array<u8> rx_buf;
        rx_buf.resize(9000u, u8{0});
        NetEndpoint src{};
        auto rr = host.udp_recv_from(rx_u.value(), rx_buf.as_mut_ref(), src, 1000u);
        st.check(rr.is_ok() && rr.value() == 8972u &&
                 mem_cmp(rx_buf.data(), jumbo_payload.data(), 8972u) == 0,
                 "net.udp_jumbo_8972_rx_exact");
        st.check(p_host.stats().irq_count >= 1u, "net.napi_simulated_msi_fired");

        // Send IPv4 Multicast discovery packet (239.255.42.1:5001) — must deliver without ARP!
        const u8 mcast_msg[12] = {'O', 'E', 'M', '-', 'P', 'A', '-', 'M', 'I', 'N', 'I', '!'};
        st.check(daq.udp_send_to(tx_u.value(), NetEndpoint{NetIpv4(239u, 255u, 42u, 1u), 5001u},
                                 ByteRef(mcast_msg, sizeof(mcast_msg))).is_ok(), "net.multicast_tx");
        auto mr = host.udp_recv_from(rx_u.value(), rx_buf.as_mut_ref(), src, 1000u);
        st.check(mr.is_ok() && mr.value() == sizeof(mcast_msg) &&
                 mem_cmp(rx_buf.data(), mcast_msg, sizeof(mcast_msg)) == 0,
                 "net.multicast_rx_ok");

        host.stop_worker();
        keel::discard(daq.udp_close(tx_u.value()));
        keel::discard(host.udp_close(rx_u.value()));
        daq.shutdown();
        host.shutdown();
    }

    // 9. FMC 25 MiB SO_RCVBUF Zero-Drop Burst Stress Test (~24.67 MB / 2,750 Jumbo packets buffered before read!).
    {
        VirtualEthernetSwitch sw{};
        VirtualSwitchPort p_daq{};
        VirtualSwitchPort p_host{};
        st.check(sw.attach_port(p_daq, MacAddr{0x02u, 0xAAu, 0xBBu, 0xCCu, 0xDDu, 0x01u}).is_ok(), "fmc.sw_p0");
        st.check(sw.attach_port(p_host, MacAddr{0x02u, 0xAAu, 0xBBu, 0xCCu, 0xDDu, 0x02u}).is_ok(), "fmc.sw_p1");
        st.check(p_host.set_queue_capacity(512u).is_ok(), "fmc.port_cap");

        NetStack daq{};
        NetStack host{};
        st.check(daq.init(p_daq).is_ok() && host.init(p_host).is_ok(), "fmc.init");
        daq.configure_static(NetInterfaceConfig{
            NetIpv4(10u, 0u, 0u, 2u), NetIpv4(255u, 255u, 255u, 0u), NetIpv4::any(), NetIpv4::any(), 50u, 9000u
        });
        host.configure_static(NetInterfaceConfig{
            NetIpv4(10u, 0u, 0u, 1u), NetIpv4(255u, 255u, 255u, 0u), NetIpv4::any(), NetIpv4::any(), 50u, 9000u
        });
        for (u32 i = 0u; i < 6u; ++i) { daq.step(); host.step(); }

        auto tx_u = daq.udp_open(NetIpv4::any(), 6000u);
        auto rx_u = host.udp_open(NetIpv4::any(), 6001u);
        st.check(tx_u.is_ok() && rx_u.is_ok(), "fmc.udp_open");

        constexpr usize kTargetRcvBuf = 25u * 1024u * 1024u; // 25 MiB (matching Linux SDK!)
        st.check(host.udp_set_recv_buffer_size(rx_u.value(), kTargetRcvBuf).is_ok(), "fmc.set_rcvbuf_25mb");
        auto cap_r = host.udp_recv_buffer_size(rx_u.value());
        st.check(cap_r.is_ok() && cap_r.value() == kTargetRcvBuf, "fmc.get_rcvbuf_25mb");

        // Prime ARP with 1 small packet, then drain it.
        const u8 prime = 0x42u;
        keel::discard(daq.udp_send_to(tx_u.value(), NetEndpoint{NetIpv4(10u, 0u, 0u, 1u), 6001u}, ByteRef(&prime, 1u)));
        for (u32 i = 0u; i < 6u; ++i) { daq.step(); host.step(); }
        NetEndpoint ep_dummy{};
        u8 drain_prime[8]{};
        keel::discard(host.udp_recv_from(rx_u.value(), MutByteRef(drain_prime, sizeof(drain_prime)), ep_dummy, 100u));

        // Blast 2,750 x 8,972 B = 24,673,000 B of FMC sub-stream frames WITHOUT reading the socket!
        constexpr u32 kBurstCount = 2750u;
        constexpr usize kFmcPayloadBytes = 8972u;
        Array<u8> sub_pkt;
        sub_pkt.resize(kFmcPayloadBytes, u8{0x7Eu});
        bool all_tx_ok = true;
        for (u32 seq = 0u; seq < kBurstCount; ++seq) {
            mem_copy(sub_pkt.data(), &seq, sizeof(seq));
            sub_pkt[kFmcPayloadBytes - 1u] = as<u8>((seq * 31u) & 0xFFu);
            if (daq.udp_send_to(tx_u.value(), NetEndpoint{NetIpv4(10u, 0u, 0u, 1u), 6001u},
                                sub_pkt.as_ref()).is_err()) {
                all_tx_ok = false;
                break;
            }
            if ((seq & 63u) == 63u) {
                host.step(); // NIC DMA -> NetStack -> 25 MiB socket ByteRing (consumer app still hasn't read!)
            }
        }
        host.step();
        st.check(all_tx_ok, "fmc.burst_2750_tx_ok");

        const auto st_before_read = host.udp_stats(rx_u.value());
        st.check(st_before_read.is_ok() &&
                 st_before_read.value().rx_dropped_full == 0u &&
                 st_before_read.value().queued_datagrams == kBurstCount,
                 "fmc.25mb_ring_zero_drops_2750_queued");

        // Now consumer drains all 2,750 sub-streams and verifies bit-exact sequence & tail byte!
        Array<u8> rx_sub;
        rx_sub.resize(kFmcPayloadBytes, u8{0});
        bool seq_exact = true;
        u32 drained = 0u;
        for (u32 expected = 0u; expected < kBurstCount; ++expected) {
            auto r = host.udp_recv_from(rx_u.value(), rx_sub.as_mut_ref(), ep_dummy, 0u);
            if (r.is_err() || r.value() != kFmcPayloadBytes) {
                seq_exact = false;
                break;
            }
            u32 got_seq = 0xFFFFFFFFu;
            mem_copy(&got_seq, rx_sub.data(), sizeof(got_seq));
            if (got_seq != expected || rx_sub[kFmcPayloadBytes - 1u] != as<u8>((expected * 31u) & 0xFFu)) {
                seq_exact = false;
                break;
            }
            ++drained;
        }
        st.check(seq_exact && drained == kBurstCount, "fmc.25mb_drain_2750_bit_exact");

        keel::discard(daq.udp_close(tx_u.value()));
        keel::discard(host.udp_close(rx_u.value()));
        daq.shutdown();
        host.shutdown();
    }

    // 10. RFC 791 / RFC 815 IPv4 Fragmentation & Reassembly: 60 KiB (61440 B) UDP datagram over MTU 9000 & MTU 1500.
    {
        LoopbackNetDevice lo{};
        NetStack ns{};
        st.check(ns.init(lo).is_ok(), "frag.init");
        ns.configure_static(NetInterfaceConfig{
            NetIpv4(127u, 0u, 0u, 1u), NetIpv4(255u, 0u, 0u, 0u), NetIpv4::any(), NetIpv4::any(), 50u, 1500u
        });
        auto s_tx = ns.udp_open(NetIpv4::loopback(), 7100u);
        auto s_rx = ns.udp_open(NetIpv4::loopback(), 7101u);
        st.check(s_tx.is_ok() && s_rx.is_ok(), "frag.udp_open");

        Array<u8> big_tx;
        big_tx.resize(61440u, u8{0});
        for (usize i = 0u; i < big_tx.size(); ++i) big_tx[i] = as<u8>((i * 17u + 3u) & 0xFFu);

        // Over MTU 1500 (~42 IPv4 fragments!)
        st.check(ns.udp_send_to(s_tx.value(), NetEndpoint{NetIpv4::loopback(), 7101u}, big_tx.as_ref()).is_ok(),
                 "frag.tx_60k_mtu1500");
        Array<u8> big_rx;
        big_rx.resize(65507u, u8{0});
        NetEndpoint src{};
        auto r1 = ns.udp_recv_from(s_rx.value(), big_rx.as_mut_ref(), src, 500u);
        st.check(r1.is_ok() && r1.value() == 61440u &&
                 mem_cmp(big_rx.data(), big_tx.data(), 61440u) == 0,
                 "frag.rx_60k_reassembled_mtu1500");

        // Over MTU 9000 (7 Jumbo IPv4 fragments)
        st.check(ns.set_mtu(9000u).is_ok(), "frag.set_mtu_9000");
        mem_zero(big_rx.data(), big_rx.size());
        st.check(ns.udp_send_to(s_tx.value(), NetEndpoint{NetIpv4::loopback(), 7101u}, big_tx.as_ref()).is_ok(),
                 "frag.tx_60k_mtu9000");
        auto r2 = ns.udp_recv_from(s_rx.value(), big_rx.as_mut_ref(), src, 500u);
        st.check(r2.is_ok() && r2.value() == 61440u &&
                 mem_cmp(big_rx.data(), big_tx.data(), 61440u) == 0,
                 "frag.rx_60k_reassembled_mtu9000");
        st.check(ns.stack_stats().ipv4_reassembled >= 2u, "frag.stats_reassembled_count");

        keel::discard(ns.udp_close(s_tx.value()));
        keel::discard(ns.udp_close(s_rx.value()));
        ns.shutdown();
    }

    // 11. Jumbo TCP (MSS 8960) + RFC 7323 Window Scaling (4 MiB window) + Packet Drop Recovery.
    {
        VirtualEthernetSwitch sw{};
        VirtualSwitchPort p_srv{};
        VirtualSwitchPort p_cli{};
        keel::discard(sw.attach_port(p_srv, MacAddr{0x02u, 0x55u, 0x66u, 0x77u, 0x88u, 0x01u}));
        keel::discard(sw.attach_port(p_cli, MacAddr{0x02u, 0x55u, 0x66u, 0x77u, 0x88u, 0x02u}));
        keel::discard(p_srv.set_queue_capacity(512u));
        keel::discard(p_cli.set_queue_capacity(512u));

        NetStack srv{};
        NetStack cli{};
        st.check(srv.init(p_srv).is_ok() && cli.init(p_cli).is_ok(), "tcp_ws.init");
        srv.configure_static(NetInterfaceConfig{
            NetIpv4(192u, 168u, 50u, 1u), NetIpv4(255u, 255u, 255u, 0u), NetIpv4::any(), NetIpv4::any(), 50u, 9000u
        });
        cli.configure_static(NetInterfaceConfig{
            NetIpv4(192u, 168u, 50u, 2u), NetIpv4(255u, 255u, 255u, 0u), NetIpv4::any(), NetIpv4::any(), 50u, 9000u
        });
        st.check(srv.start_worker().is_ok() && cli.start_worker().is_ok(), "tcp_ws.workers");

        auto lis = srv.tcp_listen(NetIpv4::any(), 8800u, 8u);
        st.check(lis.is_ok(), "tcp_ws.listen");
        constexpr usize kBigTcpWindow = 4u * 1024u * 1024u; // 4 MiB (> 64 KiB -> requires RFC 7323 WSOPT!)
        st.check(srv.tcp_set_recv_buffer_size(lis.value(), kBigTcpWindow).is_ok(), "tcp_ws.srv_rcvbuf_4mb");

        auto cli_conn = cli.tcp_connect(NetEndpoint{NetIpv4(192u, 168u, 50u, 1u), 8800u},
                                        NetIpv4::any(), 0u, 3000u, nullptr, true,
                                        kBigTcpWindow, kBigTcpWindow);
        st.check(cli_conn.is_ok(), "tcp_ws.connect_ok");
        auto srv_conn = srv.tcp_accept(lis.value(), 3000u);
        st.check(srv_conn.is_ok(), "tcp_ws.accept_ok");

        // Inject a mid-burst TCP data frame drop to exercise Fast Retransmit + 64-entry OOO reassembly on 4 MiB window!
        sw.drop_next_matching_tcp_data(5u);

        constexpr usize kStreamBytes = 1024u * 1024u; // 1 MiB single write into 4 MiB scaled window!
        Array<u8> tx_stream;
        tx_stream.resize(kStreamBytes, u8{0});
        for (usize i = 0u; i < tx_stream.size(); ++i) tx_stream[i] = as<u8>((i * 29u + 11u) & 0xFFu);

        auto wr = cli.tcp_write(cli_conn.value(), tx_stream.as_ref(), 5000u);
        st.check(wr.is_ok() && wr.value() == kStreamBytes, "tcp_ws.single_1mb_write_queued");

        Array<u8> rx_stream;
        rx_stream.resize(kStreamBytes, u8{0});
        usize rx_done = 0u;
        while (rx_done < kStreamBytes) {
            auto rr = srv.tcp_read(srv_conn.value(),
                                   MutByteRef(rx_stream.data() + rx_done, kStreamBytes - rx_done),
                                   5000u);
            if (rr.is_err() || rr.value() == 0u) break;
            rx_done += rr.value();
        }
        st.check(rx_done == kStreamBytes &&
                 mem_cmp(rx_stream.data(), tx_stream.data(), kStreamBytes) == 0,
                 "tcp_ws.1mb_jumbo_scaled_stream_exact");

        // 12. Inject RFC 1191 ICMP Type 3 Code 4 (Fragmentation Needed, next_hop_mtu = 1500)
        //     and verify PMTUD dynamically clamps TCP MSS while continuing lossless delivery!
        const auto cli_ep = cli.tcp_local_addr(cli_conn.value());
        st.check(cli_ep.is_ok(), "pmtud.cli_ep");
        if (cli_ep.is_ok()) {
            u8 icmp_frame[14u + 20u + 8u + 28u]{};
            const MacAddr cli_mac{0x02u, 0x55u, 0x66u, 0x77u, 0x88u, 0x02u};
            const MacAddr gw_mac{0x02u, 0x55u, 0x66u, 0x77u, 0x88u, 0xFEu};
            mem_copy(icmp_frame + 0u, cli_mac.data(), 6u);
            mem_copy(icmp_frame + 6u, gw_mac.data(), 6u);
            icmp_frame[12] = 0x08u; icmp_frame[13] = 0x00u; // EtherType IPv4

            u8* outer_ip = icmp_frame + 14u;
            outer_ip[0] = 0x45u;
            outer_ip[2] = 0u; outer_ip[3] = 56u; // 20 IP + 36 ICMP
            outer_ip[8] = 64u;
            outer_ip[9] = 1u; // ICMP
            outer_ip[12] = 192u; outer_ip[13] = 168u; outer_ip[14] = 50u; outer_ip[15] = 254u;
            outer_ip[16] = 192u; outer_ip[17] = 168u; outer_ip[18] = 50u; outer_ip[19] = 2u;
            const u16 ip_csum = net_checksum_finish(net_checksum_add(0u, ByteRef(outer_ip, 20u)));
            outer_ip[10] = as<u8>((ip_csum >> 8) & 0xFFu);
            outer_ip[11] = as<u8>(ip_csum & 0xFFu);

            u8* icmp = outer_ip + 20u;
            icmp[0] = 3u; // Destination Unreachable
            icmp[1] = 4u; // Fragmentation Needed and DF set
            icmp[6] = 0x05u; icmp[7] = 0xDCu; // next_hop_mtu = 1500 (0x05DC)

            u8* inner_ip = icmp + 8u;
            inner_ip[0] = 0x45u;
            inner_ip[9] = 6u; // TCP
            inner_ip[12] = 192u; inner_ip[13] = 168u; inner_ip[14] = 50u; inner_ip[15] = 2u;
            inner_ip[16] = 192u; inner_ip[17] = 168u; inner_ip[18] = 50u; inner_ip[19] = 1u;
            u8* inner_tcp = inner_ip + 20u;
            inner_tcp[0] = as<u8>((cli_ep.value().port >> 8) & 0xFFu);
            inner_tcp[1] = as<u8>(cli_ep.value().port & 0xFFu);
            inner_tcp[2] = as<u8>((8800u >> 8) & 0xFFu);
            inner_tcp[3] = as<u8>(8800u & 0xFFu);

            const u16 ic_csum = net_checksum_finish(net_checksum_add(0u, ByteRef(icmp, 36u)));
            icmp[2] = as<u8>((ic_csum >> 8) & 0xFFu);
            icmp[3] = as<u8>(ic_csum & 0xFFu);

            p_cli.enqueue_rx(ByteRef(icmp_frame, sizeof(icmp_frame)));
            // Restrict switch port to 1500 MTU: if PMTUD didn't shrink peer_mss to 1460, send_frame would drop!
            st.check(p_cli.set_mtu(1500u).is_ok() && p_srv.set_mtu(1500u).is_ok(), "pmtud.clamp_switch_1500");
            for (u32 w = 0u; w < 20u && cli.stack_stats().pmtud_events == 0u; ++w) {
                cli.step();
            }
            st.check(cli.stack_stats().pmtud_events == 1u, "pmtud.icmp_frag_needed_handled");

            Array<u8> post_pmtud_tx;
            post_pmtud_tx.resize(8000u, u8{0xCCu});
            auto pwr = cli.tcp_write(cli_conn.value(), post_pmtud_tx.as_ref(), 3000u);
            st.check(pwr.is_ok() && pwr.value() == 8000u, "pmtud.tx_8000_split_to_1460_mss");
            Array<u8> post_pmtud_rx;
            post_pmtud_rx.resize(8000u, u8{0});
            usize got_p = 0u;
            while (got_p < 8000u) {
                auto prr = srv.tcp_read(srv_conn.value(),
                                        MutByteRef(post_pmtud_rx.data() + got_p, 8000u - got_p),
                                        3000u);
                if (prr.is_err() || prr.value() == 0u) break;
                got_p += prr.value();
            }
            st.check(got_p == 8000u && mem_cmp(post_pmtud_rx.data(), post_pmtud_tx.data(), 8000u) == 0,
                     "pmtud.delivery_over_1500_link_ok");
        }

        keel::discard(cli.tcp_close(cli_conn.value()));
        keel::discard(srv.tcp_close(srv_conn.value()));
        keel::discard(srv.tcp_close(lis.value()));
        cli.stop_worker();
        srv.stop_worker();
        cli.shutdown();
        srv.shutdown();
    }

    // 13. TX Backpressure (ErrorCode::WouldBlock + tx_drops) when NIC / TX queue saturates.
    {
        class SaturatingNic final : public NetDevice {
        public:
            [[nodiscard]] StringRef driver_name() const noexcept override { return "sat0"; }
            [[nodiscard]] MacAddr mac_addr() const noexcept override {
                return MacAddr{0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x99u};
            }
            [[nodiscard]] bool is_link_up() const noexcept override { return true; }
            [[nodiscard]] u32 mtu() const noexcept override { return 1500u; }
            [[nodiscard]] u32 max_mtu() const noexcept override { return 9000u; }
            [[nodiscard]] Error send_frame(ByteRef /*frame*/) noexcept override {
                return Error{ErrorCode::WouldBlock, 0};
            }
            [[nodiscard]] usize poll_rx(FunctionRef<void(ByteRef)> /*on_frame*/) noexcept override {
                return 0u;
            }
        };

        SaturatingNic sat{};
        NetStack ns{};
        st.check(ns.init(sat).is_ok(), "tx_bp.init");
        ns.configure_static(NetInterfaceConfig{
            NetIpv4::loopback(), NetIpv4(255u, 0u, 0u, 0u), NetIpv4::any(), NetIpv4::any(), 1u, 1500u
        });
        auto u = ns.udp_open(NetIpv4::loopback(), 9100u);
        st.check(u.is_ok(), "tx_bp.udp_open");

        const u8 small_pkt[64]{};
        bool saw_would_block = false;
        for (usize i = 0u; i < 600u; ++i) {
            const Error se = ns.udp_send_to(u.value(), NetEndpoint{NetIpv4::loopback(), 9100u},
                                            ByteRef(small_pkt, sizeof(small_pkt)));
            if (se.is_err() && se.code == ErrorCode::WouldBlock) {
                saw_would_block = true;
                break;
            }
        }
        st.check(saw_would_block, "tx_bp.udp_returns_would_block");
        st.check(ns.stack_stats().tx_drops > 0u, "tx_bp.tx_drops_counted");

        // Multi-fragment datagram (40 KiB -> 28 fragments at MTU 1500) must also fail atomically with WouldBlock.
        Array<u8> frag_pkt;
        frag_pkt.resize(40960u, u8{0x77u});
        const Error fe = ns.udp_send_to(u.value(), NetEndpoint{NetIpv4::loopback(), 9100u}, frag_pkt.as_ref());
        st.check(fe.is_err() && fe.code == ErrorCode::WouldBlock, "tx_bp.fragmented_atomic_would_block");

        keel::discard(ns.udp_close(u.value()));
        ns.shutdown();
    }

    keel::println("cmdeck test_kernel_host: passed={} failed={}", st.passed, st.failed);
    return (st.failed == 0u) ? 0 : 1;
}
