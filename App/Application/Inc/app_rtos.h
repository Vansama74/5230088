/**
 * @file    app_rtos.h
 * @brief   App RTOS 胶水：FreeRTOS 静态内存钩子、延时委托、SysTick 节拍联动
 *
 * 职责（docs/01 §8 骨架阶段）：Application 层与 FreeRTOS/CMSIS-RTOS V2 的
 * 接线点——idle/timer 任务静态内存、pl_delay_ms 让出委托、pl_sys 时钟变化
 * → SysTick CMP 重算（RTOS tick 恒 1kHz，评审阻塞项①）。
 * boot/recovery 保持裸机，不含本文件。
 */

#pragma once

#include <stdint.h>

/**
 * @brief  注册 pl_delay_ms 的让出式延时委托；须在 init_task 中、首次调用
 *         pl_delay_ms 的路径（dev_eth_start 的 PHY 自协商等待）之前调用。
 * @note   调度器未运行时委托自动退回 TIM6 忙等，启动路径安全。
 */
void app_rtos_setup(void);

/**
 * @brief  注册 pl_sys 时钟变化回调（SysTick CMP 重算，RTOS tick 恒 1kHz）。
 * @note   以 sw_app_initcall 注册，在 init_task 的 sw 段 initcall 内执行；
 *         回调上下文与竞态分析见 app_rtos.c。
 */
void app_rtos_sys_clk_cb_register(void);
