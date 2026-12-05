/**
 * @file    core_clk.h
 * @brief   芯片级时钟基线：复位后 HSI 20MHz，PLL 与分频由 hal::ClockTree::init 建立
 *
 * 契约（改错静默致现场故障）：① 复位到 hal::ClockTree::init 完成前，PCLK 一律按 HSI 计算；
 * ② SystemCoreClock 只由 Core 与 hal::ClockTree 写入；③ 本层不配置任何外设。
 * 详见 docs/②架构契约/②接口契约.md §1.1、docs/③工程历史/①工程规范与构建.md（附录卷 II） §4
 */

#pragma once

#include <stdint.h>

#define CORE_HSI_HZ    (20000000U)  /**< 内部 RC，复位后 SYSCLK 源 */
#define CORE_HSE_HZ    (25000000U)  /**< X1 无源晶振 */
#define CORE_SYSCLK_HZ (200000000U) /**< HSE×16 → 400MHz SYSPLL → HCLK/2 */

extern uint32_t SystemCoreClock; /**< 当前 HCLK，Hz；由 hal::ClockTree 更新 */

/**
 * @brief  复位后最小系统初始化。
 * @note   仅确定 HSI 基线与 FPU 前提；HSE/PLL 在 hal::ClockTree::init() 中建立。
 */
void SystemInit(void);
