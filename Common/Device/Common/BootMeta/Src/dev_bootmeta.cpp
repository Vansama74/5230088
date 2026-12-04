/**
 * @file    dev_bootmeta.cpp
 * @brief   BOOTMETA 双份记录读写实现；契约见 dev_bootmeta.hpp
 */

#include "dev_bootmeta.hpp"

#include <stddef.h>
#include <string.h>

#include "crc_utils.h"
#include "flash_map.h"
#include "hal_flash.hpp"

namespace dev {

namespace {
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
    if ((rec.magic != BOOTMETA_MAGIC) || (rec.rec_ver > BOOTMETA_REC_VER) ||
        (rec.rec_size < BOOTMETA_REC_SIZE)) {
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
    dev_bootmeta_t a = {};
    dev_bootmeta_t b = {};
    const bool a_ok = (hal::Flash::read(k_slot_a, &a, sizeof(a)) == ERR_OK) && valid(a);
    const bool b_ok = (hal::Flash::read(k_slot_b, &b, sizeof(b)) == ERR_OK) && valid(b);

    if (!a_ok && !b_ok) {
        default_record(out);
        return ERR_OK;
    }

    /* seq 按有符号差值比较，处理 32 位回绕；相等取地址较低者（A） */
    const bool take_b = b_ok && (!a_ok || (static_cast<int32_t>(b.seq - a.seq) > 0));
    out = take_b ? b : a;
    return ERR_OK;
}

err_t BootMeta::write(const dev_bootmeta_t &rec)
{
    dev_bootmeta_t a = {};
    dev_bootmeta_t b = {};
    const bool a_ok = (hal::Flash::read(k_slot_a, &a, sizeof(a)) == ERR_OK) && valid(a);
    const bool b_ok = (hal::Flash::read(k_slot_b, &b, sizeof(b)) == ERR_OK) && valid(b);

    /* 目标 = 非活动副本；双份均无效 → 写 A */
    const bool active_is_b = b_ok && (!a_ok || (static_cast<int32_t>(b.seq - a.seq) > 0));
    /* 目标 = 非活动副本：A 有效/B 无效写 B，B 有效/A 无效写 A，双有效写较旧者，
       双无效写 A；绝不擦活动副本（docs/②架构契约/③Flash分区与Bootloader.md §5.1）。 */
    uint32_t target = k_slot_a;
    if (a_ok && !b_ok) {
        target = k_slot_b;
    }
    else if (a_ok && b_ok) {
        target = active_is_b ? k_slot_a : k_slot_b;
    }

    dev_bootmeta_t nxt = rec;
    nxt.magic = BOOTMETA_MAGIC;
    nxt.rec_ver = BOOTMETA_REC_VER;
    nxt.rec_size = BOOTMETA_REC_SIZE;
    if ((nxt.seq + 1U) != 0U) {
        nxt.seq = nxt.seq + 1U;
    }
    nxt.crc32 = record_crc(&nxt, BOOTMETA_CRC_BYTES);

    err_t err = hal::Flash::erase(target, BOOTMETA_SLOT_B_OFFSET);
    if (err != ERR_OK) {
        return err;
    }
    err = hal::Flash::write(target, &nxt, sizeof(nxt));
    if (err != ERR_OK) {
        return err;
    }

    /* 回读校验：新副本 CRC 通过才算提交 */
    dev_bootmeta_t back = {};
    err = hal::Flash::read(target, &back, sizeof(back));
    if ((err != ERR_OK) || !valid(back)) {
        return ERR_VERIFY;
    }
    return ERR_OK;
}

} // namespace dev
