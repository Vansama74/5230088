/**
 * @file    pl_sys.h
 * @brief   时钟树、复位原因、唯一 ID、软件复位与跳转原语
 *
 * 契约（改错静默致现场故障）：① pl_sys_init() 必须先于任何依赖 PCLK 的初始化；
 * ② pl_sys_clk_hz() 返回实测配置值，不返回宏常量；③ 复位原因必须在清标志前读取；
 * ④ pl_sys_jump() 关中断、停外设后跳转，不返回。
 * 详见 docs/02_HAL_BSP接口设计.md §1.1、docs/05_Flash分区与Bootloader.md §6.4
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "err_code.h"

typedef struct {
    uint32_t raw;       /**< 复位状态寄存器原值 */
    bool por;           /**< 上电/掉电复位 */
    bool pin;           /**< NRST 引脚复位 */
    bool iwdg;          /**< 独立看门狗复位 */
    bool soft;          /**< 软件复位 */
    bool lowpower;      /**< 低功耗复位 */
} pl_reset_cause_t;

/** @brief 建立 25MHz HSE → 200MHz HCLK；幂等。 */
void pl_sys_init(void);

/** @brief 返回当前 HCLK，Hz。 */
uint32_t pl_sys_clk_hz(void);

/**
 * @brief  返回外设总线时钟。
 * @param  bus  0 = APB1，1 = APB2；其余值返回 0。
 * @return 总线时钟 Hz。
 */
uint32_t pl_sys_pclk_hz(uint8_t bus);

/** @brief 最近一次时钟配置结果；HSE 失败时为 ERR_IO。 */
err_t pl_sys_last_error(void);

/** @brief 读取复位原因，纯读不清标志。 */
pl_reset_cause_t pl_sys_reset_cause(void);

/**
 * @brief  读取 96 位唯一 ID。
 * @param  out  目标缓冲，长度 ≥ 12；小端字节序；调用方所有。
 */
void pl_sys_uid(uint8_t out[12]);

/** @brief 软件复位，不返回。 */
void pl_sys_reset(void);

/**
 * @brief  关中断、停外设后跳转到 entry。
 * @param  entry  目标入口地址，必须落在可执行分区内。
 * @note   骨架阶段为桩，跳转序列待 docs/05 §6.4 落地。
 */
void pl_sys_jump(uint32_t entry);

/** @brief 关闭本工程使能的外设时钟并把 SYSCLK 切回 HSI。 */
void pl_sys_deinit(void);
