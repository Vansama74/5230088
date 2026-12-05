/**
 * @file    system_ch32v407.c
 * @brief   芯片级最小初始化；契约见 core_clk.h
 *
 * 复位后 SYSCLK 为 HSI 20MHz，本文件不建立 PLL；时钟树由 Platform 的 hal::ClockTree::init()
 * 按 docs/②架构契约/②接口契约.md §1.1 的顺序建立，成功后回写 SystemCoreClock。
 * 详见 docs/②架构契约/②接口契约.md §1.1
 */

#include "core_clk.h"

#include "ch32v4x7.h"

uint32_t SystemCoreClock = CORE_HSI_HZ;

void SystemInit(void)
{
    SystemCoreClock = CORE_HSI_HZ;
}
