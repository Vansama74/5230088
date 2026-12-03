/**
 * @file    dev_dipswitch.h
 * @brief   4 位拨码 SW1 原始 mode 只读（位 1=bit3，ON=1）
 *
 * 契约（改错静默致现场故障）：① 只读，不提供任何写/设置接口；② 位序固定：
 * 位 1(SWITCH1/PE5)=bit3 … 位 4(SWITCH4/PE2)=bit0，ON=1；③ 每次直读引脚、
 * 不去抖；④ 不定义 mode 业务含义，由消费方设备封装。
 * 详见 docs/02_HAL_BSP接口设计.md §3.3、docs/00_主控板硬件详情.md §8
 */

#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief 原始 mode 取值域：0..15（4 位，逐位独立） */
#define DEV_DIPSWITCH_MODE_MAX (15U)

/**
 * @brief  四位拨码 GPIO 初始化为上拉输入。
 * @note   注册于 .hw_initcall.2（hw_dev 段，docs/02 §1.0），RTOS 前执行。
 */
void dev_dipswitch_init(void);

/**
 * @brief  读当前拨码的原始 mode。
 * @return 0..15：bit3=位 1(SWITCH1) … bit0=位 4(SWITCH4)，拨到 ON 读 1。
 * @note   只读；每次调用直读 GPIO 输入寄存器，不去抖、不缓存。
 */
uint8_t dev_dipswitch_get_mode(void);

#ifdef __cplusplus
}
#endif
