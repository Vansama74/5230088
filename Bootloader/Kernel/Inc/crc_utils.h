/**
 * @file    crc_utils.h
 * @brief   CRC32-MPEG2：word MSB-first（帧/镜像/记录）与字节流两种喂数口径
 *
 * 契约（改错静默致现场故障）：① 多项式 0x04C11DB7、初值 0xFFFFFFFF、
 * 不反射、xorout 0；② 帧/镜像/记录只用 crc32_words_be()；
 * ③ 非 4 字节对齐的字节流只用 crc32_bytes()；④ 两者不得互相替代。
 * 详见 docs/02_HAL_BSP接口设计.md §10.2、docs/06_远程升级协议.md §7
 */

#pragma once

#include <stdint.h>

#include "err_code.h"

/**
 * @brief  按 32 位 word、每 word bit31:24 → bit7:0 的顺序计算 CRC32。
 * @param  words  待校验 word 数组；count > 0 时必须 4 字节对齐非 NULL。
 * @param  count  word 个数，0 返回初值 0xFFFFFFFF。
 * @return CRC 结果，不返回错误码。
 * @note   纯函数、可重入，ISR 可调用。
 */
uint32_t crc32_words_be(const uint32_t *words, uint32_t count);

/**
 * @brief  按内存字节顺序计算 CRC32（与 crc32_words_be 参数相同、喂数顺序不同）。
 * @param  data  待校验缓冲，len > 0 时必须非 NULL。
 * @param  len   字节数，0 返回初值 0xFFFFFFFF。
 * @return CRC 结果，不返回错误码。
 */
uint32_t crc32_bytes(const void *data, uint32_t len);

/**
 * @brief  用固定测试向量自检两种口径。
 * @return ERR_OK = 全部通过；ERR_VERIFY = 任一向量不符。
 * @note   向量取自 docs/02_HAL_BSP接口设计.md §10.2。
 */
err_t crc_utils_selftest(void);
