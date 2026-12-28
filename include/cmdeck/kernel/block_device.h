#pragma once
#include "cmdeck/abi/prelude.h"

#include "keel/core.h"
#include "keel/error.h"
#include "keel/memory.h"
#include "keel/ref.h"
#include "keel/result.h"

namespace cmdeck {

// Architecture-independent block storage interface implemented by RamBlockDevice, virtio-blk, NVMe, AHCI, SDHCI, and USB MSC.
class BlockDevice {
public:
    virtual ~BlockDevice() noexcept = default;

    [[nodiscard]] virtual u32 block_size() const noexcept = 0;
    [[nodiscard]] virtual u64 block_count() const noexcept = 0;

    // Removable media (USB flash, SD card) return true; fixed internal SSDs (NVMe, AHCI) return false.
    [[nodiscard]] virtual bool is_removable() const noexcept { return false; }

    // Reads whole blocks starting at logical block address `lba`. `dst.size()` must be a multiple of `block_size()`.
    [[nodiscard]] virtual Error read_blocks(u64 lba, MutByteRef dst) noexcept = 0;

    // Writes whole blocks starting at logical block address `lba`. `src.size()` must be a multiple of `block_size()`.
    [[nodiscard]] virtual Error write_blocks(u64 lba, ByteRef src) noexcept = 0;

    [[nodiscard]] virtual Error flush() noexcept { return Error::ok(); }
};

// Kernel-enforced read-only wrapper used to protect internal fixed disks (NVMe/AHCI) from accidental writes.
class WriteProtectedBlockDevice final : public BlockDevice {
public:
    explicit WriteProtectedBlockDevice(BlockDevice* inner = nullptr) noexcept : m_inner(inner) {}

    void reset(BlockDevice* inner = nullptr) noexcept { m_inner = inner; }
    [[nodiscard]] BlockDevice* inner() const noexcept { return m_inner; }
    [[nodiscard]] bool is_write_protected() const noexcept { return true; }

    [[nodiscard]] u32 block_size() const noexcept override {
        return m_inner ? m_inner->block_size() : 0u;
    }
    [[nodiscard]] u64 block_count() const noexcept override {
        return m_inner ? m_inner->block_count() : 0u;
    }
    [[nodiscard]] bool is_removable() const noexcept override {
        return m_inner ? m_inner->is_removable() : false;
    }
    [[nodiscard]] Error read_blocks(u64 lba, MutByteRef dst) noexcept override {
        return m_inner ? m_inner->read_blocks(lba, dst) : Error{ErrorCode::InvalidArgument, 0};
    }
    [[nodiscard]] Error write_blocks(u64 lba, ByteRef src) noexcept override {
        keel::discard(lba);
        keel::discard(src);
        return Error{ErrorCode::PermissionDenied, 0};
    }
    [[nodiscard]] Error flush() noexcept override {
        return Error::ok();
    }

private:
    BlockDevice* m_inner = nullptr;
};

// In-memory BlockDevice useful for host testing, initrd/ramdisk images, and early bring-up.
class RamBlockDevice final : public BlockDevice {
public:
    RamBlockDevice() noexcept = default;

    [[nodiscard]] Error init(MutByteRef storage, u32 block_size = 512u) noexcept;

    [[nodiscard]] u32 block_size() const noexcept override { return m_block_size; }
    [[nodiscard]] u64 block_count() const noexcept override { return m_block_count; }
    [[nodiscard]] bool is_removable() const noexcept override { return true; }

    [[nodiscard]] Error read_blocks(u64 lba, MutByteRef dst) noexcept override;
    [[nodiscard]] Error write_blocks(u64 lba, ByteRef src) noexcept override;
    [[nodiscard]] Error flush() noexcept override { return Error::ok(); }

private:
    MutByteRef m_storage{};
    u32 m_block_size = 0u;
    u64 m_block_count = 0u;
};

} // namespace cmdeck
