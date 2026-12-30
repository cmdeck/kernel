#pragma once
#include "cmdeck/abi/prelude.h"

#include "keel/array.h"
#include "keel/core.h"
#include "keel/error.h"
#include "keel/function_ref.h"
#include "keel/ref.h"
#include "keel/static_array.h"
#include "keel/string.h"

namespace cmdeck {

using MacAddr = StaticArray<u8, 6>;

inline constexpr u32 kMinEthernetMtu = 68u;
inline constexpr u32 kDefaultEthernetMtu = 1500u;
inline constexpr u32 kJumboEthernetMtu = 9000u;
inline constexpr u32 kMaxJumboEthernetMtu = 9216u;

inline constexpr usize kEthernetHeaderBytes = 14u;
inline constexpr usize kEthernetVlanBytes = 4u;
inline constexpr usize kEthernetFcsBytes = 4u;
inline constexpr usize kMaxJumboFrameBytes = 9238u; // 9216 payload + 14 L2 + 4 VLAN + 4 pad/FCS

[[nodiscard]] constexpr usize max_eth_frame_for_mtu(u32 l3_mtu) noexcept {
    return as<usize>(l3_mtu) + kEthernetHeaderBytes + kEthernetVlanBytes;
}

struct NetRxFrame {
    ByteRef bytes{};
    bool l3_csum_verified = false;
    bool l4_csum_verified = false;
};

struct NetDeviceStats {
    u64 rx_packets = 0u;
    u64 tx_packets = 0u;
    u64 rx_bytes = 0u;
    u64 tx_bytes = 0u;
    u64 rx_fifo_overruns = 0u;
    u64 rx_desc_overruns = 0u;
    u64 rx_crc_errors = 0u;
    u64 irq_count = 0u;
};

using NetRxWakeFn = void (*)(void* ctx) noexcept;

// Architecture-independent L2 Ethernet device interface implemented by LoopbackNetDevice,
// virtio-net, e1000, e1000e, RTL8168/8125, igc, and USB CDC-ECM/NCM/RTL8153.
class NetDevice {
public:
    virtual ~NetDevice() noexcept = default;

    [[nodiscard]] virtual MacAddr mac_addr() const noexcept = 0;
    [[nodiscard]] virtual u32 mtu() const noexcept { return kDefaultEthernetMtu; }
    [[nodiscard]] virtual u32 max_mtu() const noexcept { return mtu(); }
    [[nodiscard]] virtual Error set_mtu(u32 new_mtu) noexcept {
        return (new_mtu == mtu()) ? Error::ok() : Error{ErrorCode::NotSupported, 0};
    }

    [[nodiscard]] virtual bool is_link_up() const noexcept { return true; }
    [[nodiscard]] virtual StringRef driver_name() const noexcept { return "net"; }
    virtual void append_diag(FixedString<64>& out) const noexcept { keel::discard(out); }
    [[nodiscard]] virtual NetDeviceStats stats() const noexcept { return {}; }

    // Controls L2 multicast reception (01:00:5E:... / LSB of dst_mac[0]).
    [[nodiscard]] virtual Error set_all_multicast(bool enabled) noexcept {
        keel::discard(enabled);
        return Error::ok();
    }

    // Hybrid MSI/MSI-X + NAPI wakeup contract (default: pure polled NIC).
    [[nodiscard]] virtual bool has_rx_irq() const noexcept { return false; }
    virtual void set_rx_wake_callback(NetRxWakeFn fn, void* ctx) noexcept {
        keel::discard(fn);
        keel::discard(ctx);
    }
    virtual void arm_rx_irq() noexcept {}

    // Transmits a single raw Ethernet II frame.
    [[nodiscard]] virtual Error send_frame(ByteRef frame) noexcept = 0;

    // Drains received Ethernet II frames, invoking `on_frame` for each frame. Returns count delivered.
    [[nodiscard]] virtual usize poll_rx(FunctionRef<void(ByteRef)> on_frame) noexcept = 0;

    // Budgeted NAPI drain passing zero-copy DMA slice + hardware checksum offload flags.
    [[nodiscard]] virtual usize poll_rx_meta(FunctionRef<void(const NetRxFrame&)> on_frame,
                                             usize budget) noexcept {
        if (budget == 0u) return 0u;
        return poll_rx([&](ByteRef bytes) {
            if (on_frame) {
                on_frame(NetRxFrame{bytes, false, false});
            }
        });
    }
};

// Deterministic loopback NIC supporting Jumbo Frames up to 9216 MTU on host and bare metal.
class LoopbackNetDevice final : public NetDevice {
public:
    static constexpr usize kMaxFrameBytes = kMaxJumboFrameBytes;
    static constexpr usize kQueueCapacity = 32u;

    explicit LoopbackNetDevice(
        MacAddr mac = MacAddr{u8{0x02}, u8{0x4B}, u8{0x45}, u8{0x45}, u8{0x4C}, u8{0x01}}
    ) noexcept
        : m_mac(mac) {}

    [[nodiscard]] MacAddr mac_addr() const noexcept override { return m_mac; }
    [[nodiscard]] u32 mtu() const noexcept override { return m_mtu; }
    [[nodiscard]] u32 max_mtu() const noexcept override { return kMaxJumboEthernetMtu; }
    [[nodiscard]] Error set_mtu(u32 new_mtu) noexcept override;
    [[nodiscard]] NetDeviceStats stats() const noexcept override { return m_stats; }

    [[nodiscard]] Error send_frame(ByteRef frame) noexcept override;
    [[nodiscard]] usize poll_rx(FunctionRef<void(ByteRef)> on_frame) noexcept override;
    [[nodiscard]] usize poll_rx_meta(FunctionRef<void(const NetRxFrame&)> on_frame,
                                     usize budget) noexcept override;

    [[nodiscard]] usize queued_frames() const noexcept { return m_count; }
    void clear() noexcept;

private:
    [[nodiscard]] bool ensure_storage() noexcept;

    MacAddr m_mac{};
    u32 m_mtu = kDefaultEthernetMtu;
    usize m_head = 0u;
    usize m_tail = 0u;
    usize m_count = 0u;
    NetDeviceStats m_stats{};
    Array<u8> m_slab{};
    StaticArray<u16, kQueueCapacity> m_lengths{};
};

} // namespace cmdeck
