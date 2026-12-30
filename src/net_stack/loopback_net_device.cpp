#include "cmdeck/kernel/net_device.h"
#include "keel/memory.h"

namespace cmdeck {
using namespace keel;

bool LoopbackNetDevice::ensure_storage() noexcept {
    const usize needed = kQueueCapacity * kMaxFrameBytes;
    if (m_slab.size() == needed) return true;
    m_slab.resize(needed, u8{0});
    return m_slab.size() == needed;
}

Error LoopbackNetDevice::set_mtu(u32 new_mtu) noexcept {
    if (new_mtu < kMinEthernetMtu || new_mtu > kMaxJumboEthernetMtu) {
        return Error{ErrorCode::InvalidArgument, 0};
    }
    m_mtu = new_mtu;
    return Error::ok();
}

Error LoopbackNetDevice::send_frame(ByteRef frame) noexcept {
    const usize max_wire = max_eth_frame_for_mtu(m_mtu);
    if (frame.empty() || frame.size() > max_wire || frame.size() > kMaxFrameBytes) {
        return Error{ErrorCode::InvalidArgument, 0};
    }
    if (m_count >= kQueueCapacity) {
        ++m_stats.rx_desc_overruns;
        return Error{ErrorCode::WouldBlock, 0};
    }
    if (!ensure_storage()) {
        return Error{ErrorCode::OutOfRange, 0};
    }
    u8* dst = m_slab.data() + m_tail * kMaxFrameBytes;
    mem_copy(dst, frame.data(), frame.size());
    m_lengths[m_tail] = as<u16>(frame.size());
    m_tail = (m_tail + 1u) % kQueueCapacity;
    ++m_count;
    ++m_stats.tx_packets;
    m_stats.tx_bytes += as<u64>(frame.size());
    return Error::ok();
}

usize LoopbackNetDevice::poll_rx_meta(FunctionRef<void(const NetRxFrame&)> on_frame,
                                      usize budget) noexcept {
    if (budget == 0u || m_count == 0u || m_slab.empty()) return 0u;
    usize delivered = 0u;
    while (m_count > 0u && delivered < budget) {
        const usize idx = m_head;
        const usize len = as<usize>(m_lengths[idx]);
        const ByteRef view(m_slab.data() + idx * kMaxFrameBytes, len);
        m_head = (m_head + 1u) % kQueueCapacity;
        --m_count;
        ++m_stats.rx_packets;
        m_stats.rx_bytes += as<u64>(len);
        if (on_frame) {
            on_frame(NetRxFrame{view, true, true});
        }
        ++delivered;
    }
    return delivered;
}

usize LoopbackNetDevice::poll_rx(FunctionRef<void(ByteRef)> on_frame) noexcept {
    return poll_rx_meta(
        [&](const NetRxFrame& f) {
            if (on_frame) {
                on_frame(f.bytes);
            }
        },
        Limits<usize>::kMax
    );
}

void LoopbackNetDevice::clear() noexcept {
    m_head = 0u;
    m_tail = 0u;
    m_count = 0u;
}

} // namespace cmdeck
