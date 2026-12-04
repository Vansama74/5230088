/**
 * @file    dev_param.cpp
 * @brief   PARAM 双份记录读写实现；契约见 dev_param.hpp
 */

#include "dev_param.hpp"

#include <stddef.h>
#include <string.h>

#include "board_config.h"
#include "crc_utils.h"
#include "flash_map.h"
#include "hal_flash.hpp"

namespace dev {

namespace {
constexpr uint32_t k_slot_a = PARAM_BASE;

/* packed 记录按字节算 CRC：memcpy 到对齐缓冲，避免 -Waddress-of-packed-member */
alignas(4) uint8_t s_crc_buf[PARAM_REC_SIZE];

uint32_t record_crc(const void *rec, uint32_t bytes)
{
    memcpy(s_crc_buf, rec, bytes);
    return crc32_words_be(reinterpret_cast<const uint32_t *>(s_crc_buf), bytes / 4U);
}
constexpr uint32_t k_slot_b = PARAM_BASE + PARAM_SLOT_B_OFFSET;

void defaults(dev_param_t &out)
{
    memset(&out, 0, sizeof(out));
    out.magic = PARAM_MAGIC;
    out.seq = 1U;
    out.ip[0] = BOARD_ETH_IP_ADDR0;
    out.ip[1] = BOARD_ETH_IP_ADDR1;
    out.ip[2] = BOARD_ETH_IP_ADDR2;
    out.ip[3] = BOARD_ETH_IP_ADDR3;
    out.mask[0] = BOARD_ETH_MASK0;
    out.mask[1] = BOARD_ETH_MASK1;
    out.mask[2] = BOARD_ETH_MASK2;
    out.mask[3] = BOARD_ETH_MASK3;
    out.gw[0] = BOARD_ETH_GW0;
    out.gw[1] = BOARD_ETH_GW1;
    out.gw[2] = BOARD_ETH_GW2;
    out.gw[3] = BOARD_ETH_GW3;
    out.tcp_port = 9528U;
    out.udp_port = 10011U;
    out.baud[0] = 9600U;
    out.baud[1] = 9600U;
    out.baud[2] = 9600U;
    out.crc32 = record_crc(&out, PARAM_CRC_BYTES);
}
} // namespace

Param &Param::instance()
{
    static Param s_inst;

    return s_inst;
}

bool Param::valid(const dev_param_t &rec)
{
    if (rec.magic != PARAM_MAGIC) {
        return false;
    }
    return record_crc(&rec, PARAM_CRC_BYTES) == rec.crc32;
}

bool Param::any_valid() const
{
    dev_param_t a = {};
    dev_param_t b = {};

    return ((hal::Flash::read(k_slot_a, &a, sizeof(a)) == ERR_OK) && valid(a)) ||
           ((hal::Flash::read(k_slot_b, &b, sizeof(b)) == ERR_OK) && valid(b));
}

err_t Param::load(dev_param_t &out) const
{
    dev_param_t a = {};
    dev_param_t b = {};
    const bool a_ok = (hal::Flash::read(k_slot_a, &a, sizeof(a)) == ERR_OK) && valid(a);
    const bool b_ok = (hal::Flash::read(k_slot_b, &b, sizeof(b)) == ERR_OK) && valid(b);

    if (!a_ok && !b_ok) {
        defaults(out);
        return ERR_OK;
    }

    const bool take_b = b_ok && (!a_ok || (static_cast<int32_t>(b.seq - a.seq) > 0));
    out = take_b ? b : a;
    return ERR_OK;
}

err_t Param::save(const dev_param_t &rec)
{
    dev_param_t a = {};
    dev_param_t b = {};
    const bool a_ok = (hal::Flash::read(k_slot_a, &a, sizeof(a)) == ERR_OK) && valid(a);
    const bool b_ok = (hal::Flash::read(k_slot_b, &b, sizeof(b)) == ERR_OK) && valid(b);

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

    dev_param_t nxt = rec;
    nxt.magic = PARAM_MAGIC;
    if ((nxt.seq + 1U) != 0U) {
        nxt.seq = nxt.seq + 1U;
    }
    nxt.crc32 = record_crc(&nxt, PARAM_CRC_BYTES);

    err_t err = hal::Flash::erase(target, PARAM_SLOT_B_OFFSET);
    if (err != ERR_OK) {
        return err;
    }
    err = hal::Flash::write(target, &nxt, sizeof(nxt));
    if (err != ERR_OK) {
        return err;
    }

    dev_param_t back = {};
    err = hal::Flash::read(target, &back, sizeof(back));
    if ((err != ERR_OK) || !valid(back)) {
        return ERR_VERIFY;
    }
    return ERR_OK;
}

} // namespace dev
