/**
 * @file    pl_crc.h
 * @brief   字节流 CRC32-MPEG2：一次性与流式接口
 *
 * 契约（改错静默致现场故障）：① 算法参数固定，不得按调用点修改；
 * ② 流式接口不可重入，同一时刻只允许一个 CRC 流；
 * ③ 帧/镜像/记录 CRC 必须用 Kernel 的 crc32_words_be()，不得用本模块；
 * ④ 固定向量 "123456789" → 0x0376E6E7。
 * 详见 docs/02_HAL_BSP接口设计.md §2.2
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>

/** @brief 注册 hw_pl initcall；软件实现无硬件配置，仅占位。 */
void pl_crc_init(void);

/** @brief 一次性计算字节流 CRC32；data=NULL 且 len=0 返回初值。 */
uint32_t pl_crc32(const void *data, uint32_t len);

/** @brief 开始一个新 CRC 流（重置为初值）。 */
void pl_crc32_begin(void);

/** @brief 向当前流喂入字节。 */
void pl_crc32_feed(const void *data, uint32_t len);

/** @brief 结束当前流并返回结果。 */
uint32_t pl_crc32_end(void);

#ifdef __cplusplus
}
#endif
