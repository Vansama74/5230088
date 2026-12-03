/**
 * @file    pl_crc.cpp
 * @brief   字节流 CRC32-MPEG2 软件实现；契约见 pl_crc.h
 *
 * 详见 docs/02_HAL_BSP接口设计.md §2.2
 */

#include "pl_crc.h"

#include <stddef.h>

#include "initcall.h"

#define PL_CRC_POLY         (0x04C11DB7U)   /**< MPEG-2 / Ethernet，非反射 */
#define PL_CRC_INIT         (0xFFFFFFFFU)   /**< 初值 */
#define PL_CRC_XOROUT       (0x00000000U)   /**< 结果异或 */
#define PL_CRC_MSB          (0x80000000U)
#define PL_CRC_BITS_PER_BYTE (8U)

static uint32_t s_stream = 0U;  /**< 流式接口当前值；begin/feed/end 不可重入 */

static uint32_t crc32_byte(uint32_t crc, uint8_t byte)
{
    uint32_t i = 0U;

    crc ^= (uint32_t)byte << 24;
    for (i = 0U; i < PL_CRC_BITS_PER_BYTE; i++) {
        if ((crc & PL_CRC_MSB) != 0U) {
            crc = (crc << 1) ^ PL_CRC_POLY;
        }
        else {
            crc = crc << 1;
        }
    }

    return crc;
}

void pl_crc_init(void)
{
    /* 软件 CRC 无硬件初始化；保留 initcall 入口对齐 docs/02 §0.5 注册表 */
}

uint32_t pl_crc32(const void *data, uint32_t len)
{
    const uint8_t *bytes = (const uint8_t *)data;
    uint32_t crc = PL_CRC_INIT;
    uint32_t i = 0U;

    if ((bytes == NULL) || (len == 0U)) {
        return crc;
    }

    for (i = 0U; i < len; i++) {
        crc = crc32_byte(crc, bytes[i]);
    }

    return crc ^ PL_CRC_XOROUT;
}

void pl_crc32_begin(void)
{
    s_stream = PL_CRC_INIT;
}

void pl_crc32_feed(const void *data, uint32_t len)
{
    const uint8_t *bytes = (const uint8_t *)data;
    uint32_t i = 0U;

    for (i = 0U; i < len; i++) {
        s_stream = crc32_byte(s_stream, bytes[i]);
    }
}

uint32_t pl_crc32_end(void)
{
    return s_stream ^ PL_CRC_XOROUT;
}

hw_pl_initcall(pl_crc_init);
