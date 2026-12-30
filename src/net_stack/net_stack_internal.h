#pragma once
#include "cmdeck/abi/prelude.h"

#include "keel/array.h"
#include "cmdeck/kernel/net_stack.h"
#include "cmdeck/kernel/sched.h"
#include "keel/memory.h"
#include "keel/static_array.h"
#include "keel/sync.h"
#include "keel/thread.h"

namespace cmdeck::detail {

inline constexpr usize kMaxEthFrameBytes = kMaxJumboFrameBytes;   // 9238 B
inline constexpr usize kMaxIpv4PacketBytes = kMaxJumboEthernetMtu; // 9216 B (single wire frame)
inline constexpr usize kMaxIpv4TotalBytes = 65535u;                // Max reassembled/fragmented IPv4 packet
inline constexpr usize kMaxIpv4PayloadBytes = 65515u;              // 65535 - 20
inline constexpr usize kDefaultMss = 1460u;
inline constexpr usize kMaxJumboMss = 8960u;                       // 9000 - 40 (or 9176 on MTU 9216)
inline constexpr usize kMaxMssCap = 9176u;

inline constexpr u16 kEtherTypeArp = 0x0806u;
inline constexpr u16 kEtherTypeIpv4 = 0x0800u;

inline constexpr u8 kIpProtoIcmp = 1u;
inline constexpr u8 kIpProtoTcp = 6u;
inline constexpr u8 kIpProtoUdp = 17u;

inline constexpr u8 kTcpFin = 0x01u;
inline constexpr u8 kTcpSyn = 0x02u;
inline constexpr u8 kTcpRst = 0x04u;
inline constexpr u8 kTcpPsh = 0x08u;
inline constexpr u8 kTcpAck = 0x10u;

inline constexpr usize kArpCacheSize = 32u;
inline constexpr usize kArpPendingSize = 16u;
inline constexpr usize kLoopbackQueueSize = 64u;
inline constexpr usize kPingWaiterSize = 8u;
inline constexpr usize kTxQueueSize = 256u;
inline constexpr usize kRxBatchSize = 128u;
inline constexpr usize kMaxRxBatchesPerStep = 8u; // Up to 1024 frames drained per step_poll()
inline constexpr u64 kArpCacheTtlMs = 120000ULL;
inline constexpr u64 kTcpOrphanTimeoutMs = 5000ULL;

inline constexpr usize kIpv4ReasmSlots = 8u;
inline constexpr usize kMaxIpv4ReasmIntervals = 64u;
inline constexpr u64 kIpv4ReasmTimeoutMs = 15000ULL;

inline constexpr usize kMaxUdpSockets = 32u;
inline constexpr usize kMinUdpRecvBufBytes = 4096u;
inline constexpr usize kDefaultUdpRecvBufBytes = 262144u;    // 256 KiB default per socket
inline constexpr usize kMaxUdpRecvBufBytes = 67108864u;      // 64 MiB max (supports 25+ MiB FMC SO_RCVBUF)
inline constexpr usize kMaxUdpPayload = 65507u;              // Full RFC 768 UDP over IPv4 payload
inline constexpr usize kUdpRingRecordHdrBytes = 12u;         // {src_ip[4], src_port_be[2], rsv[2], len_be[4]}

inline constexpr usize kMaxTcpListeners = 16u;
inline constexpr usize kMaxTcpConns = 64u;
inline constexpr usize kMinTcpBufBytes = 4096u;
inline constexpr usize kDefaultTcpBufBytes = 65536u;         // 64 KiB default
inline constexpr usize kMaxTcpBufBytes = 67108864u;          // 64 MiB max via RFC 7323 Window Scaling
inline constexpr usize kMaxTcpOooSegs = 64u;
inline constexpr usize kMaxTcpBacklog = 32u;

inline constexpr usize kMaxWakePipes = 16u;

// Handle encoding (never equals kInvalidNetHandle):
//   bits [31:24] = HandleKind
//   bits [23:16] = generation (8-bit, incremented on reuse)
//   bits [15:0]  = slot index
enum class HandleKind : u8 {
    Udp = 1u,
    TcpListener = 2u,
    TcpConn = 3u,
    WakeRead = 4u,
    WakeWrite = 5u,
};

[[nodiscard]] constexpr u64 make_handle(HandleKind kind, u16 gen, u32 idx) noexcept {
    return (as<u64>(to_underlying(kind)) << 24) |
           (as<u64>(gen & 0xFFu) << 16) |
           as<u64>(idx & 0xFFFFu);
}

[[nodiscard]] constexpr HandleKind handle_kind(u64 h) noexcept {
    return from_underlying<HandleKind>(as<u8>((h >> 24) & 0xFFu));
}

[[nodiscard]] constexpr u16 handle_gen(u64 h) noexcept {
    return as<u16>((h >> 16) & 0xFFu);
}

[[nodiscard]] constexpr usize handle_index(u64 h) noexcept {
    return as<usize>(h & 0xFFFFu);
}

// Big-endian integer helpers.
[[nodiscard]] constexpr u16 r_be16(const u8* p) noexcept {
    return as<u16>((as<u16>(p[0]) << 8) | as<u16>(p[1]));
}

[[nodiscard]] constexpr u32 r_be32(const u8* p) noexcept {
    return (as<u32>(p[0]) << 24) |
           (as<u32>(p[1]) << 16) |
           (as<u32>(p[2]) << 8) |
           as<u32>(p[3]);
}

constexpr void w_be16(u8* p, u16 v) noexcept {
    p[0] = as<u8>((v >> 8) & 0xFFu);
    p[1] = as<u8>(v & 0xFFu);
}

constexpr void w_be32(u8* p, u32 v) noexcept {
    p[0] = as<u8>((v >> 24) & 0xFFu);
    p[1] = as<u8>((v >> 16) & 0xFFu);
    p[2] = as<u8>((v >> 8) & 0xFFu);
    p[3] = as<u8>(v & 0xFFu);
}

// Modular 32-bit TCP sequence comparisons.
[[nodiscard]] constexpr bool seq_lt(u32 a, u32 b) noexcept { return as<i32>(a - b) < 0; }
[[nodiscard]] constexpr bool seq_le(u32 a, u32 b) noexcept { return as<i32>(a - b) <= 0; }
[[nodiscard]] constexpr bool seq_gt(u32 a, u32 b) noexcept { return as<i32>(a - b) > 0; }
[[nodiscard]] constexpr bool seq_ge(u32 a, u32 b) noexcept { return as<i32>(a - b) >= 0; }

// Circular byte-ring read/write helpers shared by UDP ByteRing and TCP buffers.
inline void ring_write_bytes(Array<u8>& buf, usize start_pos, ByteRef data) noexcept {
    const usize cap = buf.size();
    if (cap == 0u || data.empty()) return;
    const usize pos = start_pos % cap;
    const usize first = ((cap - pos) < data.size()) ? (cap - pos) : data.size();
    mem_copy(buf.data() + pos, data.data(), first);
    if (first < data.size()) {
        mem_copy(buf.data(), data.data() + first, data.size() - first);
    }
}

inline void ring_read_bytes(const Array<u8>& buf, usize start_pos, MutByteRef dst) noexcept {
    const usize cap = buf.size();
    if (cap == 0u || dst.empty()) return;
    const usize pos = start_pos % cap;
    const usize first = ((cap - pos) < dst.size()) ? (cap - pos) : dst.size();
    mem_copy(dst.data(), buf.data() + pos, first);
    if (first < dst.size()) {
        mem_copy(dst.data() + first, buf.data(), dst.size() - first);
    }
}

// Fast 64-bit folded RFC 1071 Internet checksum helpers.
[[nodiscard]] u32 checksum_add(u32 sum, const u8* data, usize len) noexcept;
[[nodiscard]] u16 checksum_finish(u32 sum) noexcept;
[[nodiscard]] u16 ipv4_header_checksum(const u8* hdr, usize hdr_len) noexcept;
[[nodiscard]] u16 l4_ipv4_checksum(NetIpv4 src, NetIpv4 dst, u8 proto, const u8* seg, usize seg_len) noexcept;

[[nodiscard]] u64 net_now_ns() noexcept;
[[nodiscard]] u64 net_now_ms() noexcept;
[[nodiscard]] u32 net_random_u32() noexcept;

struct NetStackState;

// Zero-allocation wrapper that stages outgoing Ethernet frames inside NetStackState's
// pre-allocated TX slab and flushes them strictly outside NetStackState::mu.
struct TxFrameBatch {
    NetStackState* state = nullptr;

    explicit TxFrameBatch(NetStackState& st) noexcept : state(&st) {}

    bool push(ByteRef raw) noexcept;
    [[nodiscard]] usize flush(Error* out_first_err = nullptr) noexcept;
    void flush_to(NetDevice&) noexcept { keel::discard(flush()); }
};

struct ArpEntry {
    bool valid = false;
    NetIpv4 ip{};
    MacAddr mac{};
    u64 updated_ms = 0u;
};

struct ArpPendingSlot {
    bool active = false;
    NetIpv4 next_hop{};
    u64 created_ms = 0u;
    u64 last_tx_ms = 0u;
    u32 retries = 0u;
    usize ip_len = 0u;
};

struct Ipv4FragInterval {
    bool active = false;
    u32 start = 0u;
    u32 end = 0u;
};

struct Ipv4ReasmSlot {
    bool active = false;
    bool got_last_frag = false;
    NetIpv4 src{};
    NetIpv4 dst{};
    u8 proto = 0u;
    u16 ip_id = 0u;
    u64 created_ms = 0u;
    u32 total_payload_len = 0u;
    StaticArray<Ipv4FragInterval, kMaxIpv4ReasmIntervals> intervals{};
    Array<u8> buf{};
};

struct PingWaiter {
    bool active = false;
    bool replied = false;
    u16 id = 0u;
    u16 seq = 0u;
    u64 sent_ns = 0u;
    u64 rtt_us = 0u;
};

struct UdpSocketSlot {
    bool active = false;
    u16 gen = 1u;
    NetIpv4 local_ip{};
    u16 local_port = 0u;
    usize rx_read_pos = 0u;
    usize rx_write_pos = 0u;
    usize rx_used_bytes = 0u;
    usize rx_datagram_count = 0u;
    u64 stat_rx_datagrams = 0u;
    u64 stat_rx_bytes = 0u;
    u64 stat_rx_dropped_full = 0u;
    Array<u8> rx_ring{};
};

enum class TcpState : u8 {
    Closed = 0u,
    SynSent = 1u,
    SynRcvd = 2u,
    Established = 3u,
    FinWait1 = 4u,
    FinWait2 = 5u,
    Closing = 6u,
    CloseWait = 7u,
    LastAck = 8u,
    TimeWait = 9u,
};

struct TcpOooSeg {
    bool active = false;
    u32 seq = 0u;
    u32 len = 0u;
};

struct TcpListenerSlot {
    bool active = false;
    u16 gen = 1u;
    NetIpv4 bind_ip{};
    u16 bind_port = 0u;
    u32 backlog = kMaxTcpBacklog;
    usize default_rx_buf_bytes = kDefaultTcpBufBytes;
    usize default_tx_buf_bytes = kDefaultTcpBufBytes;
    usize accept_head = 0u;
    usize accept_tail = 0u;
    usize accept_count = 0u;
    StaticArray<u64, kMaxTcpBacklog> accept_queue{};
};

struct TcpConnSlot {
    bool active = false;
    bool app_owned = false; // false while sitting in listener accept_queue or SynRcvd
    bool closed_by_app = false;
    bool nodelay = true;
    u16 gen = 1u;
    u32 listener_idx = 0xFFFFFFFFu;
    TcpState state = TcpState::Closed;

    NetEndpoint local{};
    NetEndpoint remote{};

    // Sequence, window scaling (RFC 7323) & MSS state
    u32 iss = 0u;
    u32 irs = 0u;
    u32 snd_una_data = 0u; // first unacked data byte relative to iss+1
    u32 snd_nxt_data = 0u; // next data byte to send relative to iss+1
    u32 peer_wnd = 65535u;
    u16 local_mss = as<u16>(kDefaultMss);
    u16 peer_mss = as<u16>(kDefaultMss);
    u8 rcv_wnd_shift = 0u;
    u8 snd_wnd_shift = 0u;
    bool wsopt_enabled = false;

    bool syn_sent = false;
    bool syn_acked = false;
    bool fin_pending = false;
    bool fin_sent = false;
    bool fin_acked = false;
    bool peer_fin_received = false;
    bool fin_seq_valid = false;
    u32 fin_seq = 0u;
    bool read_shutdown = false;
    bool reset_error = false;

    u32 rcv_nxt = 0u; // next expected peer seq

    // Circular RX/TX buffers (dynamically sized up to 64 MiB)
    Array<u8> rx_buf{};
    usize rx_read_pos = 0u;
    usize rx_write_pos = 0u; // corresponds to rcv_nxt
    usize rx_len = 0u;
    StaticArray<TcpOooSeg, kMaxTcpOooSegs> ooo{};

    Array<u8> tx_buf{};
    usize tx_read_pos = 0u; // corresponds to snd_una_data
    usize tx_len = 0u;      // unacked + unsent data bytes

    // Timers & congestion/retransmission
    u64 rto_ms = 200u;
    u64 rto_deadline_ms = 0u;
    bool rto_armed = false;
    u32 rtx_count = 0u;
    u32 dup_ack_count = 0u;
    u32 last_ack_seen = 0u;
    bool seg_retransmitted = false;
    u64 rtt_sample_ms = 0u;
    u32 rtt_sample_seq = 0u;
    bool rtt_measuring = false;
    u32 srtt_ms = 0u;
    u32 rttvar_ms = 0u;
    bool persist_armed = false;
    u64 persist_deadline_ms = 0u;
    u64 persist_backoff_ms = 200u;
    u64 orphan_deadline_ms = 0u;
    u64 time_wait_deadline_ms = 0u;
};

struct WakePipeSlot {
    bool active = false;
    u16 gen = 1u;
    bool signaled = false;
};

struct NetStackState {
    Allocator* alloc = nullptr;
    NetDevice* dev = nullptr;
    MacAddr mac{};
    NetInterfaceConfig cfg{};

    // Strict acyclic lock hierarchy:
    //   - `mu` is ALWAYS a leaf lock (NEVER invokes `dev->*` while held!).
    //   - `rx_poll_mu` serializes `dev->poll_rx_meta()` (`dev->m_rx_mu` -> `mu` leaf).
    //   - `tx_flush_mu` serializes popping from `tx_queue` (`mu` briefly) + `dev->send_frame()`.
    //   - `rx_poll_mu` and `tx_flush_mu` are NEVER nested.
    mutable Mutex mu{};
    Mutex rx_poll_mu{};
    Mutex tx_flush_mu{};
    CondVar event_cv{};

    // NAPI / MSI-X wakeup primitives (WaitQueue is ISR-safe on bare metal; CondVar on host).
    Atomic<u32> irq_seq{0u};
    WaitQueue irq_wq{};
    Mutex irq_mu{};
    CondVar irq_cv{};
    Atomic<u8> polling_mode{to_underlying(NetPollingMode::Adaptive)};

    Atomic<bool> worker_stop{false};
    Atomic<bool> worker_running{false};
    Thread worker_thread{};

    u16 ip_id_seq = 1u;
    u16 next_ephemeral_port = 49152u;
    u16 ping_id_seq = 0x4B45u;
    bool last_link_up = true;

    NetStackStats stats{};

    StaticArray<ArpEntry, kArpCacheSize> arp_cache{};
    Array<ArpPendingSlot> arp_pending{};
    Array<u8> arp_pending_slab{};
    Array<u8> loopback_slab{};
    Array<u16> loopback_lens{};
    usize lo_head = 0u;
    usize lo_tail = 0u;
    usize lo_count = 0u;

    Array<u8> tx_queue_slab{};
    Array<u16> tx_queue_lens{};
    usize tx_head = 0u;
    usize tx_tail = 0u;
    usize tx_count = 0u;

    // Pre-allocated scratch buffers so NO function in NetStack ever puts >256B on the thread stack!
    Array<u8> eth_tx_scratch{};    // kMaxEthFrameBytes (protected by mu)
    Array<u8> ip_tx_scratch{};     // kMaxEthFrameBytes (protected by mu)
    Array<u8> l4_tx_scratch{};     // kMaxIpv4TotalBytes (protected by mu)
    Array<u8> tcp_chunk_scratch{}; // kMaxMssCap (protected by mu)
    Array<u8> icmp_scratch{};      // kMaxIpv4PacketBytes (protected by mu)
    Array<u8> lo_drain_scratch{};  // kMaxIpv4PacketBytes (protected by mu)
    Array<u8> tx_flush_scratch{};  // kMaxEthFrameBytes (protected by tx_flush_mu)

    Array<Ipv4ReasmSlot> ipv4_reasm{};
    StaticArray<PingWaiter, kPingWaiterSize> ping_waiters{};

    Array<UdpSocketSlot> udp_sockets{};
    Array<TcpListenerSlot> tcp_listeners{};
    Array<TcpConnSlot> tcp_conns{};
    StaticArray<WakePipeSlot, kMaxWakePipes> wake_pipes{};

    explicit NetStackState(Allocator* a) noexcept
        : alloc(a),
          arp_pending(a),
          arp_pending_slab(a),
          loopback_slab(a),
          loopback_lens(a),
          tx_queue_slab(a),
          tx_queue_lens(a),
          eth_tx_scratch(a),
          ip_tx_scratch(a),
          l4_tx_scratch(a),
          tcp_chunk_scratch(a),
          icmp_scratch(a),
          lo_drain_scratch(a),
          tx_flush_scratch(a),
          ipv4_reasm(a),
          udp_sockets(a),
          tcp_listeners(a),
          tcp_conns(a) {
        arp_pending.resize(kArpPendingSize);
        arp_pending_slab.resize(kArpPendingSize * kMaxIpv4PacketBytes, u8{0});
        loopback_slab.resize(kLoopbackQueueSize * kMaxIpv4PacketBytes, u8{0});
        loopback_lens.resize(kLoopbackQueueSize, u16{0});
        tx_queue_slab.resize(kTxQueueSize * kMaxEthFrameBytes, u8{0});
        tx_queue_lens.resize(kTxQueueSize, u16{0});
        eth_tx_scratch.resize(kMaxEthFrameBytes, u8{0});
        ip_tx_scratch.resize(kMaxEthFrameBytes, u8{0});
        l4_tx_scratch.resize(kMaxIpv4TotalBytes, u8{0});
        tcp_chunk_scratch.resize(kMaxMssCap, u8{0});
        icmp_scratch.resize(kMaxIpv4PacketBytes, u8{0});
        lo_drain_scratch.resize(kMaxIpv4PacketBytes, u8{0});
        tx_flush_scratch.resize(kMaxEthFrameBytes, u8{0});
        ipv4_reasm.resize(kIpv4ReasmSlots);
        udp_sockets.resize(kMaxUdpSockets);
        tcp_listeners.resize(kMaxTcpListeners);
        tcp_conns.resize(kMaxTcpConns);
    }

    static void on_nic_rx_irq(void* ctx) noexcept;

    [[nodiscard]] usize effective_mtu_locked() const noexcept;
    [[nodiscard]] u16 local_tcp_mss_locked() const noexcept;

    [[nodiscard]] bool enqueue_tx_locked(ByteRef raw) noexcept;
    [[nodiscard]] usize flush_tx(Error* out_first_err = nullptr) noexcept;
    void clear_arp_locked() noexcept;

    [[nodiscard]] u16 alloc_ephemeral_port_locked() noexcept;
    [[nodiscard]] NetIpv4 pick_source_ip_locked(NetIpv4 dst) const noexcept;
    [[nodiscard]] bool is_local_or_loopback_locked(NetIpv4 dst) const noexcept;
    [[nodiscard]] NetIpv4 resolve_next_hop_locked(NetIpv4 dst) const noexcept;

    void arp_learn_locked(NetIpv4 ip, const MacAddr& learned_mac, u64 now_ms, TxFrameBatch& tx) noexcept;
    void emit_arp_frame_locked(u16 oper, const MacAddr& target_mac, NetIpv4 target_ip,
                               NetIpv4 sender_ip, TxFrameBatch& tx) noexcept;
    [[nodiscard]] Error emit_single_ipv4_packet_locked(NetIpv4 src, NetIpv4 dst, u8 proto, u16 pkt_id,
                                                       u16 flags_frag, ByteRef payload_chunk, TxFrameBatch& tx) noexcept;
    [[nodiscard]] Error send_ipv4_locked(NetIpv4 src, NetIpv4 dst, u8 proto, ByteRef payload, TxFrameBatch& tx) noexcept;

    void handle_eth_frame_locked(const NetRxFrame& rf, TxFrameBatch& tx) noexcept;
    void handle_arp_locked(ByteRef arp, TxFrameBatch& tx) noexcept;
    void handle_ipv4_locked(ByteRef pkt, bool l3_csum_ok, bool l4_csum_ok, TxFrameBatch& tx) noexcept;
    void dispatch_ipv4_l4_locked(NetIpv4 src, NetIpv4 dst, u8 proto, ByteRef l4,
                                 bool l4_csum_ok, TxFrameBatch& tx) noexcept;
    void reassemble_ipv4_locked(NetIpv4 src, NetIpv4 dst, u8 proto, u16 ip_id,
                                usize frag_off, bool more_frags, ByteRef chunk, TxFrameBatch& tx) noexcept;
    void handle_icmp_locked(NetIpv4 src, NetIpv4 dst, ByteRef icmp, TxFrameBatch& tx) noexcept;
    void handle_udp_locked(NetIpv4 src, NetIpv4 dst, ByteRef udp, bool l4_csum_ok, TxFrameBatch& tx) noexcept;
    void handle_tcp_locked(NetIpv4 src, NetIpv4 dst, ByteRef seg, bool l4_csum_ok, TxFrameBatch& tx) noexcept;

    [[nodiscard]] usize drain_loopback_locked(TxFrameBatch& tx) noexcept;
    void run_timers_locked(u64 now_ms, TxFrameBatch& tx) noexcept;

    // TCP helpers (implemented in tcp.cpp)
    [[nodiscard]] usize alloc_tcp_conn_locked(usize rx_cap = kDefaultTcpBufBytes,
                                              usize tx_cap = kDefaultTcpBufBytes) noexcept;
    void release_tcp_conn_locked(TcpConnSlot& c) noexcept;
    [[nodiscard]] u32 tcp_rcv_wnd_locked(const TcpConnSlot& c) const noexcept;
    void tcp_on_pmtud_locked(NetIpv4 peer_ip, u16 local_port, u16 peer_port,
                             u16 next_hop_mtu, TxFrameBatch& tx) noexcept;
    void tcp_send_raw_locked(NetEndpoint src, NetEndpoint dst, u32 seq, u32 ack,
                             u8 flags, u16 wnd, bool with_mss, TxFrameBatch& tx) noexcept;
    void tcp_send_seg_locked(TcpConnSlot& c, u32 seq, u8 flags, ByteRef payload,
                             bool with_syn_opts, TxFrameBatch& tx) noexcept;
    void tcp_flush_tx_locked(TcpConnSlot& c, u64 now_ms, TxFrameBatch& tx) noexcept;
    void tcp_retransmit_one_locked(TcpConnSlot& c, u64 now_ms, TxFrameBatch& tx) noexcept;
    void tcp_run_timers_locked(u64 now_ms, TxFrameBatch& tx) noexcept;
    [[nodiscard]] NetPollEvents tcp_conn_events_locked(const TcpConnSlot& c) const noexcept;
    [[nodiscard]] NetPollEvents tcp_listener_events_locked(const TcpListenerSlot& l) const noexcept;
    [[nodiscard]] NetPollEvents udp_events_locked(const UdpSocketSlot& u) const noexcept;
};

} // namespace cmdeck::detail
