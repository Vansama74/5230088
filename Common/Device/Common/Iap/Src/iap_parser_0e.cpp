/**
 * @file    iap_parser_0e.cpp
 * @brief   0E 远程升级协议（第一版）解析器实现；接口见 iap_parser.hpp
 *
 * 帧格式（docs/②架构契约/④远程升级协议.md §3.1）：head(1w) seq(1w) cmd(1w) len(1w) data(len w) crc(1w)，
 * 小端序上线；CRC32-MPEG2 按 word MSB-first 喂数（crc32_words_be）。
 * 校验：head 魔数、len≤256、字节数=(5+len)×4、CRC 覆盖 word 0..3+len。
 */

#include "iap_parser.hpp"

#include <cstring>

#include "crc_utils.h"

namespace iap {

namespace {

class Parser0e final : public Parser {
public:
    ParseResult parse(const std::uint8_t *buf, std::uint32_t nbytes, Frame &out) override
    {
        if ((buf == nullptr) || (nbytes < IAP_FRAME_MIN_BYTES)) {
            return ParseResult::NeedMore;
        }

        std::uint32_t words[IAP_FRAME_HDR_WORDS] = {};
        std::memcpy(words, buf, sizeof(words));
        if (words[0] != IAP_FRAME_HEAD) {
            return ParseResult::Invalid;
        }

        const std::uint32_t len = words[3];
        if (len > IAP_FRAME_MAX_PAYLOAD) {
            return ParseResult::Invalid;
        }
        const std::uint32_t expect = (IAP_FRAME_HDR_WORDS + len + IAP_FRAME_CRC_WORDS) * 4U;
        if (nbytes < expect) {
            return ParseResult::NeedMore;
        }
        if (nbytes != expect) {
            return ParseResult::Invalid;
        }

        /* CRC 覆盖 word 0..3+len（含载荷、不含 CRC 自身） */
        const std::uint32_t crc = crc32_words_be(
            reinterpret_cast<const std::uint32_t *>(buf), IAP_FRAME_HDR_WORDS + len);
        std::uint32_t got = 0U;
        std::memcpy(&got, buf + (IAP_FRAME_HDR_WORDS + len) * 4U, sizeof(got));
        if (crc != got) {
            return ParseResult::Invalid;
        }

        out.seq = words[1];
        out.cmd = words[2];
        out.len = static_cast<std::uint16_t>(len);
        if (len != 0U) {
            std::memcpy(out.data, buf + IAP_FRAME_HDR_WORDS * 4U, len * 4U);
        }
        return ParseResult::Ok;
    }

    std::uint32_t encode(const Frame &f, std::uint8_t *buf, std::uint32_t cap) override
    {
        if ((buf == nullptr) || (f.len > IAP_FRAME_MAX_PAYLOAD)) {
            return 0U;
        }
        const std::uint32_t total = (IAP_FRAME_HDR_WORDS + f.len + IAP_FRAME_CRC_WORDS) * 4U;
        if (cap < total) {
            return 0U;
        }

        /* 静态工作缓冲（docs/②架构契约/④远程升级协议.md §6.3：禁止 1044B 级临时数组上栈） */
        m_enc[0] = IAP_FRAME_HEAD;
        m_enc[1] = f.seq;
        m_enc[2] = f.cmd;
        m_enc[3] = f.len;
        for (std::uint32_t i = 0U; i < f.len; i++) {
            m_enc[IAP_FRAME_HDR_WORDS + i] = f.data[i];
        }
        m_enc[IAP_FRAME_HDR_WORDS + f.len] =
            crc32_words_be(m_enc, IAP_FRAME_HDR_WORDS + f.len);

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

} // namespace iap
