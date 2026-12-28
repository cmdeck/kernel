#pragma once
#include "cmdeck/abi/prelude.h"

#include "keel/atomic.h"
#include "cmdeck/kernel/page_alloc.h"
#include "keel/core.h"
#include "keel/error.h"
#include "keel/ref.h"
#include "keel/result.h"

namespace cmdeck {

// Architecture-independent DMA memory ordering barriers.
inline void dma_wmb() noexcept {
#if defined(KEEL_FREESTANDING) && defined(__aarch64__)
    asm volatile("dsb ishst" ::: "memory");
#elif defined(KEEL_FREESTANDING) && defined(__x86_64__)
    asm volatile("sfence" ::: "memory");
#elif defined(KEEL_FREESTANDING) && defined(__riscv)
    asm volatile("fence ow, ow" ::: "memory");
#elif defined(KEEL_FREESTANDING) && defined(__loongarch__)
    asm volatile("dbar 0" ::: "memory");
#else
    Atomic<u32> f{0u};
    f.store(1u, MemoryOrder::Release);
#endif
}

inline void dma_rmb() noexcept {
#if defined(KEEL_FREESTANDING) && defined(__aarch64__)
    asm volatile("dsb ishld" ::: "memory");
#elif defined(KEEL_FREESTANDING) && defined(__x86_64__)
    asm volatile("lfence" ::: "memory");
#elif defined(KEEL_FREESTANDING) && defined(__riscv)
    asm volatile("fence ir, ir" ::: "memory");
#elif defined(KEEL_FREESTANDING) && defined(__loongarch__)
    asm volatile("dbar 0" ::: "memory");
#else
    Atomic<u32> f{0u};
    keel::discard(f.load(MemoryOrder::Acquire));
#endif
}

inline void dma_mb() noexcept {
#if defined(KEEL_FREESTANDING) && defined(__aarch64__)
    asm volatile("dsb sy" ::: "memory");
#elif defined(KEEL_FREESTANDING) && defined(__x86_64__)
    asm volatile("mfence" ::: "memory");
#elif defined(KEEL_FREESTANDING) && defined(__riscv)
    asm volatile("fence iorw, iorw" ::: "memory");
#elif defined(KEEL_FREESTANDING) && defined(__loongarch__)
    asm volatile("dbar 0" ::: "memory");
#else
    Atomic<u32> f{0u};
    keel::discard(f.exchange(1u, MemoryOrder::SeqCst));
#endif
}

// Flushes CPU D-cache lines covering [addr, addr + bytes) out to PoC before non-coherent GPU/DMA reads.
inline void dma_clean_cache_range(const void* addr, usize bytes) noexcept {
    if (!addr || bytes == 0u) return;
#if defined(KEEL_FREESTANDING) && defined(__aarch64__)
    constexpr usize kLine = 64u;
    const usize start = reinterpret_cast<usize>(addr) & ~(kLine - 1u);
    const usize end = (reinterpret_cast<usize>(addr) + bytes + kLine - 1u) & ~(kLine - 1u);
    for (usize p = start; p < end; p += kLine) {
        asm volatile("dc cvac, %0" :: "r"(p) : "memory");
    }
    asm volatile("dsb sy" ::: "memory");
#else
    dma_wmb();
#endif
}

// Cleans and invalidates CPU D-cache lines covering [addr, addr + bytes) before CPU readback after GPU/DMA writes.
inline void dma_invalidate_cache_range(void* addr, usize bytes) noexcept {
    if (!addr || bytes == 0u) return;
#if defined(KEEL_FREESTANDING) && defined(__aarch64__)
    constexpr usize kLine = 64u;
    const usize start = reinterpret_cast<usize>(addr) & ~(kLine - 1u);
    const usize end = (reinterpret_cast<usize>(addr) + bytes + kLine - 1u) & ~(kLine - 1u);
    for (usize p = start; p < end; p += kLine) {
        asm volatile("dc civac, %0" :: "r"(p) : "memory");
    }
    asm volatile("dsb sy" ::: "memory");
#else
    dma_rmb();
#endif
}

// Move-only RAII owner for physically contiguous, zero-initialized DMA pages backed by PageBitmapAllocator.
class DmaBuffer {
public:
    constexpr DmaBuffer() noexcept = default;
    ~DmaBuffer() noexcept { reset(); }

    DmaBuffer(const DmaBuffer&) = delete;
    DmaBuffer& operator=(const DmaBuffer&) = delete;

    DmaBuffer(DmaBuffer&& other) noexcept
        : m_pool(other.m_pool), m_phys(other.m_phys), m_virt(other.m_virt), m_pages(other.m_pages) {
        other.m_pool = nullptr;
        other.m_phys = 0u;
        other.m_virt = nullptr;
        other.m_pages = 0u;
    }

    DmaBuffer& operator=(DmaBuffer&& other) noexcept {
        if (this != &other) {
            reset();
            m_pool = other.m_pool;
            m_phys = other.m_phys;
            m_virt = other.m_virt;
            m_pages = other.m_pages;
            other.m_pool = nullptr;
            other.m_phys = 0u;
            other.m_virt = nullptr;
            other.m_pages = 0u;
        }
        return *this;
    }

    [[nodiscard]] static Result<DmaBuffer> alloc(PageBitmapAllocator& pool,
                                                 usize page_count,
                                                 usize align_pages = 1u,
                                                 u64 max_phys_addr = 0u) noexcept;

    void reset() noexcept;

    [[nodiscard]] bool is_valid() const noexcept { return m_phys != 0u && m_virt != nullptr && m_pages > 0u; }
    [[nodiscard]] explicit operator bool() const noexcept { return is_valid(); }
    [[nodiscard]] u64 phys() const noexcept { return m_phys; }
    [[nodiscard]] u8* virt() const noexcept { return m_virt; }
    [[nodiscard]] usize page_count() const noexcept { return m_pages; }
    [[nodiscard]] usize size_bytes() const noexcept { return m_pages * PageBitmapAllocator::kPageSize; }
    [[nodiscard]] MutByteRef bytes() const noexcept {
        if (!is_valid()) return {};
        return MutByteRef(m_virt, size_bytes());
    }

private:
    DmaBuffer(PageBitmapAllocator* pool, u64 phys, u8* virt, usize pages) noexcept
        : m_pool(pool), m_phys(phys), m_virt(virt), m_pages(pages) {}

    PageBitmapAllocator* m_pool = nullptr;
    u64 m_phys = 0u;
    u8* m_virt = nullptr;
    usize m_pages = 0u;
};

} // namespace cmdeck
