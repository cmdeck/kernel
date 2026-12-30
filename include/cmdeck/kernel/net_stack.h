#pragma once
#include "cmdeck/abi/prelude.h"

#include "keel/atomic.h"
#include "cmdeck/kernel/net_device.h"
#include "keel/core.h"
#include "keel/error.h"
#include "keel/memory.h"
#include "keel/result.h"
#include "keel/small_array.h"
#include "keel/smart_ptr.h"
#include "keel/static_array.h"
#include "keel/string.h"
#include "keel/sync.h"

namespace cmdeck {

namespace detail {
struct NetStackState;
} // namespace detail

inline constexpr u64 kInvalidNetHandle = 0xFFFFFFFFFFFFFFFFULL;
inline constexpr u64 kNetInfiniteTimeoutMs = 0xFFFFFFFFFFFFFFFFULL;

struct NetIpv4 {
    StaticArray<u8, 4> octets{};

    constexpr NetIpv4() noexcept = default;
    constexpr NetIpv4(u8 a, u8 b, u8 c, u8 d) noexcept : octets{a, b, c, d} {}

    [[nodiscard]] static constexpr NetIpv4 any() noexcept { return NetIpv4(0u, 0u, 0u, 0u); }
    [[nodiscard]] static constexpr NetIpv4 loopback() noexcept { return NetIpv4(127u, 0u, 0u, 1u); }
    [[nodiscard]] static constexpr NetIpv4 broadcast() noexcept { return NetIpv4(255u, 255u, 255u, 255u); }

    [[nodiscard]] static constexpr NetIpv4 from_u32_host(u32 v) noexcept {
        return NetIpv4(as<u8>((v >> 24) & 0xFFu),
                       as<u8>((v >> 16) & 0xFFu),
                       as<u8>((v >> 8) & 0xFFu),
                       as<u8>(v & 0xFFu));
    }

    [[nodiscard]] constexpr u32 to_u32_host() const noexcept {
        return (as<u32>(octets[0]) << 24) |
               (as<u32>(octets[1]) << 16) |
               (as<u32>(octets[2]) << 8) |
               as<u32>(octets[3]);
    }

    [[nodiscard]] constexpr u32 to_u32_be() const noexcept {
        return as<u32>(octets[0]) |
               (as<u32>(octets[1]) << 8) |
               (as<u32>(octets[2]) << 16) |
               (as<u32>(octets[3]) << 24);
    }

    [[nodiscard]] constexpr bool is_unspecified() const noexcept { return to_u32_host() == 0u; }
    [[nodiscard]] constexpr bool is_loopback() const noexcept { return octets[0] == 127u; }
    [[nodiscard]] constexpr bool is_broadcast() const noexcept { return to_u32_host() == 0xFFFFFFFFu; }
    [[nodiscard]] constexpr bool is_multicast() const noexcept { return (octets[0] & 0xF0u) == 0xE0u; }

    [[nodiscard]] constexpr bool operator==(const NetIpv4& other) const noexcept {
        return octets[0] == other.octets[0] &&
               octets[1] == other.octets[1] &&
               octets[2] == other.octets[2] &&
               octets[3] == other.octets[3];
    }
    [[nodiscard]] constexpr bool operator!=(const NetIpv4& other) const noexcept { return !(*this == other); }
};

struct NetEndpoint {
    NetIpv4 ip{};
    u16 port = 0u;

    constexpr NetEndpoint() noexcept = default;
    constexpr NetEndpoint(NetIpv4 addr, u16 p) noexcept : ip(addr), port(p) {}

    [[nodiscard]] constexpr bool operator==(const NetEndpoint& other) const noexcept {
        return ip == other.ip && port == other.port;
    }
    [[nodiscard]] constexpr bool operator!=(const NetEndpoint& other) const noexcept {
        return !(*this == other);
    }
};

struct NetInterfaceConfig {
    NetIpv4 local_ip{};
    NetIpv4 netmask{255u, 255u, 255u, 0u};
    NetIpv4 gateway{};
    NetIpv4 dns_server{};
    u32 time_wait_ms = 50u;
    u32 mtu = kDefaultEthernetMtu;
};

enum class NetPollingMode : u8 {
    Adaptive = 0u,
    RealTimeLowLatency = 1u,
};

struct UdpSocketStats {
    u64 rx_datagrams = 0u;
    u64 rx_bytes = 0u;
    u64 rx_dropped_full = 0u;
    usize queued_datagrams = 0u;
    usize queued_bytes = 0u;
    usize capacity_bytes = 0u;
};

struct NetStackStats {
    u64 rx_frames = 0u;
    u64 tx_frames = 0u;
    u64 tx_drops = 0u;
    u64 rx_csum_hw_verified = 0u;
    u64 ipv4_fragments_rx = 0u;
    u64 ipv4_reassembled = 0u;
    u64 ipv4_fragments_tx = 0u;
    u64 pmtud_events = 0u;
};

enum class NetPollEvents : u16 {
    None = 0u,
    Readable = 1u << 0,
    Writable = 1u << 1,
    Error = 1u << 2,
    Hangup = 1u << 3,
};

[[nodiscard]] constexpr NetPollEvents operator|(NetPollEvents a, NetPollEvents b) noexcept {
    return from_underlying<NetPollEvents>(to_underlying(a) | to_underlying(b));
}

[[nodiscard]] constexpr NetPollEvents operator&(NetPollEvents a, NetPollEvents b) noexcept {
    return from_underlying<NetPollEvents>(to_underlying(a) & to_underlying(b));
}

constexpr NetPollEvents& operator|=(NetPollEvents& a, NetPollEvents b) noexcept {
    a = a | b;
    return a;
}

[[nodiscard]] constexpr bool has_net_event(NetPollEvents events, NetPollEvents bit) noexcept {
    return (to_underlying(events) & to_underlying(bit)) != 0u;
}

struct NetPollItem {
    u64 handle = kInvalidNetHandle;
    NetPollEvents requested = NetPollEvents::None;
    NetPollEvents revents = NetPollEvents::None;
};

enum class NetShutdownMode : u8 {
    Read = 0u,
    Write = 1u,
    Both = 2u,
};

class VirtualEthernetSwitch;

// A virtual L2 Ethernet port attached to a VirtualEthernetSwitch (supports Jumbo MTU up to 9216
// and optional simulated MSI-X NAPI wakeup for deterministic host unit testing).
class VirtualSwitchPort final : public NetDevice {
public:
    static constexpr usize kMaxFrameBytes = kMaxJumboFrameBytes;
    static constexpr usize kQueueCapacity = 256u;

    VirtualSwitchPort() noexcept = default;
    ~VirtualSwitchPort() noexcept override = default;

    VirtualSwitchPort(const VirtualSwitchPort&) = delete;
    VirtualSwitchPort& operator=(const VirtualSwitchPort&) = delete;
    VirtualSwitchPort(VirtualSwitchPort&&) = delete;
    VirtualSwitchPort& operator=(VirtualSwitchPort&&) = delete;

    [[nodiscard]] MacAddr mac_addr() const noexcept override { return m_mac; }
    [[nodiscard]] u32 mtu() const noexcept override { return m_mtu; }
    [[nodiscard]] u32 max_mtu() const noexcept override { return kMaxJumboEthernetMtu; }
    [[nodiscard]] Error set_mtu(u32 new_mtu) noexcept override;
    [[nodiscard]] NetDeviceStats stats() const noexcept override;

    [[nodiscard]] bool has_rx_irq() const noexcept override {
        return m_sim_irq_enabled.load(MemoryOrder::Acquire);
    }
    void set_rx_wake_callback(NetRxWakeFn fn, void* ctx) noexcept override;
    void arm_rx_irq() noexcept override;
    void set_simulated_irq_mode(bool enabled) noexcept;
    [[nodiscard]] Error set_queue_capacity(usize max_frames) noexcept;

    [[nodiscard]] Error send_frame(ByteRef frame) noexcept override;
    [[nodiscard]] usize poll_rx(FunctionRef<void(ByteRef)> on_frame) noexcept override;
    [[nodiscard]] usize poll_rx_meta(FunctionRef<void(const NetRxFrame&)> on_frame,
                                     usize budget) noexcept override;

    void enqueue_rx(ByteRef frame) noexcept;
    void clear_rx() noexcept;

private:
    friend class VirtualEthernetSwitch;

    [[nodiscard]] bool ensure_storage_locked() noexcept;
    void attach(VirtualEthernetSwitch* sw, usize port_idx, MacAddr mac) noexcept;

    mutable Mutex m_mu{};
    VirtualEthernetSwitch* m_switch = nullptr;
    usize m_port_idx = 0u;
    MacAddr m_mac{};
    u32 m_mtu = kDefaultEthernetMtu;
    usize m_capacity = kQueueCapacity;
    usize m_head = 0u;
    usize m_tail = 0u;
    usize m_count = 0u;
    NetDeviceStats m_stats{};
    Array<u8> m_rx_slab{};
    Array<u16> m_rx_lens{};
    Array<u8> m_poll_scratch{};
    Atomic<bool> m_sim_irq_enabled{false};
    Atomic<bool> m_irq_armed{false};
    NetRxWakeFn m_wake_fn = nullptr;
    void* m_wake_ctx = nullptr;
};

// In-memory 4-port L2 Ethernet switch with deterministic TCP drop/reorder fault injection.
class VirtualEthernetSwitch {
public:
    static constexpr usize kMaxPorts = 4u;

    VirtualEthernetSwitch() noexcept = default;
    ~VirtualEthernetSwitch() noexcept = default;

    VirtualEthernetSwitch(const VirtualEthernetSwitch&) = delete;
    VirtualEthernetSwitch& operator=(const VirtualEthernetSwitch&) = delete;
    VirtualEthernetSwitch(VirtualEthernetSwitch&&) = delete;
    VirtualEthernetSwitch& operator=(VirtualEthernetSwitch&&) = delete;

    [[nodiscard]] Error attach_port(VirtualSwitchPort& port, MacAddr mac) noexcept;

    // Drops the N-th (1-based) forwarded TCP segment carrying payload bytes once.
    void drop_next_matching_tcp_data(u32 nth_data_frame) noexcept;

    // Holds the N-th (1-based) forwarded TCP payload segment and delivers it after `release_after_frames` later frames.
    void delay_next_matching_tcp_data(u32 nth_data_frame, u32 release_after_frames) noexcept;

    // Drops the next forwarded pure TCP ACK (no payload, flags == ACK) once.
    void drop_next_pure_tcp_ack() noexcept;

    void reset_fault_injection() noexcept;

private:
    friend class VirtualSwitchPort;

    void forward_from(usize src_port_idx, ByteRef frame) noexcept;

    struct DelayedFrame {
        bool active = false;
        usize src_port_idx = 0u;
        u32 countdown = 0u;
        usize length = 0u;
        Array<u8> bytes{};
    };

    Mutex m_mu{};
    StaticArray<VirtualSwitchPort*, kMaxPorts> m_ports{};
    usize m_port_count = 0u;

    u32 m_tcp_data_seen = 0u;
    u32 m_drop_nth = 0u;
    u32 m_delay_nth = 0u;
    u32 m_delay_release_after = 0u;
    bool m_drop_next_pure_ack = false;
    DelayedFrame m_delayed{};
    Array<u8> m_release_scratch{};
};

// Pure zero-dependency TCP/IP network stack:
//   - Ethernet II (Unicast, Broadcast, RFC 1112 Multicast, Jumbo MTU up to 9216)
//   - Single-Copy NAPI RX pipeline + Hybrid MSI/MSI-X WaitQueue wakeup
//   - ARP, IPv4 (RFC 791 Fragmentation & RFC 815 Reassembly up to 64 KiB), ICMP & PMTUD
//   - UDP with dynamically resizable ByteRing SO_RCVBUF up to 64 MiB (25+ MiB FMC streaming)
//   - RFC 9293 + RFC 7323 TCP (Window Scaling up to 64 MiB, dynamic Jumbo MSS up to 8960)
//   - DHCPv4, DNS
class NetStack {
public:
    NetStack() noexcept = default;
    ~NetStack() noexcept;

    NetStack(const NetStack&) = delete;
    NetStack& operator=(const NetStack&) = delete;
    NetStack(NetStack&&) = delete;
    NetStack& operator=(NetStack&&) = delete;

    [[nodiscard]] Error init(NetDevice& dev, Allocator* alloc = nullptr) noexcept;
    void shutdown() noexcept;
    [[nodiscard]] bool is_initialized() const noexcept { return m_state != nullptr; }

    [[nodiscard]] Error start_worker() noexcept;
    void stop_worker() noexcept;
    void set_polling_mode(NetPollingMode mode) noexcept;
    [[nodiscard]] NetPollingMode polling_mode() const noexcept;

    void step() noexcept;
    [[nodiscard]] usize step_poll() noexcept;
    void step_if_unmanaged() noexcept;

    void configure_static(const NetInterfaceConfig& cfg) noexcept;
    [[nodiscard]] NetInterfaceConfig config() const noexcept;
    void set_dns_server(NetIpv4 dns) noexcept;

    [[nodiscard]] u32 mtu() const noexcept;
    [[nodiscard]] u32 max_mtu() const noexcept;
    [[nodiscard]] Error set_mtu(u32 new_mtu) noexcept;
    [[nodiscard]] NetStackStats stack_stats() const noexcept;
    [[nodiscard]] NetDeviceStats device_stats() const noexcept;

    [[nodiscard]] Error dhcp_configure(u64 timeout_ms = 5000u) noexcept;
    [[nodiscard]] Error ping(NetIpv4 dst, u16 seq, u64 timeout_ms, u64& out_rtt_us) noexcept;
    [[nodiscard]] Error dns_resolve_a(StringRef hostname,
                                      u64 timeout_ms,
                                      SmallArray<NetIpv4, 4>& out_addrs) noexcept;

    // UDP sockets (supports ByteRing SO_RCVBUF up to 64 MiB & datagrams up to 65507 B)
    [[nodiscard]] Result<u64> udp_open(NetIpv4 bind_ip, u16 bind_port) noexcept;
    [[nodiscard]] Error udp_set_recv_buffer_size(u64 handle, usize bytes) noexcept;
    [[nodiscard]] Result<usize> udp_recv_buffer_size(u64 handle) const noexcept;
    [[nodiscard]] Result<UdpSocketStats> udp_stats(u64 handle) const noexcept;
    [[nodiscard]] Error udp_send_to(u64 handle, NetEndpoint dst, ByteRef payload) noexcept;
    [[nodiscard]] Result<usize> udp_recv_from(u64 handle,
                                              MutByteRef dst,
                                              NetEndpoint& out_src,
                                              u64 timeout_ms) noexcept;
    [[nodiscard]] Result<NetEndpoint> udp_local_addr(u64 handle) const noexcept;
    [[nodiscard]] Error udp_close(u64 handle) noexcept;

    // TCP sockets (RFC 9293 + RFC 7323 Window Scaling)
    [[nodiscard]] Result<u64> tcp_listen(NetIpv4 bind_ip, u16 bind_port, u32 backlog = 32u) noexcept;
    [[nodiscard]] Result<u64> tcp_accept(u64 listener_handle,
                                         u64 timeout_ms,
                                         u64 wake_read_handle = kInvalidNetHandle,
                                         const Atomic<bool>* cancel_flag = nullptr) noexcept;
    [[nodiscard]] Result<u64> tcp_connect(NetEndpoint remote,
                                          NetIpv4 local_ip,
                                          u16 local_port,
                                          u64 timeout_ms,
                                          const Atomic<bool>* cancel_flag = nullptr,
                                          bool nodelay = true,
                                          usize recv_buf_bytes = 0u,
                                          usize send_buf_bytes = 0u) noexcept;
    [[nodiscard]] Error tcp_set_recv_buffer_size(u64 handle, usize bytes) noexcept;
    [[nodiscard]] Error tcp_set_send_buffer_size(u64 handle, usize bytes) noexcept;
    [[nodiscard]] Result<usize> tcp_read(u64 handle,
                                         MutByteRef dst,
                                         u64 timeout_ms,
                                         const Atomic<bool>* cancel_flag = nullptr) noexcept;
    [[nodiscard]] Result<usize> tcp_write(u64 handle,
                                          ByteRef src,
                                          u64 timeout_ms,
                                          const Atomic<bool>* cancel_flag = nullptr) noexcept;
    [[nodiscard]] Error tcp_shutdown(u64 handle, NetShutdownMode mode) noexcept;
    [[nodiscard]] Error tcp_set_nodelay(u64 handle, bool enabled) noexcept;
    [[nodiscard]] Result<NetEndpoint> tcp_local_addr(u64 handle) const noexcept;
    [[nodiscard]] Result<NetEndpoint> tcp_peer_addr(u64 handle) const noexcept;
    [[nodiscard]] Error tcp_close(u64 handle) noexcept;

    // Pollable WakePipe & socket multiplexer
    [[nodiscard]] Error wake_pipe_create(u64& out_read_handle, u64& out_write_handle) noexcept;
    [[nodiscard]] Error wake_pipe_notify(u64 write_handle) noexcept;
    void wake_pipe_drain(u64 read_handle) noexcept;
    [[nodiscard]] Error wake_pipe_close(u64 handle) noexcept;

    [[nodiscard]] Result<u32> poll(MutArrayRef<NetPollItem> items,
                                   u64 timeout_ms,
                                   const Atomic<bool>* cancel_flag = nullptr) noexcept;

private:
    UniquePtr<detail::NetStackState> m_state{};
};

// Global kernel network stack backing freestanding `<keel/net/...>` and user-space syscalls.
[[nodiscard]] NetStack& kernel_net_stack() noexcept;

// Exposes fast 64-bit folded RFC 1071 Internet checksum building blocks for unit testing.
[[nodiscard]] u32 net_checksum_add(u32 sum, ByteRef data) noexcept;
[[nodiscard]] u16 net_checksum_finish(u32 sum) noexcept;

} // namespace cmdeck
