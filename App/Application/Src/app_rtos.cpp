/**
 * @file    app_rtos.cpp
 * @brief   App RTOS 胶水实现；职责与契约见 app_rtos.h
 *
 * 要点：
 *  - FreeRTOS 静态内存纪律（docs/01 §8、评审意见）：idle/timer 任务的 TCB/栈
 *    由本文件以 .bss 静态数组提供（vApplicationGetIdleTaskMemory /
 *    vApplicationGetTimerTaskMemory）；应用任务 TCB/栈在 app_main.c 同样静态。
 *  - pl_delay_ms 让出委托：pl_tick 不依赖 FreeRTOS（boot/recovery 共用其源码），
 *    让出语义由本文件实现——调度器运行后 vTaskDelay，否则 TIM6 忙等兜底。
 *  - SysTick 节拍联动（评审阻塞项①）：HSE 失效硬件兜底会把 HCLK 从 200MHz
 *    降到 180/20MHz，若不动 SysTick->CMP，tick 周期变 1.11/10ms，vTaskDelay
 *    与各任务节奏被拉长（极端时喂狗间隔拉长导致复位循环）。本文件注册
 *    pl_sys 时钟变化回调，每次频率变化后重算 CMP=HCLK/1000，tick 恒 1kHz。
 */

#include "app_rtos.h"

#include "ch32v4x7.h"
#include "FreeRTOS.h"
#include "initcall.h"
#include "pl_sys.h"
#include "pl_tick.h"
#include "task.h"
#include "timers.h"

/* FreeRTOS 头文件不公开声明此钩子（仅 heap 实现内部 extern），本文件按工程
   -Wmissing-prototypes 规范补前置声明（签名与 heap_4.c 调用点一致） */
extern "C" {
extern "C" void vApplicationMallocFailedHook(void);
extern "C" void vApplicationGetIdleTaskMemory(StaticTask_t **pTaskTCB, StackType_t **pStack,
                                   uint32_t *pStackSize);
extern "C" void vApplicationGetTimerTaskMemory(StaticTask_t **pTaskTCB, StackType_t **pStack,
                                    uint32_t *pStackSize);
extern "C" void vApplicationStackOverflowHook(TaskHandle_t xTask, char *pcTaskName);
}

/* idle 任务静态内存（configMINIMAL_STACK_SIZE=256 字） */
static StaticTask_t s_idle_tcb;
static StackType_t s_idle_stack[configMINIMAL_STACK_SIZE];

/* timer 任务静态内存（configTIMER_TASK_STACK_DEPTH 字） */
static StaticTask_t s_timer_tcb;
static StackType_t s_timer_stack[configTIMER_TASK_STACK_DEPTH];

/* ------------------------------------------------------------------------- */
/* 延时委托：调度器运行后让出，否则忙等（pl_tick 契约④：延时只在中断开启的
   上下文使用；本委托假定任务上下文，ISR 调用属既有契约违规） */
static void app_rtos_delay_ms(uint32_t ms)
{
    uint32_t start = 0U;

    if (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING) {
        vTaskDelay(pdMS_TO_TICKS(ms));
        return;
    }

    start = pl_tick_ms();
    while ((int32_t)(pl_tick_ms() - start) < (int32_t)ms) {
    }
}

void app_rtos_setup(void)
{
    pl_tick_set_delay_delegate(app_rtos_delay_ms);
}

/* ------------------------------------------------------------------------- */
/* SysTick 节拍重配：每次 HCLK 实际变化（200↔180↔20MHz）后重算 CMP，保持
   RTOS tick 恒 1kHz。WCH port 的 SysTick 为 32 位递增 CNT/CMP（core_riscv.h），
   CTLR=0xF 含 STRE（到点清零重数），tick 周期 = CMP/HCLK。
   竞态分析（本回调在 pl_sys_clk_service() 任务上下文同步执行，SysTick_IRQ
   可在任意点抢占任务）：
   ① 停表（STE=0）→ 清 CNT → 写 CMP → 恢复 CTLR=0xF。停表窗口内到达的
      比较事件只置 SR 标志，不产生新计数中断；恢复后 SysTick_Handler 若见到
      已置的标志，会清标志并多计 1 个 tick——表现为一次性的相位抖动（±1ms），
      tick 速率不受影响，vTaskDelay 相对语义无累计漂移；
   ② 回调全程不关中断：SysTick_Handler 抢占本回调是安全的——它经 GET_INT_SP
      切到中断栈（mscratch），与本任务栈解耦；本回调也不会被自身重入
      （pl_sys 单线程串行调用）；
   ③ CMP 写入为 32 位单字存储，处理器与其自身上下文无撕裂读问题。 */
static void app_rtos_sys_clk_changed(uint32_t old_hz, uint32_t new_hz)
{
    (void)old_hz;

    if (new_hz < 1000U) {
        return;                     /* 防御：非法频率保持现状，不写坏节拍 */
    }

    SysTick->CTLR = 0U;
    SysTick->CNT = 0U;
    SysTick->CMP = new_hz / 1000U;
    SysTick->CTLR = 0xFU;           /* 恢复 port 原配置：STE|STIE|STCLK|STRE */
}

void app_rtos_sys_clk_cb_register(void)
{
    (void)pl_sys_clk_change_register(app_rtos_sys_clk_changed);
}

/* sw 段注册：init_task 的 sw initcall 内执行（调度器已运行、compat 任务创建
   之前——此后 pl_sys_clk_service 的时钟变化不会漏通知） */
sw_app_initcall(app_rtos_sys_clk_cb_register);

/* ------------------------------------------------------------------------- */
/* FreeRTOS 静态内存钩子（configSUPPORT_STATIC_ALLOCATION=1 必须提供） */
void vApplicationGetIdleTaskMemory(StaticTask_t **ppxIdleTaskTCBBuffer,
                                   StackType_t **ppxIdleTaskStackBuffer,
                                   uint32_t *pulIdleTaskStackSize)
{
    *ppxIdleTaskTCBBuffer = &s_idle_tcb;
    *ppxIdleTaskStackBuffer = s_idle_stack;
    *pulIdleTaskStackSize = configMINIMAL_STACK_SIZE;
}

void vApplicationGetTimerTaskMemory(StaticTask_t **ppxTimerTaskTCBBuffer,
                                    StackType_t **ppxTimerTaskStackBuffer,
                                    uint32_t *pulTimerTaskStackSize)
{
    *ppxTimerTaskTCBBuffer = &s_timer_tcb;
    *ppxTimerTaskStackBuffer = s_timer_stack;
    *pulTimerTaskStackSize = configTIMER_TASK_STACK_DEPTH;
}

/* 溢出/分配失败：关中断死循环保留现场，IWDG 到期复位（与 3833024 同款处置） */
void vApplicationStackOverflowHook(TaskHandle_t xTask, char *pcTaskName)
{
    (void)xTask;
    (void)pcTaskName;
    taskDISABLE_INTERRUPTS();
    for (;;) {
    }
}

void vApplicationMallocFailedHook(void)
{
    taskDISABLE_INTERRUPTS();
    for (;;) {
    }
}
