/**
 * @file    dev_bootmeta.cpp
 * @brief   BOOTMETA 双份记录读写实现；契约见 dev_bootmeta.hpp
 */

#include "dev_bootmeta.hpp"

#include "record_store.hpp"

#include <stddef.h>
#include <string.h>

#include "crc_utils.h"
#include "flash_map.h"
#include "hal_flash.hpp"

namespace dev
{

namespace
{
constexpr uint32_t k_slot_a = BOOTMETA_BASE;
constexpr uint32_t k_slot_b = BOOTMETA_BASE + BOOTMETA_SLOT_B_OFFSET;

/* packed 记录按字节算 CRC：memcpy 到对齐缓冲，避免 -Waddress-of-packed-member */
alignas(4) uint8_t s_crc_buf[BOOTMETA_REC_SIZE];

uint32_t record_crc(const void *rec, uint32_t bytes)
{
    memcpy(s_crc_buf, rec, bytes);
    return crc32_words_be(reinterpret_cast<const uint32_t *>(s_crc_buf), bytes / 4U);
}

void default_record(dev_bootmeta_t &out)
{
    memset(&out, 0, sizeof(out));
    out.magic = BOOTMETA_MAGIC;
    out.rec_ver = BOOTMETA_REC_VER;
    out.rec_size = BOOTMETA_REC_SIZE;
    out.seq = 1U;
    out.update_sta = BOOT_STATE_IDLE;
    out.flags = 0U;
    out.layout_ver = 1U;
    out.crc32 = record_crc(&out, BOOTMETA_CRC_BYTES);
}
} // namespace

BootMeta &BootMeta::instance()
{
    static BootMeta s_inst;

    return s_inst;
}

bool BootMeta::valid(const dev_bootmeta_t &rec)
{
    /* 来自 Flash 的 rec_size 必须先上界校验再参与 CRC/memcpy 长度计算
       （撕写致 rec_size=0xFFFF 时按 64KB 越界拷贝——docs/②架构契约/③Flash分区与Bootloader.md
       §5.1 有效判定：rec_size ∈ [160, sizeof(dev_bootmeta_t)]） */
    if ((rec.magic != BOOTMETA_MAGIC) || (rec.rec_ver > BOOTMETA_REC_VER) || (rec.rec_size < BOOTMETA_REC_SIZE) ||
        (rec.rec_size > static_cast<std::uint16_t>(sizeof(dev_bootmeta_t))))
    {
        return false;
    }
    return record_crc(&rec, rec.rec_size - 4U) == rec.crc32;
}

bool BootMeta::any_valid() const
{
    dev_bootmeta_t a = {};
    dev_bootmeta_t b = {};

    return ((hal::Flash::read(k_slot_a, &a, sizeof(a)) == ERR_OK) && valid(a)) ||
           ((hal::Flash::read(k_slot_b, &b, sizeof(b)) == ERR_OK) && valid(b));
}

err_t BootMeta::read(dev_bootmeta_t &out) const
{
    if (this->RecordStore<BootMeta, dev_bootmeta_t, BOOTMETA_BASE, BOOTMETA_BASE + BOOTMETA_SLOT_B_OFFSET>::load(out) ==
        ERR_OK)
    {
        return ERR_OK;
    }
    default_record(out);

    return ERR_OK; /* 双份无效：填默认记录（契约④） */
}

err_t BootMeta::write(const dev_bootmeta_t &rec)
{
    return save(rec);
}

std::uint32_t BootMeta::compute_crc(const dev_bootmeta_t &rec)
{
    return record_crc(&rec, rec.rec_size - 4U);
}

bool BootMeta::read_valid(std::uint32_t addr)
{
    dev_bootmeta_t r = {};

    return (hal::Flash::read(addr, &r, sizeof(r)) == ERR_OK) && valid(r);
}

void BootMeta::read_raw(std::uint32_t addr, dev_bootmeta_t &out)
{
    (void)hal::Flash::read(addr, &out, sizeof(out));
}

err_t BootMeta::erase(std::uint32_t addr)
{
    return hal::Flash::erase_sector(addr);
}

err_t BootMeta::write_raw(std::uint32_t addr, const dev_bootmeta_t &rec)
{
    alignas(4) uint8_t buf[BOOTMETA_REC_SIZE] = {};

    memcpy(buf, &rec, BOOTMETA_REC_SIZE);

    return hal::Flash::write(addr, buf, BOOTMETA_REC_SIZE);
}

bool BootMeta::is_active_b()
{
    dev_bootmeta_t a = {};
    dev_bootmeta_t b = {};

    read_raw(k_slot_a, a);
    read_raw(k_slot_b, b);
    const bool a_ok = valid(a);
    const bool b_ok = valid(b);

    return b_ok && (!a_ok || (static_cast<int32_t>(b.seq - a.seq) > 0));
}

} // namespace dev
