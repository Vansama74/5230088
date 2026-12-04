/**
 * @file    crc_utils.cpp
 * @brief   CRC32-MPEG2 的 word MSB-first 口径（C++ 实现，C 链接边界）；契约见 crc_utils.h
 *
 * 详见 docs/②架构契约/②接口契约.md §10.2
 */

#include "crc_utils.h"

#include <stddef.h>

#include "hal_assert.hpp"

#define CRC32_POLY      (0x04C11DB7U)
#define CRC32_INIT      (0xFFFFFFFFU)
#define CRC32_BITS      (8U)
#define CRC32_WORD_BITS (32U)
#define CRC32_MSB       (0x80000000U)

static uint32_t crc32_byte(uint32_t crc, uint8_t byte)
{
    uint32_t i = 0U;

    crc ^= (uint32_t)byte << 24;
    for (i = 0U; i < CRC32_BITS; i++) {
        if ((crc & CRC32_MSB) != 0U) {
            crc = (crc << 1) ^ CRC32_POLY;
        }
        else {
            crc = crc << 1;
        }
    }

    return crc;
}

uint32_t crc32_words_be(const uint32_t *words, uint32_t count)
{
    uint32_t crc = CRC32_INIT;
    uint32_t i = 0U;
    uint32_t shift = 0U;

    PL_ASSERT((words != NULL) || (count == 0U));
    if ((words == NULL) || (count == 0U)) {
        return crc;
    }

    for (i = 0U; i < count; i++) {
        for (shift = 0U; shift < CRC32_WORD_BITS; shift += CRC32_BITS) {
            crc = crc32_byte(crc, (uint8_t)(words[i] >> (CRC32_WORD_BITS - CRC32_BITS - shift)));
        }
    }

    return crc;
}

/* CRC 固定测试向量（docs/②架构契约/②接口契约.md §2.2、§10.2）；任一不符说明 CRC 实现被破坏。
   word 口径三向量走公共 API；"123456789" 字节流口径按契约③只在内部逐字节
   验证，不对外恢复 crc32_bytes。 */
err_t crc_utils_selftest(void)
{
    static const uint32_t s_one_word[1] = {0x12345678U};
    static const uint32_t s_frame_words[4] = {0x5A5A5A5AU, 0x00000000U, 0x00004B06U, 0x00000000U};
    static const uint8_t s_digits[9] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    uint32_t crc = CRC32_INIT;
    uint32_t i = 0U;

    if (crc32_words_be(s_one_word, 1U) != 0xDF8A8A2BU) {
        return ERR_VERIFY;
    }
    if (crc32_words_be(s_frame_words, 4U) != 0x7FABA863U) {
        return ERR_VERIFY;
    }
    if (crc32_words_be(NULL, 0U) != CRC32_INIT) {
        return ERR_VERIFY;
    }
    for (i = 0U; i < 9U; i++) {
        crc = crc32_byte(crc, s_digits[i]);
    }
    if (crc != 0x0376E6E7U) {
        return ERR_VERIFY;
    }

    return ERR_OK;
}
