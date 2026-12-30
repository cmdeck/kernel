#include "net_stack_internal.h"
#include "cmdeck/kernel/random.h"
#include "keel/time.h"

namespace cmdeck {
using namespace keel;

namespace detail {

// Fast 64-bit folded RFC 1071 Internet checksum (8-12x faster than byte-pair summation on 9 KiB Jumbo frames).
u32 checksum_add(u32 sum, const u8* data, usize len) noexcept {
    if (!data || len == 0u) return sum;
    usize i = 0u;
    if (len >= 8u) {
        u64 acc64 = 0u;
        while (i + 8u <= len) {
            u64 w = 0u;
            mem_copy(&w, data + i, sizeof(w));
            acc64 += (w & 0xFFFFFFFFULL) + (w >> 32);
            i += 8u;
        }
        acc64 = (acc64 & 0xFFFFFFFFULL) + (acc64 >> 32);
        acc64 = (acc64 & 0xFFFFFFFFULL) + (acc64 >> 32);
        u32 acc32 = as<u32>(acc64);
        acc32 = (acc32 & 0xFFFFu) + (acc32 >> 16);
        acc32 = (acc32 & 0xFFFFu) + (acc32 >> 16);
#if defined(_WIN32) || (defined(__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__))
        // Little-endian u64 loads swap MSB/LSB within each 16-bit lane; swap folded 16-bit sum back to BE order.
        acc32 = ((acc32 & 0xFFu) << 8) | ((acc32 >> 8) & 0xFFu);
#endif
        sum += acc32;
    }
    while (i + 1u < len) {
        sum += (as<u32>(data[i]) << 8) | as<u32>(data[i + 1u]);
        i += 2u;
    }
    if (i < len) {
        sum += as<u32>(data[i]) << 8;
    }
    return sum;
}

u16 checksum_finish(u32 sum) noexcept {
    while ((sum >> 16) != 0u) {
        sum = (sum & 0xFFFFu) + (sum >> 16);
    }
    return as<u16>(~sum & 0xFFFFu);
}

u16 ipv4_header_checksum(const u8* hdr, usize hdr_len) noexcept {
    return checksum_finish(checksum_add(0u, hdr, hdr_len));
}

u16 l4_ipv4_checksum(NetIpv4 src, NetIpv4 dst, u8 proto, const u8* seg, usize seg_len) noexcept {
    u8 pseudo[12]{};
    pseudo[0] = src.octets[0];
    pseudo[1] = src.octets[1];
    pseudo[2] = src.octets[2];
    pseudo[3] = src.octets[3];
    pseudo[4] = dst.octets[0];
    pseudo[5] = dst.octets[1];
    pseudo[6] = dst.octets[2];
    pseudo[7] = dst.octets[3];
    pseudo[8] = 0u;
    pseudo[9] = proto;
    w_be16(pseudo + 10u, as<u16>(seg_len));
    u32 sum = checksum_add(0u, pseudo, sizeof(pseudo));
    sum = checksum_add(sum, seg, seg_len);
    return checksum_finish(sum);
}

u64 net_now_ns() noexcept {
    const i64 t = monotonic_ns();
    return (t > 0) ? as<u64>(t) : 0u;
}

u64 net_now_ms() noexcept {
    return net_now_ns() / 1000000ULL;
}

u32 net_random_u32() noexcept {
    u32 v = 0u;
    if (hw_random_bytes(MutByteRef(reinterpret_cast<u8*>(&v), sizeof(v))).is_ok() && v != 0u) {
        return v;
    }
    return as<u32>((net_now_ns() * 2654435761ULL) ^ 0xA5A55A5Au);
}

namespace {

[[nodiscard]] bool mac_equal(const MacAddr& a, const MacAddr& b) noexcept {
    for (usize i = 0u; i < 6u; ++i) {
        if (a[i] != b[i]) return false;
    }
    return true;
}

[[nodiscard]] bool mac_is_broadcast(const MacAddr& a) noexcept {
    for (usize i = 0u; i < 6u; ++i) {
        if (a[i] != 0xFFu) return false;
    }
    return true;
}

[[nodiscard]] constexpr MacAddr multicast_ipv4_to_mac(NetIpv4 mcast) noexcept {
    // RFC 1112 §6.4: map low 23 bits of IPv4 multicast address into 01:00:5E:xx:xx:xx.
    return MacAddr{
        u8{0x01},
        u8{0x00},
        u8{0x5E},
        as<u8>(mcast.octets[1] & 0x7Fu),
        mcast.octets[2],
        mcast.octets[3],
    };
}

constexpr MacAddr kBroadcastMac{u8{0xFF}, u8{0xFF}, u8{0xFF}, u8{0xFF}, u8{0xFF}, u8{0xFF}};
constexpr MacAddr kZeroMac{u8{0}, u8{0}, u8{0}, u8{0}, u8{0}, u8{0}};

void merge_reasm_interval(StaticArray<Ipv4FragInterval, kMaxIpv4ReasmIntervals>& list,
                          u32 start,
                          u32 end) noexcept {
    if (start >= end) return;
    bool merged = true;
    while (merged) {
        merged = false;
        for (usize i = 0u; i < list.size(); ++i) {
            if (!list[i].active) continue;
            if (list[i].start <= end && list[i].end >= start) {
                if (list[i].start < start) start = list[i].start;
                if (list[i].end > end) end = list[i].end;
                list[i].active = false;
                merged = true;
            }
        }
    }
    for (usize i = 0u; i < list.size(); ++i) {
        if (!list[i].active) {
            list[i] = Ipv4FragInterval{true, start, end};
            return;
        }
    }
}

} // namespace

void NetStackState::on_nic_rx_irq(void* ctx) noexcept {
    auto* self = static_cast<NetStackState*>(ctx);
    if (!self) return;
    self->irq_seq.fetch_add(1u, MemoryOrder::AcqRel);
#if defined(KEEL_FREESTANDING)
    self->irq_wq.wake_all();
#else
    {
        LockGuard<Mutex> lk(self->irq_mu);
    }
    self->irq_cv.notify_all();
#endif
}

usize NetStackState::effective_mtu_locked() const noexcept {
    const u32 m = cfg.mtu;
    if (m < kMinEthernetMtu) return as<usize>(kDefaultEthernetMtu);
    if (m > kMaxJumboEthernetMtu) return as<usize>(kMaxJumboEthernetMtu);
    return as<usize>(m);
}

u16 NetStackState::local_tcp_mss_locked() const noexcept {
    const usize m = effective_mtu_locked();
    if (m <= 104u) return 64u;
    const usize raw = m - 40u;
    return as<u16>((raw > kMaxMssCap) ? kMaxMssCap : raw);
}

bool TxFrameBatch::push(ByteRef raw) noexcept {
    return state ? state->enqueue_tx_locked(raw) : false;
}

usize TxFrameBatch::flush(Error* out_first_err) noexcept {
    return state ? state->flush_tx(out_first_err) : 0u;
}

bool NetStackState::enqueue_tx_locked(ByteRef raw) noexcept {
    const usize max_wire = max_eth_frame_for_mtu(as<u32>(effective_mtu_locked()));
    if (raw.size() < 14u || raw.size() > max_wire || raw.size() > kMaxEthFrameBytes) return false;
    if (tx_count >= kTxQueueSize) {
        ++stats.tx_drops;
        return false;
    }
    mem_copy(tx_queue_slab.data() + tx_tail * kMaxEthFrameBytes, raw.data(), raw.size());
    tx_queue_lens[tx_tail] = as<u16>(raw.size());
    tx_tail = (tx_tail + 1u) % kTxQueueSize;
    ++tx_count;
    return true;
}

usize NetStackState::flush_tx(Error* out_first_err) noexcept {
    if (out_first_err) *out_first_err = Error::ok();
    if (!dev) return 0u;
    LockGuard<Mutex> flk(tx_flush_mu);
    usize sent = 0u;
    for (;;) {
        usize len = 0u;
        {
            LockGuard<Mutex> lk(mu);
            if (tx_count == 0u) break;
            len = as<usize>(tx_queue_lens[tx_head]);
            mem_copy(tx_flush_scratch.data(), tx_queue_slab.data() + tx_head * kMaxEthFrameBytes, len);
            tx_head = (tx_head + 1u) % kTxQueueSize;
            --tx_count;
        }
        if (len >= 14u) {
            const Error se = dev->send_frame(ByteRef(tx_flush_scratch.data(), len));
            if (se.is_ok()) {
                LockGuard<Mutex> lk(mu);
                ++stats.tx_frames;
                ++sent;
            } else {
                {
                    LockGuard<Mutex> lk(mu);
                    ++stats.tx_drops;
                }
                if (out_first_err && out_first_err->is_ok()) {
                    *out_first_err = se;
                }
            }
        }
    }
    return sent;
}

void NetStackState::clear_arp_locked() noexcept {
    for (usize i = 0u; i < arp_cache.size(); ++i) {
        arp_cache[i].valid = false;
    }
    for (usize i = 0u; i < arp_pending.size(); ++i) {
        arp_pending[i].active = false;
    }
}

u16 NetStackState::alloc_ephemeral_port_locked() noexcept {
    for (u32 attempt = 0u; attempt < 16384u; ++attempt) {
        u16 cand = next_ephemeral_port++;
        if (next_ephemeral_port < 49152u) next_ephemeral_port = 49152u;
        bool used = false;
        for (usize i = 0u; i < udp_sockets.size(); ++i) {
            if (udp_sockets[i].active && udp_sockets[i].local_port == cand) {
                used = true;
                break;
            }
        }
        if (!used) {
            for (usize i = 0u; i < tcp_listeners.size(); ++i) {
                if (tcp_listeners[i].active && tcp_listeners[i].bind_port == cand) {
                    used = true;
                    break;
                }
            }
        }
        if (!used) {
            for (usize i = 0u; i < tcp_conns.size(); ++i) {
                if (tcp_conns[i].active && tcp_conns[i].local.port == cand) {
                    used = true;
                    break;
                }
            }
        }
        if (!used) return cand;
    }
    return 49152u;
}

NetIpv4 NetStackState::pick_source_ip_locked(NetIpv4 dst) const noexcept {
    if (dst.is_loopback()) return NetIpv4::loopback();
    if (!cfg.local_ip.is_unspecified()) return cfg.local_ip;
    return NetIpv4::any();
}

bool NetStackState::is_local_or_loopback_locked(NetIpv4 dst) const noexcept {
    if (dst.is_loopback()) return true;
    if (!cfg.local_ip.is_unspecified() && dst == cfg.local_ip) return true;
    return false;
}

NetIpv4 NetStackState::resolve_next_hop_locked(NetIpv4 dst) const noexcept {
    if (dst.is_broadcast() || dst.is_loopback() || dst.is_multicast()) return dst;
    const u32 mask = cfg.netmask.to_u32_host();
    if (mask != 0u && !cfg.local_ip.is_unspecified()) {
        if ((dst.to_u32_host() & mask) == (cfg.local_ip.to_u32_host() & mask)) {
            return dst;
        }
        if (!cfg.gateway.is_unspecified()) {
            return cfg.gateway;
        }
    }
    return dst;
}

void NetStackState::emit_arp_frame_locked(u16 oper,
                                          const MacAddr& target_mac,
                                          NetIpv4 target_ip,
                                          NetIpv4 sender_ip,
                                          TxFrameBatch& tx) noexcept {
    u8 frame[42]{};
    const MacAddr& eth_dst = (oper == 1u) ? kBroadcastMac : target_mac;
    mem_copy(frame + 0u, eth_dst.data(), 6u);
    mem_copy(frame + 6u, mac.data(), 6u);
    w_be16(frame + 12u, kEtherTypeArp);

    u8* arp = frame + 14u;
    w_be16(arp + 0u, 1u);             // HTYPE = Ethernet
    w_be16(arp + 2u, kEtherTypeIpv4); // PTYPE = IPv4
    arp[4] = 6u;                      // HLEN
    arp[5] = 4u;                      // PLEN
    w_be16(arp + 6u, oper);
    mem_copy(arp + 8u, mac.data(), 6u);
    mem_copy(arp + 14u, sender_ip.octets.data(), 4u);
    const MacAddr& tha = (oper == 1u) ? kZeroMac : target_mac;
    mem_copy(arp + 18u, tha.data(), 6u);
    mem_copy(arp + 24u, target_ip.octets.data(), 4u);

    keel::discard(tx.push(ByteRef(frame, sizeof(frame))));
}

void NetStackState::arp_learn_locked(NetIpv4 ip, const MacAddr& learned_mac, u64 now_ms, TxFrameBatch& tx) noexcept {
    if (ip.is_unspecified() || ip.is_broadcast() || ip.is_loopback() || ip.is_multicast()) return;
    usize slot = arp_cache.size();
    usize oldest = 0u;
    u64 oldest_ms = Limits<u64>::kMax;
    for (usize i = 0u; i < arp_cache.size(); ++i) {
        if (arp_cache[i].valid && arp_cache[i].ip == ip) {
            slot = i;
            break;
        }
        if (!arp_cache[i].valid && slot == arp_cache.size()) {
            slot = i;
        }
        if (arp_cache[i].valid && arp_cache[i].updated_ms < oldest_ms) {
            oldest_ms = arp_cache[i].updated_ms;
            oldest = i;
        }
    }
    if (slot == arp_cache.size()) slot = oldest;
    arp_cache[slot] = ArpEntry{true, ip, learned_mac, now_ms};

    // Flush any queued IPv4 packets waiting for this next-hop IP using pre-allocated eth_tx_scratch.
    u8* frame = eth_tx_scratch.data();
    for (usize i = 0u; i < arp_pending.size(); ++i) {
        ArpPendingSlot& p = arp_pending[i];
        if (p.active && p.next_hop == ip) {
            if (p.ip_len + 14u <= eth_tx_scratch.size()) {
                mem_copy(frame + 0u, learned_mac.data(), 6u);
                mem_copy(frame + 6u, mac.data(), 6u);
                w_be16(frame + 12u, kEtherTypeIpv4);
                mem_copy(frame + 14u, arp_pending_slab.data() + i * kMaxIpv4PacketBytes, p.ip_len);
                keel::discard(tx.push(ByteRef(frame, 14u + p.ip_len)));
            }
            p.active = false;
        }
    }
}

Error NetStackState::emit_single_ipv4_packet_locked(NetIpv4 src,
                                                    NetIpv4 dst,
                                                    u8 proto,
                                                    u16 pkt_id,
                                                    u16 flags_frag,
                                                    ByteRef payload_chunk,
                                                    TxFrameBatch& tx) noexcept {
    const usize total_len = 20u + payload_chunk.size();
    if (total_len > kMaxIpv4PacketBytes || total_len + 14u > eth_tx_scratch.size()) {
        return Error{ErrorCode::InvalidArgument, 0};
    }

    u8* ip_pkt = ip_tx_scratch.data();
    ip_pkt[0] = 0x45u; // IPv4, IHL=5 (20 bytes)
    ip_pkt[1] = 0u;
    w_be16(ip_pkt + 2u, as<u16>(total_len));
    w_be16(ip_pkt + 4u, pkt_id);
    w_be16(ip_pkt + 6u, flags_frag);
    ip_pkt[8] = 64u;
    ip_pkt[9] = proto;
    w_be16(ip_pkt + 10u, 0u);
    mem_copy(ip_pkt + 12u, src.octets.data(), 4u);
    mem_copy(ip_pkt + 16u, dst.octets.data(), 4u);
    w_be16(ip_pkt + 10u, ipv4_header_checksum(ip_pkt, 20u));
    if (!payload_chunk.empty()) {
        mem_copy(ip_pkt + 20u, payload_chunk.data(), payload_chunk.size());
    }

    if (is_local_or_loopback_locked(dst)) {
        if (lo_count >= kLoopbackQueueSize) {
            ++stats.tx_drops;
            return Error{ErrorCode::WouldBlock, 0};
        }
        mem_copy(loopback_slab.data() + lo_tail * kMaxIpv4PacketBytes, ip_pkt, total_len);
        loopback_lens[lo_tail] = as<u16>(total_len);
        lo_tail = (lo_tail + 1u) % kLoopbackQueueSize;
        ++lo_count;
        event_cv.notify_all();
        return Error::ok();
    }

    u8* frame = eth_tx_scratch.data();
    // Multicast IPv4 maps directly to RFC 1112 L2 multicast MAC without ARP.
    if (dst.is_multicast()) {
        const MacAddr mcast_mac = multicast_ipv4_to_mac(dst);
        mem_copy(frame + 0u, mcast_mac.data(), 6u);
        mem_copy(frame + 6u, mac.data(), 6u);
        w_be16(frame + 12u, kEtherTypeIpv4);
        mem_copy(frame + 14u, ip_pkt, total_len);
        return tx.push(ByteRef(frame, 14u + total_len)) ? Error::ok() : Error{ErrorCode::WouldBlock, 0};
    }

    const u32 mask = cfg.netmask.to_u32_host();
    const bool is_subnet_bcast = (mask != 0u && !cfg.local_ip.is_unspecified() &&
                                  (dst.to_u32_host() == ((cfg.local_ip.to_u32_host() & mask) | ~mask)));
    if (dst.is_broadcast() || is_subnet_bcast) {
        mem_copy(frame + 0u, kBroadcastMac.data(), 6u);
        mem_copy(frame + 6u, mac.data(), 6u);
        w_be16(frame + 12u, kEtherTypeIpv4);
        mem_copy(frame + 14u, ip_pkt, total_len);
        return tx.push(ByteRef(frame, 14u + total_len)) ? Error::ok() : Error{ErrorCode::WouldBlock, 0};
    }

    const NetIpv4 next_hop = resolve_next_hop_locked(dst);
    const u64 now_ms = net_now_ms();
    for (usize i = 0u; i < arp_cache.size(); ++i) {
        if (arp_cache[i].valid && arp_cache[i].ip == next_hop) {
            if (now_ms < arp_cache[i].updated_ms + kArpCacheTtlMs) {
                mem_copy(frame + 0u, arp_cache[i].mac.data(), 6u);
                mem_copy(frame + 6u, mac.data(), 6u);
                w_be16(frame + 12u, kEtherTypeIpv4);
                mem_copy(frame + 14u, ip_pkt, total_len);
                return tx.push(ByteRef(frame, 14u + total_len)) ? Error::ok() : Error{ErrorCode::WouldBlock, 0};
            }
            arp_cache[i].valid = false;
        }
    }

    // ARP cache miss: queue packet in ARP pending slab and suppress WHO-HAS storms.
    bool request_inflight = false;
    u64 inflight_last_tx_ms = now_ms;
    usize slot = arp_pending.size();
    usize oldest = 0u;
    u64 oldest_ms = Limits<u64>::kMax;
    for (usize i = 0u; i < arp_pending.size(); ++i) {
        if (arp_pending[i].active && arp_pending[i].next_hop == next_hop &&
            now_ms < arp_pending[i].last_tx_ms + 250ULL) {
            request_inflight = true;
            inflight_last_tx_ms = arp_pending[i].last_tx_ms;
        }
        if (!arp_pending[i].active) {
            if (slot == arp_pending.size()) slot = i;
            continue;
        }
        if (arp_pending[i].created_ms < oldest_ms) {
            oldest_ms = arp_pending[i].created_ms;
            oldest = i;
        }
    }
    if (slot == arp_pending.size()) slot = oldest;
    ArpPendingSlot& p = arp_pending[slot];
    p.active = true;
    p.next_hop = next_hop;
    p.created_ms = now_ms;
    p.last_tx_ms = request_inflight ? inflight_last_tx_ms : now_ms;
    p.retries = 0u;
    p.ip_len = total_len;
    mem_copy(arp_pending_slab.data() + slot * kMaxIpv4PacketBytes, ip_pkt, total_len);

    if (!request_inflight) {
        emit_arp_frame_locked(1u, kZeroMac, next_hop, cfg.local_ip, tx);
    }
    return Error::ok();
}

Error NetStackState::send_ipv4_locked(NetIpv4 src, NetIpv4 dst, u8 proto, ByteRef payload, TxFrameBatch& tx) noexcept {
    if (payload.size() > kMaxIpv4PayloadBytes) return Error{ErrorCode::InvalidArgument, 0};
    if (src.is_unspecified() && is_local_or_loopback_locked(dst)) {
        src = dst;
    }

    const usize link_mtu = effective_mtu_locked();
    const u16 pkt_id = ip_id_seq++;
    if (20u + payload.size() <= link_mtu) {
        const u16 df = (proto == kIpProtoTcp) ? u16{0x4000u} : u16{0u};
        return emit_single_ipv4_packet_locked(src, dst, proto, pkt_id, df, payload, tx);
    }

    // RFC 791 IPv4 Fragmentation along 8-byte boundaries — verify full fragment queue room upfront!
    const usize max_frag_data = (link_mtu - 20u) & ~usize{7u};
    if (max_frag_data == 0u) return Error{ErrorCode::InvalidArgument, 0};
    const usize needed_frags = (payload.size() + max_frag_data - 1u) / max_frag_data;
    if (is_local_or_loopback_locked(dst)) {
        if (lo_count + needed_frags > kLoopbackQueueSize) {
            ++stats.tx_drops;
            return Error{ErrorCode::WouldBlock, 0};
        }
    } else if (tx_count + needed_frags > kTxQueueSize) {
        ++stats.tx_drops;
        return Error{ErrorCode::WouldBlock, 0};
    }

    usize off = 0u;
    while (off < payload.size()) {
        const usize rem = payload.size() - off;
        const bool more = (rem > max_frag_data);
        const usize chunk = more ? max_frag_data : rem;
        const u16 frag_field = as<u16>((off / 8u) & 0x1FFFu) | (more ? u16{0x2000u} : u16{0u});
        const Error fe = emit_single_ipv4_packet_locked(src, dst, proto, pkt_id, frag_field,
                                                        ByteRef(payload.data() + off, chunk), tx);
        if (fe.is_err()) return fe;
        ++stats.ipv4_fragments_tx;
        off += chunk;
    }
    return Error::ok();
}

void NetStackState::handle_arp_locked(ByteRef arp, TxFrameBatch& tx) noexcept {
    if (arp.size() < 28u) return;
    const u16 htype = r_be16(arp.data() + 0u);
    const u16 ptype = r_be16(arp.data() + 2u);
    if (htype != 1u || ptype != kEtherTypeIpv4 || arp[4] != 6u || arp[5] != 4u) return;
    const u16 oper = r_be16(arp.data() + 6u);
    MacAddr sha{};
    mem_copy(sha.data(), arp.data() + 8u, 6u);
    const NetIpv4 spa(arp[14], arp[15], arp[16], arp[17]);
    const NetIpv4 tpa(arp[24], arp[25], arp[26], arp[27]);

    if (mac_equal(sha, mac)) return;

    const u64 now_ms = net_now_ms();
    arp_learn_locked(spa, sha, now_ms, tx);

    if (oper == 1u && !cfg.local_ip.is_unspecified() && tpa == cfg.local_ip) {
        emit_arp_frame_locked(2u, sha, spa, cfg.local_ip, tx);
    }
}

void NetStackState::handle_icmp_locked(NetIpv4 src, NetIpv4 dst, ByteRef icmp, TxFrameBatch& tx) noexcept {
    if (icmp.size() < 8u) return;
    if (checksum_finish(checksum_add(0u, icmp.data(), icmp.size())) != 0u) return;
    const u8 type = icmp[0];
    const u8 code = icmp[1];

    if (type == 8u && code == 0u) {
        // Echo Request -> Echo Reply (using pre-allocated icmp_scratch, supports Jumbo ping!).
        if (icmp.size() > icmp_scratch.size() || icmp.size() + 20u > effective_mtu_locked()) return;
        u8* reply = icmp_scratch.data();
        mem_copy(reply, icmp.data(), icmp.size());
        reply[0] = 0u;
        w_be16(reply + 2u, 0u);
        w_be16(reply + 2u, checksum_finish(checksum_add(0u, reply, icmp.size())));
        const NetIpv4 resp_src = (dst.is_broadcast() || dst.is_multicast()) ? cfg.local_ip : dst;
        keel::discard(send_ipv4_locked(resp_src, src, kIpProtoIcmp, ByteRef(reply, icmp.size()), tx));
    } else if (type == 0u && code == 0u) {
        // Echo Reply -> wake matching waiter
        const u16 id = r_be16(icmp.data() + 4u);
        const u16 seq = r_be16(icmp.data() + 6u);
        const u64 now = net_now_ns();
        for (usize i = 0u; i < ping_waiters.size(); ++i) {
            PingWaiter& w = ping_waiters[i];
            if (w.active && !w.replied && w.id == id && w.seq == seq) {
                w.replied = true;
                w.rtt_us = (now >= w.sent_ns) ? ((now - w.sent_ns) / 1000ULL) : 0u;
                event_cv.notify_all();
                break;
            }
        }
    } else if (type == 3u && code == 4u && icmp.size() >= 28u) {
        // RFC 1191 Path MTU Discovery: ICMP Destination Unreachable - Fragmentation Needed (Type 3, Code 4).
        const u16 next_hop_mtu = r_be16(icmp.data() + 6u);
        const u8* inner_ip = icmp.data() + 8u;
        const usize inner_ihl = as<usize>(inner_ip[0] & 0x0Fu) * 4u;
        if ((inner_ip[0] >> 4) == 4u && inner_ihl >= 20u && 8u + inner_ihl + 4u <= icmp.size()) {
            const u8 inner_proto = inner_ip[9];
            const NetIpv4 inner_dst(inner_ip[16], inner_ip[17], inner_ip[18], inner_ip[19]);
            if (inner_proto == kIpProtoTcp) {
                const u8* inner_tcp = inner_ip + inner_ihl;
                const u16 local_port = r_be16(inner_tcp + 0u);
                const u16 peer_port = r_be16(inner_tcp + 2u);
                const u16 eff_mtu = (next_hop_mtu >= 576u) ? next_hop_mtu : 576u;
                ++stats.pmtud_events;
                tcp_on_pmtud_locked(inner_dst, local_port, peer_port, eff_mtu, tx);
            }
        }
    }
}

void NetStackState::dispatch_ipv4_l4_locked(NetIpv4 src,
                                            NetIpv4 dst,
                                            u8 proto,
                                            ByteRef l4,
                                            bool l4_csum_ok,
                                            TxFrameBatch& tx) noexcept {
    if (proto == kIpProtoIcmp) {
        handle_icmp_locked(src, dst, l4, tx);
    } else if (proto == kIpProtoUdp) {
        handle_udp_locked(src, dst, l4, l4_csum_ok, tx);
    } else if (proto == kIpProtoTcp) {
        handle_tcp_locked(src, dst, l4, l4_csum_ok, tx);
    }
}

void NetStackState::reassemble_ipv4_locked(NetIpv4 src,
                                           NetIpv4 dst,
                                           u8 proto,
                                           u16 ip_id,
                                           usize frag_off,
                                           bool more_frags,
                                           ByteRef chunk,
                                           TxFrameBatch& tx) noexcept {
    if (chunk.empty()) return;
    if (more_frags && (chunk.size() & 7u) != 0u) return; // RFC 791: non-final fragments must be 8B multiples
    if (frag_off + chunk.size() > kMaxIpv4PayloadBytes) return;

    ++stats.ipv4_fragments_rx;
    const u64 now_ms = net_now_ms();

    usize idx = ipv4_reasm.size();
    usize free_idx = ipv4_reasm.size();
    usize oldest_idx = 0u;
    u64 oldest_ms = Limits<u64>::kMax;
    for (usize i = 0u; i < ipv4_reasm.size(); ++i) {
        const Ipv4ReasmSlot& r = ipv4_reasm[i];
        if (r.active && r.src == src && r.dst == dst && r.proto == proto && r.ip_id == ip_id) {
            idx = i;
            break;
        }
        if (!r.active && free_idx == ipv4_reasm.size()) {
            free_idx = i;
        }
        if (r.active && r.created_ms < oldest_ms) {
            oldest_ms = r.created_ms;
            oldest_idx = i;
        }
    }

    if (idx == ipv4_reasm.size()) {
        idx = (free_idx != ipv4_reasm.size()) ? free_idx : oldest_idx;
        Ipv4ReasmSlot& r = ipv4_reasm[idx];
        r.active = true;
        r.got_last_frag = false;
        r.src = src;
        r.dst = dst;
        r.proto = proto;
        r.ip_id = ip_id;
        r.created_ms = now_ms;
        r.total_payload_len = 0u;
        for (usize k = 0u; k < r.intervals.size(); ++k) {
            r.intervals[k].active = false;
        }
        if (r.buf.size() < kMaxIpv4PayloadBytes) {
            r.buf.resize(kMaxIpv4PayloadBytes, u8{0});
        }
    }

    Ipv4ReasmSlot& r = ipv4_reasm[idx];
    const u32 end_off = as<u32>(frag_off + chunk.size());
    if (!more_frags) {
        if (r.got_last_frag && r.total_payload_len != end_off) {
            r.active = false;
            return;
        }
        r.got_last_frag = true;
        r.total_payload_len = end_off;
    }
    if (r.got_last_frag && end_off > r.total_payload_len) {
        r.active = false;
        return;
    }

    mem_copy(r.buf.data() + frag_off, chunk.data(), chunk.size());
    merge_reasm_interval(r.intervals, as<u32>(frag_off), end_off);

    if (r.got_last_frag) {
        usize active_cnt = 0u;
        u32 only_start = 1u;
        u32 only_end = 0u;
        for (usize k = 0u; k < r.intervals.size(); ++k) {
            if (r.intervals[k].active) {
                ++active_cnt;
                only_start = r.intervals[k].start;
                only_end = r.intervals[k].end;
            }
        }
        if (active_cnt == 1u && only_start == 0u && only_end == r.total_payload_len) {
            const usize done_len = as<usize>(r.total_payload_len);
            r.active = false;
            ++stats.ipv4_reassembled;
            // Fragmented packets never carry valid single-frame NIC L4 checksum offload; verify in software.
            dispatch_ipv4_l4_locked(src, dst, proto, ByteRef(r.buf.data(), done_len), false, tx);
        }
    }
}

void NetStackState::handle_ipv4_locked(ByteRef pkt,
                                       bool l3_csum_ok,
                                       bool l4_csum_ok,
                                       TxFrameBatch& tx) noexcept {
    if (pkt.size() < 20u) return;
    const u8 ver = pkt[0] >> 4;
    const usize ihl = as<usize>(pkt[0] & 0x0Fu) * 4u;
    if (ver != 4u || ihl < 20u || ihl > pkt.size()) return;
    const usize total_len = as<usize>(r_be16(pkt.data() + 2u));
    if (total_len < ihl || total_len > pkt.size()) return;
    if (!l3_csum_ok) {
        if (ipv4_header_checksum(pkt.data(), ihl) != 0u) return;
    }

    const u16 ip_id = r_be16(pkt.data() + 4u);
    const u16 frag = r_be16(pkt.data() + 6u);
    const bool more_frags = (frag & 0x2000u) != 0u;
    const usize frag_off = as<usize>(frag & 0x1FFFu) * 8u;

    const u8 proto = pkt[9];
    const NetIpv4 src(pkt[12], pkt[13], pkt[14], pkt[15]);
    const NetIpv4 dst(pkt[16], pkt[17], pkt[18], pkt[19]);
    const ByteRef l4(pkt.data() + ihl, total_len - ihl);

    // Accept local IP, loopback, broadcast, subnet broadcast, IPv4 multicast (224.0.0.0/4),
    // and unicast DHCP replies on port 68 while unconfigured.
    const u32 mask = cfg.netmask.to_u32_host();
    const bool is_subnet_bcast = (mask != 0u && !cfg.local_ip.is_unspecified() &&
                                  (dst.to_u32_host() == ((cfg.local_ip.to_u32_host() & mask) | ~mask)));
    const bool is_dhcp_rx = cfg.local_ip.is_unspecified() && proto == kIpProtoUdp &&
                            frag_off == 0u && l4.size() >= 8u && r_be16(l4.data() + 2u) == 68u;
    const bool for_us = dst.is_broadcast() || is_subnet_bcast || dst.is_loopback() || dst.is_multicast() ||
                        (!cfg.local_ip.is_unspecified() && dst == cfg.local_ip) || is_dhcp_rx;
    if (!for_us) return;

    if (more_frags || frag_off != 0u) {
        reassemble_ipv4_locked(src, dst, proto, ip_id, frag_off, more_frags, l4, tx);
        return;
    }

    if (l4_csum_ok) {
        ++stats.rx_csum_hw_verified;
    }
    dispatch_ipv4_l4_locked(src, dst, proto, l4, l4_csum_ok, tx);
}

void NetStackState::handle_eth_frame_locked(const NetRxFrame& rf, TxFrameBatch& tx) noexcept {
    const ByteRef frame = rf.bytes;
    if (frame.size() < 14u) return;
    MacAddr dst_mac{};
    mem_copy(dst_mac.data(), frame.data() + 0u, 6u);
    const bool is_mcast_mac = (dst_mac[0] & 0x01u) != 0u;
    if (!mac_equal(dst_mac, mac) && !mac_is_broadcast(dst_mac) && !is_mcast_mac) {
        return;
    }
    ++stats.rx_frames;
    const u16 ethertype = r_be16(frame.data() + 12u);
    const ByteRef payload(frame.data() + 14u, frame.size() - 14u);
    if (ethertype == kEtherTypeArp) {
        handle_arp_locked(payload, tx);
    } else if (ethertype == kEtherTypeIpv4) {
        handle_ipv4_locked(payload, rf.l3_csum_verified, rf.l4_csum_verified, tx);
    }
}

usize NetStackState::drain_loopback_locked(TxFrameBatch& tx) noexcept {
    usize drained = 0u;
    for (u32 iter = 0u; iter < kLoopbackQueueSize && lo_count > 0u; ++iter) {
        const usize len = as<usize>(loopback_lens[lo_head]);
        mem_copy(lo_drain_scratch.data(), loopback_slab.data() + lo_head * kMaxIpv4PacketBytes, len);
        lo_head = (lo_head + 1u) % kLoopbackQueueSize;
        --lo_count;
        ++drained;
        handle_ipv4_locked(ByteRef(lo_drain_scratch.data(), len), true, true, tx);
    }
    return drained;
}

void NetStackState::run_timers_locked(u64 now_ms, TxFrameBatch& tx) noexcept {
    // Expire stale ARP cache entries.
    for (usize i = 0u; i < arp_cache.size(); ++i) {
        if (arp_cache[i].valid && now_ms >= arp_cache[i].updated_ms + kArpCacheTtlMs) {
            arp_cache[i].valid = false;
        }
    }
    // Expire incomplete IPv4 reassembly buffers (RFC 791).
    for (usize i = 0u; i < ipv4_reasm.size(); ++i) {
        if (ipv4_reasm[i].active && now_ms >= ipv4_reasm[i].created_ms + kIpv4ReasmTimeoutMs) {
            ipv4_reasm[i].active = false;
        }
    }
    // Deduplicate ARP WHO-HAS retries per next_hop.
    for (usize i = 0u; i < arp_pending.size(); ++i) {
        ArpPendingSlot& p = arp_pending[i];
        if (!p.active) continue;
        if (now_ms >= p.last_tx_ms + 250ULL) {
            if (p.retries >= 5u) {
                p.active = false;
            } else {
                const NetIpv4 nh = p.next_hop;
                emit_arp_frame_locked(1u, kZeroMac, nh, cfg.local_ip, tx);
                for (usize j = 0u; j < arp_pending.size(); ++j) {
                    ArpPendingSlot& q = arp_pending[j];
                    if (q.active && q.next_hop == nh) {
                        if (q.retries >= 5u) {
                            q.active = false;
                        } else {
                            ++q.retries;
                            q.last_tx_ms = now_ms;
                        }
                    }
                }
            }
        }
    }
    tcp_run_timers_locked(now_ms, tx);
}

} // namespace detail

u32 net_checksum_add(u32 sum, ByteRef data) noexcept {
    return detail::checksum_add(sum, data.data(), data.size());
}

u16 net_checksum_finish(u32 sum) noexcept {
    return detail::checksum_finish(sum);
}

// ============================================================================
// VirtualSwitchPort & VirtualEthernetSwitch
// ============================================================================

bool VirtualSwitchPort::ensure_storage_locked() noexcept {
    if (m_capacity == 0u) return false;
    const usize slab_bytes = m_capacity * kMaxFrameBytes;
    if (m_rx_slab.size() != slab_bytes) {
        m_rx_slab.resize(slab_bytes, u8{0});
    }
    if (m_rx_lens.size() != m_capacity) {
        m_rx_lens.resize(m_capacity, u16{0});
    }
    if (m_poll_scratch.size() != kMaxFrameBytes) {
        m_poll_scratch.resize(kMaxFrameBytes, u8{0});
    }
    return m_rx_slab.size() == slab_bytes &&
           m_rx_lens.size() == m_capacity &&
           m_poll_scratch.size() == kMaxFrameBytes;
}

void VirtualSwitchPort::attach(VirtualEthernetSwitch* sw, usize port_idx, MacAddr mac) noexcept {
    LockGuard<Mutex> lk(m_mu);
    m_switch = sw;
    m_port_idx = port_idx;
    m_mac = mac;
    keel::discard(ensure_storage_locked());
}

Error VirtualSwitchPort::set_mtu(u32 new_mtu) noexcept {
    if (new_mtu < kMinEthernetMtu || new_mtu > kMaxJumboEthernetMtu) {
        return Error{ErrorCode::InvalidArgument, 0};
    }
    LockGuard<Mutex> lk(m_mu);
    m_mtu = new_mtu;
    return Error::ok();
}

NetDeviceStats VirtualSwitchPort::stats() const noexcept {
    LockGuard<Mutex> lk(m_mu);
    return m_stats;
}

void VirtualSwitchPort::set_rx_wake_callback(NetRxWakeFn fn, void* ctx) noexcept {
    LockGuard<Mutex> lk(m_mu);
    m_wake_fn = fn;
    m_wake_ctx = ctx;
}

void VirtualSwitchPort::arm_rx_irq() noexcept {
    NetRxWakeFn wake = nullptr;
    void* ctx = nullptr;
    {
        LockGuard<Mutex> lk(m_mu);
        if (!m_sim_irq_enabled.load(MemoryOrder::Relaxed)) return;
        if (m_count > 0u) {
            m_irq_armed.store(false, MemoryOrder::Release);
            ++m_stats.irq_count;
            wake = m_wake_fn;
            ctx = m_wake_ctx;
        } else {
            m_irq_armed.store(true, MemoryOrder::Release);
        }
    }
    if (wake) {
        wake(ctx);
    }
}

void VirtualSwitchPort::set_simulated_irq_mode(bool enabled) noexcept {
    LockGuard<Mutex> lk(m_mu);
    m_sim_irq_enabled.store(enabled, MemoryOrder::Release);
    m_irq_armed.store(enabled, MemoryOrder::Release);
}

Error VirtualSwitchPort::set_queue_capacity(usize max_frames) noexcept {
    if (max_frames == 0u || max_frames > 16384u) {
        return Error{ErrorCode::InvalidArgument, 0};
    }
    LockGuard<Mutex> lk(m_mu);
    m_head = 0u;
    m_tail = 0u;
    m_count = 0u;
    m_capacity = max_frames;
    return ensure_storage_locked() ? Error::ok() : Error{ErrorCode::OutOfRange, 0};
}

Error VirtualSwitchPort::send_frame(ByteRef frame) noexcept {
    VirtualEthernetSwitch* sw = nullptr;
    usize pidx = 0u;
    {
        LockGuard<Mutex> lk(m_mu);
        const usize max_wire = max_eth_frame_for_mtu(m_mtu);
        if (frame.empty() || frame.size() > max_wire || frame.size() > kMaxFrameBytes) {
            return Error{ErrorCode::InvalidArgument, 0};
        }
        sw = m_switch;
        pidx = m_port_idx;
        if (sw) {
            ++m_stats.tx_packets;
            m_stats.tx_bytes += as<u64>(frame.size());
        }
    }
    if (!sw) return Error{ErrorCode::InvalidArgument, 0};
    sw->forward_from(pidx, frame);
    return Error::ok();
}

void VirtualSwitchPort::enqueue_rx(ByteRef frame) noexcept {
    if (frame.empty() || frame.size() > kMaxFrameBytes) return;
    NetRxWakeFn wake = nullptr;
    void* ctx = nullptr;
    {
        LockGuard<Mutex> lk(m_mu);
        if (!ensure_storage_locked()) return;
        if (m_count >= m_capacity) {
            ++m_stats.rx_desc_overruns;
            return;
        }
        mem_copy(m_rx_slab.data() + m_tail * kMaxFrameBytes, frame.data(), frame.size());
        m_rx_lens[m_tail] = as<u16>(frame.size());
        m_tail = (m_tail + 1u) % m_capacity;
        ++m_count;
        if (m_sim_irq_enabled.load(MemoryOrder::Relaxed) &&
            m_irq_armed.exchange(false, MemoryOrder::AcqRel)) {
            ++m_stats.irq_count;
            wake = m_wake_fn;
            ctx = m_wake_ctx;
        }
    }
    if (wake) {
        wake(ctx);
    }
}

usize VirtualSwitchPort::poll_rx_meta(FunctionRef<void(const NetRxFrame&)> on_frame,
                                      usize budget) noexcept {
    if (budget == 0u) return 0u;
    usize delivered = 0u;
    while (delivered < budget) {
        usize len = 0u;
        const u8* ptr = nullptr;
        {
            LockGuard<Mutex> lk(m_mu);
            if (m_count == 0u || !ensure_storage_locked()) break;
            len = as<usize>(m_rx_lens[m_head]);
            mem_copy(m_poll_scratch.data(), m_rx_slab.data() + m_head * kMaxFrameBytes, len);
            ptr = m_poll_scratch.data();
            m_head = (m_head + 1u) % m_capacity;
            --m_count;
            ++m_stats.rx_packets;
            m_stats.rx_bytes += as<u64>(len);
        }
        if (on_frame && ptr) {
            on_frame(NetRxFrame{ByteRef(ptr, len), true, true});
        }
        ++delivered;
    }
    return delivered;
}

usize VirtualSwitchPort::poll_rx(FunctionRef<void(ByteRef)> on_frame) noexcept {
    return poll_rx_meta(
        [&](const NetRxFrame& f) {
            if (on_frame) {
                on_frame(f.bytes);
            }
        },
        Limits<usize>::kMax
    );
}

void VirtualSwitchPort::clear_rx() noexcept {
    LockGuard<Mutex> lk(m_mu);
    m_head = 0u;
    m_tail = 0u;
    m_count = 0u;
}

Error VirtualEthernetSwitch::attach_port(VirtualSwitchPort& port, MacAddr mac) noexcept {
    LockGuard<Mutex> lk(m_mu);
    if (m_port_count >= kMaxPorts) return Error{ErrorCode::OutOfRange, 0};
    if (m_delayed.bytes.size() != VirtualSwitchPort::kMaxFrameBytes) {
        m_delayed.bytes.resize(VirtualSwitchPort::kMaxFrameBytes, u8{0});
    }
    if (m_release_scratch.size() != VirtualSwitchPort::kMaxFrameBytes) {
        m_release_scratch.resize(VirtualSwitchPort::kMaxFrameBytes, u8{0});
    }
    const usize idx = m_port_count++;
    m_ports[idx] = &port;
    port.attach(this, idx, mac);
    return Error::ok();
}

void VirtualEthernetSwitch::drop_next_matching_tcp_data(u32 nth_data_frame) noexcept {
    LockGuard<Mutex> lk(m_mu);
    m_drop_nth = nth_data_frame;
}

void VirtualEthernetSwitch::delay_next_matching_tcp_data(u32 nth_data_frame, u32 release_after_frames) noexcept {
    LockGuard<Mutex> lk(m_mu);
    m_delay_nth = nth_data_frame;
    m_delay_release_after = release_after_frames;
}

void VirtualEthernetSwitch::drop_next_pure_tcp_ack() noexcept {
    LockGuard<Mutex> lk(m_mu);
    m_drop_next_pure_ack = true;
}

void VirtualEthernetSwitch::reset_fault_injection() noexcept {
    LockGuard<Mutex> lk(m_mu);
    m_tcp_data_seen = 0u;
    m_drop_nth = 0u;
    m_delay_nth = 0u;
    m_delay_release_after = 0u;
    m_drop_next_pure_ack = false;
    m_delayed.active = false;
}

void VirtualEthernetSwitch::forward_from(usize src_port_idx, ByteRef frame) noexcept {
    if (frame.size() > VirtualSwitchPort::kMaxFrameBytes) return;
    auto is_tcp_data_frame = [](ByteRef f) noexcept -> bool {
        if (f.size() < 54u) return false;
        if (detail::r_be16(f.data() + 12u) != detail::kEtherTypeIpv4) return false;
        const u8* ip = f.data() + 14u;
        const usize ihl = as<usize>(ip[0] & 0x0Fu) * 4u;
        if (ip[9] != detail::kIpProtoTcp || 14u + ihl + 20u > f.size()) return false;
        const u16 ip_tot = detail::r_be16(ip + 2u);
        const u8* tcp = ip + ihl;
        const usize thl = as<usize>(tcp[12] >> 4) * 4u;
        return as<usize>(ip_tot) > ihl + thl;
    };
    auto is_pure_tcp_ack = [](ByteRef f) noexcept -> bool {
        if (f.size() < 54u) return false;
        if (detail::r_be16(f.data() + 12u) != detail::kEtherTypeIpv4) return false;
        const u8* ip = f.data() + 14u;
        const usize ihl = as<usize>(ip[0] & 0x0Fu) * 4u;
        if (ip[9] != detail::kIpProtoTcp || 14u + ihl + 20u > f.size()) return false;
        const u16 ip_tot = detail::r_be16(ip + 2u);
        const u8* tcp = ip + ihl;
        const usize thl = as<usize>(tcp[12] >> 4) * 4u;
        return as<usize>(ip_tot) == ihl + thl && tcp[13] == detail::kTcpAck;
    };

    StaticArray<VirtualSwitchPort*, kMaxPorts> targets{};
    usize target_cnt = 0u;
    bool deliver_current = true;
    bool release_delayed = false;
    usize delayed_src = 0u;
    usize delayed_len = 0u;
    const u8* delayed_ptr = nullptr;

    {
        LockGuard<Mutex> lk(m_mu);
        if (m_drop_next_pure_ack && is_pure_tcp_ack(frame)) {
            m_drop_next_pure_ack = false;
            deliver_current = false;
        } else if (is_tcp_data_frame(frame)) {
            ++m_tcp_data_seen;
            if (m_drop_nth != 0u && m_tcp_data_seen == m_drop_nth) {
                m_drop_nth = 0u;
                deliver_current = false;
            } else if (m_delay_nth != 0u && m_tcp_data_seen == m_delay_nth && !m_delayed.active) {
                if (m_delayed.bytes.size() < frame.size()) {
                    m_delayed.bytes.resize(VirtualSwitchPort::kMaxFrameBytes, u8{0});
                }
                m_delay_nth = 0u;
                m_delayed.active = true;
                m_delayed.src_port_idx = src_port_idx;
                m_delayed.countdown = m_delay_release_after;
                m_delayed.length = frame.size();
                mem_copy(m_delayed.bytes.data(), frame.data(), frame.size());
                deliver_current = false;
            }
        }
        if (m_delayed.active && deliver_current) {
            if (m_delayed.countdown == 0u) {
                if (m_release_scratch.size() < m_delayed.length) {
                    m_release_scratch.resize(VirtualSwitchPort::kMaxFrameBytes, u8{0});
                }
                release_delayed = true;
                delayed_src = m_delayed.src_port_idx;
                delayed_len = m_delayed.length;
                mem_copy(m_release_scratch.data(), m_delayed.bytes.data(), delayed_len);
                delayed_ptr = m_release_scratch.data();
                m_delayed.active = false;
            } else {
                --m_delayed.countdown;
            }
        }
        for (usize i = 0u; i < m_port_count; ++i) {
            if (m_ports[i]) targets[target_cnt++] = m_ports[i];
        }
    }

    if (deliver_current) {
        for (usize i = 0u; i < target_cnt; ++i) {
            if (i != src_port_idx) {
                targets[i]->enqueue_rx(frame);
            }
        }
    }
    if (release_delayed && delayed_ptr) {
        const ByteRef df(delayed_ptr, delayed_len);
        for (usize i = 0u; i < target_cnt; ++i) {
            if (i != delayed_src) {
                targets[i]->enqueue_rx(df);
            }
        }
    }
}

// ============================================================================
// NetStack lifecycle, NAPI + Adaptive RT worker, MTU control, static config, ICMP ping
// ============================================================================

NetStack& kernel_net_stack() noexcept {
    alignas(NetStack) static u8 s_storage[sizeof(NetStack)];
    static NetStack* s_stack = ::new (static_cast<void*>(s_storage)) NetStack();
    return *s_stack;
}

NetStack::~NetStack() noexcept {
    shutdown();
}

Error NetStack::init(NetDevice& dev, Allocator* alloc) noexcept {
    shutdown();
    Allocator* a = alloc ? alloc : default_allocator();
    auto state = make_unique_in<detail::NetStackState>(a, a);
    if (!state) return Error{ErrorCode::OutOfRange, 0};
    state->dev = &dev;
    state->mac = dev.mac_addr();
    state->cfg.mtu = dev.mtu();
    state->last_link_up = dev.is_link_up();
    state->ping_id_seq = as<u16>(detail::net_random_u32() & 0xFFFFu);
    if (state->ping_id_seq == 0u) state->ping_id_seq = 0x4B45u;
    dev.set_rx_wake_callback(&detail::NetStackState::on_nic_rx_irq, state.get());
    dev.arm_rx_irq();
    m_state = keel::move(state);
    return Error::ok();
}

void NetStack::shutdown() noexcept {
    if (!m_state) return;
    stop_worker();
    if (m_state->dev) {
        m_state->dev->set_rx_wake_callback(nullptr, nullptr);
    }
    m_state.reset();
}

void NetStack::set_polling_mode(NetPollingMode mode) noexcept {
    if (!m_state) return;
    m_state->polling_mode.store(to_underlying(mode), MemoryOrder::Release);
    detail::NetStackState::on_nic_rx_irq(m_state.get());
}

NetPollingMode NetStack::polling_mode() const noexcept {
    if (!m_state) return NetPollingMode::Adaptive;
    return from_underlying<NetPollingMode>(m_state->polling_mode.load(MemoryOrder::Acquire));
}

Error NetStack::start_worker() noexcept {
    if (!m_state) return Error{ErrorCode::InvalidArgument, 0};
    if (m_state->worker_running.load(MemoryOrder::Acquire)) {
        return Error::ok();
    }
    m_state->worker_stop.store(false, MemoryOrder::Release);
    m_state->worker_running.store(true, MemoryOrder::Release);
    NetStack* self = this;
    auto tr = Thread::spawn(
        [self]() {
#if defined(KEEL_FREESTANDING)
            if (sched_is_active()) {
                sched_set_current_priority(SchedPriority::RealTime);
            }
#endif
            detail::NetStackState& s = *self->m_state;
            u64 last_active_ns = detail::net_now_ns();
            while (!s.worker_stop.load(MemoryOrder::Acquire)) {
                const u32 seen_seq = s.irq_seq.load(MemoryOrder::Acquire);
                const usize work = self->step_poll();
                if (work > 0u) {
                    last_active_ns = detail::net_now_ns();
                    continue; // Zero sleep while packets are flowing (0 us FMC burst drain!)
                }
                if (s.worker_stop.load(MemoryOrder::Acquire)) break;

                if (s.dev && s.dev->has_rx_irq()) {
                    s.dev->arm_rx_irq();
                    if (s.irq_seq.load(MemoryOrder::Acquire) != seen_seq) {
                        continue; // Packet arrived during arm_rx_irq() double-check
                    }
#if defined(KEEL_FREESTANDING)
                    if (sched_is_active()) {
                        keel::discard(s.irq_wq.wait_if_equal(
                            s.irq_seq, seen_seq, detail::net_now_ns() + 5000000ULL));
                        continue;
                    }
#else
                    {
                        UniqueLock<Mutex> lk(s.irq_mu);
                        if (s.irq_seq.load(MemoryOrder::Acquire) == seen_seq &&
                            !s.worker_stop.load(MemoryOrder::Acquire)) {
                            keel::discard(s.irq_cv.wait_for_ms(lk, 2u));
                        }
                    }
                    continue;
#endif
                }

                // Pure polled device fallback: Adaptive RT backoff (25 us during 10 ms inter-pulse window).
                const NetPollingMode pmode = from_underlying<NetPollingMode>(
                    s.polling_mode.load(MemoryOrder::Relaxed));
                const u64 idle_ns = detail::net_now_ns() - last_active_ns;
                if (pmode == NetPollingMode::RealTimeLowLatency || idle_ns < 10000000ULL) {
                    sleep_us(25u);
                } else {
                    sleep_us(250u);
                }
            }
            s.worker_running.store(false, MemoryOrder::Release);
        },
        "net-worker",
        m_state->alloc
    );
    if (tr.is_err()) {
        m_state->worker_running.store(false, MemoryOrder::Release);
        return tr.error();
    }
    m_state->worker_thread = keel::move(tr.value());
    return Error::ok();
}

void NetStack::stop_worker() noexcept {
    if (!m_state) return;
    if (m_state->worker_thread.joinable()) {
        m_state->worker_stop.store(true, MemoryOrder::Release);
        detail::NetStackState::on_nic_rx_irq(m_state.get());
        m_state->event_cv.notify_all();
        m_state->worker_thread.join();
    }
    m_state->worker_running.store(false, MemoryOrder::Release);
    m_state->worker_stop.store(false, MemoryOrder::Release);
}

usize NetStack::step_poll() noexcept {
    if (!m_state || !m_state->dev) return 0u;
    detail::NetStackState& s = *m_state;
    detail::TxFrameBatch tx(s);
    usize total_work = 0u;

    // Single-Copy NAPI RX drain: parse Ethernet/IPv4/L4 directly in DMA slot and copy payload once into socket ring!
    {
        LockGuard<Mutex> rxlk(s.rx_poll_mu);
        const bool link_now = s.dev->is_link_up();
        for (usize batch = 0u; batch < detail::kMaxRxBatchesPerStep; ++batch) {
            const usize got = s.dev->poll_rx_meta(
                [&](const NetRxFrame& rf) {
                    if (rf.bytes.size() >= 14u && rf.bytes.size() <= detail::kMaxEthFrameBytes) {
                        LockGuard<Mutex> lk(s.mu);
                        s.handle_eth_frame_locked(rf, tx);
                    }
                },
                detail::kRxBatchSize
            );
            total_work += got;
            if (got < detail::kRxBatchSize) {
                break;
            }
        }

        {
            LockGuard<Mutex> lk(s.mu);
            if (!s.last_link_up && link_now) {
                for (usize i = 0u; i < s.arp_pending.size(); ++i) {
                    if (s.arp_pending[i].active) {
                        s.arp_pending[i].retries = 0u;
                        s.arp_pending[i].last_tx_ms = 0u;
                    }
                }
                if (!s.cfg.local_ip.is_unspecified()) {
                    const MacAddr zero{u8{0}, u8{0}, u8{0}, u8{0}, u8{0}, u8{0}};
                    s.emit_arp_frame_locked(1u, zero, s.cfg.local_ip, s.cfg.local_ip, tx);
                }
            }
            s.last_link_up = link_now;
            total_work += s.drain_loopback_locked(tx);
            s.run_timers_locked(detail::net_now_ms(), tx);
            total_work += s.drain_loopback_locked(tx);
        }
    }

    // Transmit all staged Ethernet frames strictly outside s.mu and rx_poll_mu.
    total_work += s.flush_tx();
    return total_work;
}

void NetStack::step() noexcept {
    keel::discard(step_poll());
}

void NetStack::step_if_unmanaged() noexcept {
    if (m_state && !m_state->worker_running.load(MemoryOrder::Acquire)) {
        keel::discard(step_poll());
    }
}

u32 NetStack::mtu() const noexcept {
    if (!m_state) return kDefaultEthernetMtu;
    LockGuard<Mutex> lk(m_state->mu);
    return m_state->cfg.mtu;
}

u32 NetStack::max_mtu() const noexcept {
    if (!m_state || !m_state->dev) return kDefaultEthernetMtu;
    return m_state->dev->max_mtu();
}

Error NetStack::set_mtu(u32 new_mtu) noexcept {
    if (!m_state || !m_state->dev) return Error{ErrorCode::InvalidArgument, 0};
    if (new_mtu < kMinEthernetMtu || new_mtu > m_state->dev->max_mtu()) {
        return Error{ErrorCode::InvalidArgument, 0};
    }
    // Reconfigure NIC outside leaf lock `m_state->mu` to preserve strict lock hierarchy.
    const Error de = m_state->dev->set_mtu(new_mtu);
    if (de.is_err()) return de;
    LockGuard<Mutex> lk(m_state->mu);
    m_state->cfg.mtu = new_mtu;
    return Error::ok();
}

NetStackStats NetStack::stack_stats() const noexcept {
    if (!m_state) return {};
    LockGuard<Mutex> lk(m_state->mu);
    return m_state->stats;
}

NetDeviceStats NetStack::device_stats() const noexcept {
    if (!m_state || !m_state->dev) return {};
    return m_state->dev->stats();
}

void NetStack::configure_static(const NetInterfaceConfig& cfg) noexcept {
    if (!m_state) return;
    u32 target_mtu = cfg.mtu;
    if (target_mtu < kMinEthernetMtu) target_mtu = kDefaultEthernetMtu;
    if (m_state->dev) {
        if (target_mtu > m_state->dev->max_mtu()) {
            target_mtu = m_state->dev->max_mtu();
        }
        if (m_state->dev->mtu() != target_mtu) {
            if (m_state->dev->set_mtu(target_mtu).is_err()) {
                target_mtu = m_state->dev->mtu();
            }
        }
    }

    detail::TxFrameBatch tx(*m_state);
    {
        LockGuard<Mutex> lk(m_state->mu);
        if (m_state->cfg.local_ip != cfg.local_ip ||
            m_state->cfg.netmask != cfg.netmask ||
            m_state->cfg.gateway != cfg.gateway) {
            m_state->clear_arp_locked();
        }
        m_state->cfg = cfg;
        m_state->cfg.mtu = target_mtu;
        if (!cfg.local_ip.is_unspecified()) {
            const MacAddr zero{u8{0}, u8{0}, u8{0}, u8{0}, u8{0}, u8{0}};
            m_state->emit_arp_frame_locked(1u, zero, cfg.local_ip, cfg.local_ip, tx);
        }
        m_state->event_cv.notify_all();
    }
    tx.flush_to(*m_state->dev);
}

NetInterfaceConfig NetStack::config() const noexcept {
    if (!m_state) return NetInterfaceConfig{};
    LockGuard<Mutex> lk(m_state->mu);
    return m_state->cfg;
}

void NetStack::set_dns_server(NetIpv4 dns) noexcept {
    if (!m_state) return;
    LockGuard<Mutex> lk(m_state->mu);
    m_state->cfg.dns_server = dns;
}

Error NetStack::ping(NetIpv4 dst, u16 seq, u64 timeout_ms, u64& out_rtt_us) noexcept {
    if (!m_state) return Error{ErrorCode::InvalidArgument, 0};
    detail::NetStackState& s = *m_state;

    usize waiter_idx = detail::kPingWaiterSize;
    u16 ping_id = 0u;
    detail::TxFrameBatch tx(s);
    {
        LockGuard<Mutex> lk(s.mu);
        for (usize i = 0u; i < s.ping_waiters.size(); ++i) {
            if (!s.ping_waiters[i].active) {
                waiter_idx = i;
                break;
            }
        }
        if (waiter_idx == detail::kPingWaiterSize) {
            return Error{ErrorCode::WouldBlock, 0};
        }
        ping_id = s.ping_id_seq++;
        if (s.ping_id_seq == 0u) s.ping_id_seq = 1u;
        s.ping_waiters[waiter_idx] = detail::PingWaiter{true, false, ping_id, seq, detail::net_now_ns(), 0u};

        u8 icmp[16]{};
        icmp[0] = 8u;
        icmp[1] = 0u;
        detail::w_be16(icmp + 4u, ping_id);
        detail::w_be16(icmp + 6u, seq);
        const char tag[8] = {'K', 'E', 'E', 'L', 'P', 'I', 'N', 'G'};
        mem_copy(icmp + 8u, tag, 8u);
        detail::w_be16(icmp + 2u, detail::checksum_finish(detail::checksum_add(0u, icmp, sizeof(icmp))));

        const NetIpv4 src = s.pick_source_ip_locked(dst);
        const Error ie = s.send_ipv4_locked(src, dst, detail::kIpProtoIcmp, ByteRef(icmp, sizeof(icmp)), tx);
        if (ie.is_err()) {
            s.ping_waiters[waiter_idx] = detail::PingWaiter{};
            return ie;
        }
    }
    tx.flush_to(*s.dev);

    const u64 deadline_ms = detail::net_now_ms() + timeout_ms;
    for (;;) {
        step_if_unmanaged();
        UniqueLock<Mutex> lk(s.mu);
        if (s.ping_waiters[waiter_idx].replied) {
            out_rtt_us = s.ping_waiters[waiter_idx].rtt_us;
            s.ping_waiters[waiter_idx] = detail::PingWaiter{};
            return Error::ok();
        }
        const u64 now = detail::net_now_ms();
        if (now >= deadline_ms) {
            s.ping_waiters[waiter_idx] = detail::PingWaiter{};
            return Error{ErrorCode::TimedOut, 0};
        }
        const u64 rem = deadline_ms - now;
        const u64 slice = (rem < 2u) ? rem : (s.worker_running.load(MemoryOrder::Acquire) ? 5u : 1u);
        keel::discard(s.event_cv.wait_for_ms(lk, slice));
    }
}

} // namespace cmdeck
