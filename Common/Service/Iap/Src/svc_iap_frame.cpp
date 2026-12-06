/**
 * @file    svc_iap_frame.cpp
 * @brief   svc::Iap 帧层实现：0E 解析器（Parser0e）+ 载荷编解码 + 帧头/传输布局校验
 *
 * 帧格式（docs/②架构契约/④远程升级协议.md §3.1）：head(1w) seq(1w) cmd(1w) len(1w) data(len w) crc(1w)，
 * 小端序上线；CRC32-MPEG2 按 word MSB-first 喂数（crc32_words_be）。
 * 校验：head 魔数、len≤256、字节数=(5+len)×4、CRC 覆盖 word 0..3+len。
 * 详见 docs/②架构契约/②接口契约.md §4.3
 */

#include "svc_iap_frame.hpp"

#include <cstring>

#include "crc_utils.h"

namespace svc::Iap
{

namespace
{

class Parser0e final : public Parser
{
  public:
    ParseResult parse(const std::uint8_t *buf, std::uint32_t nbytes, Frame &out) override
    {
        if ((buf == nullptr) || (nbytes < IAP_FRAME_MIN_BYTES))
        {
            return ParseResult::NeedMore;
        }

        std::uint32_t words[IAP_FRAME_HDR_WORDS] = {};
        std::memcpy(words, buf, sizeof(words));
        if (words[0] != IAP_FRAME_HEAD)
        {
            return ParseResult::Invalid;
        }

        const std::uint32_t len = words[3];
        if (len > IAP_FRAME_MAX_PAYLOAD)
        {
            return ParseResult::Invalid;
        }
        const std::uint32_t expect = (IAP_FRAME_HDR_WORDS + len + IAP_FRAME_CRC_WORDS) * 4U;
        if (nbytes < expect)
        {
            return ParseResult::NeedMore;
        }
        if (nbytes != expect)
        {
            return ParseResult::Invalid;
        }

        /* CRC 覆盖 word 0..3+len（含载荷、不含 CRC 自身） */
        const std::uint32_t crc = crc32_words_be(reinterpret_cast<const std::uint32_t *>(buf),
                                                 IAP_FRAME_HDR_WORDS + len);
        std::uint32_t got = 0U;
        std::memcpy(&got, buf + (IAP_FRAME_HDR_WORDS + len) * 4U, sizeof(got));
        if (crc != got)
        {
            return ParseResult::Invalid;
        }

        out.seq = words[1];
        out.cmd = words[2];
        out.len = static_cast<std::uint16_t>(len);
        if (len != 0U)
        {
            std::memcpy(out.data, buf + IAP_FRAME_HDR_WORDS * 4U, len * 4U);
        }
        return ParseResult::Ok;
    }

    std::uint32_t encode(const Frame &f, std::uint8_t *buf, std::uint32_t cap) override
    {
        if ((buf == nullptr) || (f.len > IAP_FRAME_MAX_PAYLOAD))
        {
            return 0U;
        }
        const std::uint32_t total = (IAP_FRAME_HDR_WORDS + f.len + IAP_FRAME_CRC_WORDS) * 4U;
        if (cap < total)
        {
            return 0U;
        }

        /* 静态工作缓冲（docs/②架构契约/④远程升级协议.md §6.3：禁止 1044B 级临时数组上栈） */
        m_enc[0] = IAP_FRAME_HEAD;
        m_enc[1] = f.seq;
        m_enc[2] = f.cmd;
        m_enc[3] = f.len;
        for (std::uint32_t i = 0U; i < f.len; i++)
        {
            m_enc[IAP_FRAME_HDR_WORDS + i] = f.data[i];
        }
        m_enc[IAP_FRAME_HDR_WORDS + f.len] = crc32_words_be(m_enc, IAP_FRAME_HDR_WORDS + f.len);

        std::memcpy(buf, m_enc, total);
        return total;
    }

  private:
    std::uint32_t m_enc[IAP_FRAME_HDR_WORDS + IAP_FRAME_MAX_PAYLOAD + IAP_FRAME_CRC_WORDS]{};
};

Parser0e s_parser;

} // namespace

Parser &parser_instance()
{
    return s_parser;
}

/* ---- 载荷编解码 ---- */

Version parse_version(const std::uint8_t s[32])
{
    Version v;
    std::uint32_t part[3] = {};
    std::uint32_t part_idx = 0U;
    bool any = false;

    for (std::uint32_t i = 0U; (i < 32U) && (s[i] != 0U); i++)
    {
        const std::uint8_t c = s[i];

        any = true;
        if ((c >= '0') && (c <= '9'))
        {
            part[part_idx] = part[part_idx] * 10U + (std::uint32_t)(c - '0');
            if (part[part_idx] > 999U)
            {
                return v; /* 溢出按非法 */
            }
        }
        else if ((c == '.') && (part_idx < 2U))
        {
            part_idx++;
        }
        else
        {
            return v; /* 前导 +-、空格、多余点号等均非法 */
        }
    }
    if (!any || (part_idx != 2U))
    {
        return v;
    }
    v.maj = part[0];
    v.min = part[1];
    v.pat = part[2];
    v.ok = true;
    return v;
}

int compare_version(const Version &a, const Version &b)
{
    if (a.maj != b.maj)
    {
        return (a.maj > b.maj) ? 1 : -1;
    }
    if (a.min != b.min)
    {
        return (a.min > b.min) ? 1 : -1;
    }
    if (a.pat != b.pat)
    {
        return (a.pat > b.pat) ? 1 : -1;
    }
    return 0;
}

std::uint32_t ip_to_word(const std::uint8_t ip[4])
{
    return ((std::uint32_t)ip[0] << 24) | ((std::uint32_t)ip[1] << 16) | ((std::uint32_t)ip[2] << 8) |
           (std::uint32_t)ip[3];
}

void word_to_ip(std::uint32_t w, std::uint8_t ip[4])
{
    ip[0] = (std::uint8_t)((w >> 24) & 0xFFU);
    ip[1] = (std::uint8_t)((w >> 16) & 0xFFU);
    ip[2] = (std::uint8_t)((w >> 8) & 0xFFU);
    ip[3] = (std::uint8_t)(w & 0xFFU);
}

bool ip_valid(std::uint32_t w)
{
    return (w != 0U) && (w != 0xFFFFFFFFU);
}

bool mask_valid(std::uint32_t w)
{
    const std::uint32_t inv = ~w;

    return ((inv + 1U) & inv) == 0U; /* 连续前缀 */
}

void version_to_words(const std::uint8_t s[32], std::uint32_t out[8])
{
    for (std::uint32_t i = 0U; i < 8U; i++)
    {
        out[i] = ((std::uint32_t)s[i * 4U] << 24) | ((std::uint32_t)s[i * 4U + 1U] << 16) |
                 ((std::uint32_t)s[i * 4U + 2U] << 8) | (std::uint32_t)s[i * 4U + 3U];
    }
}

void words_to_version(const std::uint32_t in[8], std::uint8_t s[32])
{
    for (std::uint32_t i = 0U; i < 8U; i++)
    {
        s[i * 4U] = (std::uint8_t)((in[i] >> 24) & 0xFFU);
        s[i * 4U + 1U] = (std::uint8_t)((in[i] >> 16) & 0xFFU);
        s[i * 4U + 2U] = (std::uint8_t)((in[i] >> 8) & 0xFFU);
        s[i * 4U + 3U] = (std::uint8_t)(in[i] & 0xFFU);
    }
}

bool version_empty(const std::uint8_t s[32])
{
    for (std::uint32_t i = 0U; i < 32U; i++)
    {
        if (s[i] != 0U)
        {
            return false;
        }
    }
    return true;
}

/* ---- 帧头与传输布局校验 ---- */

bool cmd_header_valid(std::uint32_t cmd)
{
    const std::uint32_t n = cmd & 0xFFU;
    const std::uint32_t dir = (cmd >> 16) & 0xFFFFU;

    return (n >= 1U) && (n <= 7U) && ((dir == 0x4BU) || (dir == 0U));
}

bool transfer_layout_ok(std::uint32_t seq, std::uint32_t len, std::uint32_t max_frames, std::uint32_t stg_words)
{
    if ((seq == 0U) || (seq > max_frames) || (len == 0U) || (len > IAP_FRAME_MAX_PAYLOAD))
    {
        return false;
    }
    if (seq < max_frames)
    {
        return len == k_words_per_slot; /* 非末帧必须满槽 */
    }
    return len == stg_words - (max_frames - 1U) * k_words_per_slot; /* 末帧等于剩余 word 数 */
}

} // namespace svc::Iap
