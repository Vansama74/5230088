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
    if (this->RecordStore<Param, dev_param_t, PARAM_BASE, PARAM_BASE + PARAM_SLOT_B_OFFSET>::load(out) == ERR_OK) {
        return ERR_OK;
    }
    defaults(out); /* 双份无效：出厂默认（契约③，不写 Flash） */

    return ERR_OK;
}

err_t Param::save(const dev_param_t &rec)
{
    return this->RecordStore<Param, dev_param_t, PARAM_BASE, PARAM_BASE + PARAM_SLOT_B_OFFSET>::save(rec);
}

std::uint32_t Param::compute_crc(const dev_param_t &rec)
{
    return record_crc(&rec, PARAM_CRC_BYTES);
}

bool Param::read_valid(std::uint32_t addr)
{
    dev_param_t r = {};

    return (hal::Flash::read(addr, &r, sizeof(r)) == ERR_OK) && valid(r);
}

void Param::read_raw(std::uint32_t addr, dev_param_t &out)
{
    (void)hal::Flash::read(addr, &out, sizeof(out));
}

err_t Param::erase(std::uint32_t addr)
{
    return hal::Flash::erase_sector(addr);
}

err_t Param::write_raw(std::uint32_t addr, const dev_param_t &rec)
{
    alignas(4) uint8_t buf[PARAM_REC_SIZE] = {};

    memcpy(buf, &rec, PARAM_REC_SIZE);

    return hal::Flash::write(addr, buf, PARAM_REC_SIZE);
}

bool Param::is_active_b()
{
    dev_param_t a = {};
    dev_param_t b = {};

    read_raw(PARAM_BASE, a);
    read_raw(PARAM_BASE + PARAM_SLOT_B_OFFSET, b);
    const bool a_ok = valid(a);
    const bool b_ok = valid(b);

    return b_ok && (!a_ok || (static_cast<int32_t>(b.seq - a.seq) > 0));
}


} // namespace dev
