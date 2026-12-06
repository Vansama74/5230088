/**
 * @file    crc_utils.h
 * @brief   CRC32-MPEG2：按 32 位 word、MSB-first 喂数（帧/镜像/记录口径）
 *
 * 契约（改错静默致现场故障）：① 多项式 0x04C11DB7、初值 0xFFFFFFFF、不反射；
 * ② 帧/镜像/记录一律用本函数，禁字节流口径；
 * ③ 只接受 4 字节对齐的 word 数组，size 非 4 倍数先补 0xFF；
 * ④ count > 0 且 words=NULL 防御性返回初值（2026-12-06 评审定案，方案 A：
 *   原 PL_ASSERT 口径撤销，消除 Kernel→Platform 依赖；见 ①架构与总规划 §4.17.3）。
 * 详见 docs/②架构契约/②接口契约.md §2.3（hal::Crc）、docs/②架构契约/④远程升级协议.md §7
 */

#pragma once

#include <stdint.h>

#include "err_code.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief  按 32 位 word、每 word bit31:24 → bit7:0 的顺序计算 CRC32。
 * @param  words  待校验 word 数组；count > 0 时必须非 NULL 且 4 字节对齐。
 * @param  count  word 个数，0 返回初值 0xFFFFFFFF。
 * @return CRC 结果，不返回错误码。
 * @note   纯函数、可重入，ISR 可调用；count > 0 且 words 为 NULL 防御性返回初值（契约④）。
 */
uint32_t crc32_words_be(const uint32_t *words, uint32_t count);

/**
 * @brief  固定向量自检（docs/②架构契约/②接口契约.md §2.2、§10.2）：word 口径三向量 + 字节流
 *         口径一向量（内部验证，不对外暴露字节流 API）。任一不符返回
 *         ERR_VERIFY，说明 CRC 实现被破坏。
 * @note   三目标启动时各执行一次（boot/recovery/app）。
 */
err_t crc_utils_selftest(void);

#ifdef __cplusplus
}
#endif
