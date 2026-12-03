/**
 * @file    pl_rtt.h
 * @brief   SEGGER-RTT 兼容控制块：非阻塞上行通道，控制块常驻 .noinit
 *
 * 契约（改错静默致现场故障）：① 控制块布局与主机 RTT 解析逐字节一致；
 * ② 上行环恒留 1 字节空位，满时截断并累计丢弃；③ 复位不清控制块，以 ID 校验防重建；
 * ④ 本模块内部禁止调用 pl_log；⑤ 下行缓冲不实现（num_down 恒 0）。
 * 主机用法：openocd 执行 rtt setup <地址> 48 "SEGGER RTT" 后 rtt start；地址取 map 文件中 _pl_rtt_cb。
 * 详见 docs/02_HAL_BSP接口设计.md §9.3
 */

#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PL_RTT_CB_SIZE (48U)    /**< 控制块字节数：16 ID + 8 计数 + 24 上行描述 */

typedef struct {
    const char *name;           /**< 缓冲名 "Up" */
    char *p_buffer;             /**< 上行数据区 */
    uint32_t size_of_buffer;    /**< 数据区字节数 */
    uint32_t wr_off;            /**< 写指针，仅目标写 */
    volatile uint32_t rd_off;   /**< 读指针，主机写，目标只读 */
    uint32_t flags;             /**< 保留，恒 0 */
} pl_rtt_ring_t;

typedef struct {
    char id[16];                /**< 主机识别串 "SEGGER RTT" */
    uint32_t num_up;            /**< 上行缓冲数，恒 1 */
    uint32_t num_down;          /**< 下行缓冲数，恒 0 */
    pl_rtt_ring_t up[1];        /**< 上行缓冲描述 */
} pl_rtt_cb_t;

/** @brief 初始化控制块与上行缓冲；ID 已有效视为复位保留，不重写计数与数据。幂等。 */
void pl_rtt_init(void);

/**
 * @brief  写入上行通道，主机经 OpenOCD rtt start 读取。
 * @param  buf  待写缓冲，非 NULL。
 * @param  len  字节数，0 返回 0。
 * @return 实际写入字节数；环满截断，丢弃字节计入 pl_rtt_dropped()。
 * @note   非阻塞；ISR 可调用。
 */
uint32_t pl_rtt_write(const void *buf, uint32_t len);

/** @brief 累计因环满丢弃的字节数。 */
uint32_t pl_rtt_dropped(void);

/** @brief 当前上行环空闲字节数。 */
uint32_t pl_rtt_free(void);

#ifdef __cplusplus
}
#endif
