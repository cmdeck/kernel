#pragma once
#include "cmdeck/abi/prelude.h"

#include "cmdeck/kernel/framebuffer.h"
#include "cmdeck/kernel/page_alloc.h"
#include "keel/core.h"
#include "keel/error.h"

namespace cmdeck {

struct X86EfiMemMapView {
    const u8* base = nullptr;
    usize entry_count = 0u;
    usize desc_stride = 0u;
};

struct X86PeImageRange {
    u64 image_base = 0u;
    u64 image_size = 0u;
};

struct X86BootPtPool {
    u64 base_phys = 0u;
    usize total_pages = 0u;
    usize used_pages = 0u;
};

[[nodiscard]] Error x86_64_init_mmu(PageBitmapAllocator& pages,
                                    const X86EfiMemMapView& mem_map,
                                    const X86PeImageRange& kernel_pe,
                                    const FramebufferInfo* fb,
                                    X86BootPtPool* boot_pt_pool = nullptr) noexcept;

[[nodiscard]] Error x86_64_ensure_mmio_uc(u64 phys_addr, usize byte_len) noexcept;
[[nodiscard]] u64 x86_64_prepare_efi_rt_cr3() noexcept;
void x86_64_set_ap_trampoline_phys(u64 phys_addr) noexcept;
[[nodiscard]] u64 x86_64_ap_trampoline_phys() noexcept;

} // namespace cmdeck
