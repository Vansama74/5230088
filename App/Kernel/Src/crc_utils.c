/**
 * @file    crc_utils.c
 * @brief   CRC32-MPEG2 的 word MSB-first 口径；契约见 crc_utils.h
 *
 * 详见 docs/02_HAL_BSP接口设计.md §10.2
 */

#include "crc_utils.h"

#include <stddef.h>

#include "pl_assert.h"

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
