/**
 * @file    FreeRTOSConfig.h
 * @brief   App 工程 FreeRTOS V10.4.6 配置（WCH CH32V407 RISC-V 移植改版）
 *
 * 来源与决策：内核与 port 取自 WCH CH32V407 EVT FreeRTOS 例程
 * （EVT/EXAM/CPU/OS/FreeRTOS/FreeRTOS_Core，V10.4.6、官方 RISC-V 移植改版：
 * 无 mtime、SysTick 节拍、SW_IRQn 上下文切换），CMSIS-RTOS V2 包装参考 3833024。
 * 关键项依据（docs/01 §8、docs/02 §12）：
 *  - configCPU_CLOCK_HZ 用 SystemCoreClock 变量：pl_sys 在时钟自适应/恢复时
 *    同步更新它；SysTick CMP 由时钟变化回调重算（见 app_rtos.c），tick 恒 1kHz；
 *  - configMAX_PRIORITIES=56 与 configUSE_PORT_OPTIMISED_TASK_SELECTION=0：
 *    CMSIS-RTOS2 包装（freertos_os2.h）硬性要求，RISC-V port 位图选优只支持
 *    ≤32 优先级，56 时必须关掉；
 *  - 静态分配纪律：configSUPPORT_STATIC_ALLOCATION=1，任务 TCB/栈全部由应用
 *    以 .bss 静态数组提供（osThreadNew attr.cb_mem/stack_mem，idle/timer 由
 *    vApplicationGetIdleTaskMemory/vApplicationGetTimerTaskMemory）；heap_4
 *    仅作动态 API 兜底，configTOTAL_HEAP_SIZE 预算 8KB；
 *  - USE_CUSTOM_SYSTICK_HANDLER_IMPLEMENTATION=1：SysTick_Handler 强符号由
 *    WCH port.c 提供（带 WCH-Interrupt-fast 属性与 mscratch 切换），CMSIS 包装
 *    不再定义（ARM 版实现引用 xPortSysTickHandler，RISC-V 移植无此函数）。
 *
 * 本文件与上游 FreeRTOS 源码同目录编译（ThirdParty/FreeRTOS/** 按工程规范以
 * -w 编译，docs/03 §11），但其内容被工程自研代码包含时仍走 -Wall/-Werror。
 * 详见 docs/04_构建与环境.md §5.3
 */

#ifndef FREERTOS_CONFIG_H
#define FREERTOS_CONFIG_H

#include <stdint.h>

/* 设备头：portmacro.h 的 portYIELD() 需要 Software_IRQn（ch32v4x7.h IRQ 枚举），
   SysTick/NVIC 定义来自 core_riscv.h（等价 EVT 例程 FreeRTOSConfig.h 的
   #include "debug.h" 所引入的头链） */
#include "ch32v4x7.h"

/* pl_sys 维护的实际 HCLK（core_clk.h），时钟变化时同步更新 */
extern uint32_t SystemCoreClock;

/* CMSIS-RTOS2 包装需要设备头（freertos_os2.h 的 #include CMSIS_device_header） */
#define CMSIS_device_header "ch32v4x7.h"

/* CH32V407 无 mtime/mtimecmp（QingKe V4C），WCH port 用 SysTick 提供节拍 */
#define configMTIME_BASE_ADDRESS         (0)
#define configMTIMECMP_BASE_ADDRESS      (0)

#define configUSE_PREEMPTION             1
#define configUSE_IDLE_HOOK              0
#define configUSE_TICK_HOOK              1 /* QP QTimeEvt 的 1ms tick 源（docs/09 §3.5） */
#define configCPU_CLOCK_HZ               (SystemCoreClock)
#define configTICK_RATE_HZ               ((TickType_t)1000)
#define configMAX_PRIORITIES             (56) /* CMSIS-RTOS2 硬性要求（56 档） */
#define configMINIMAL_STACK_SIZE         ((uint16_t)256) /* 字；EVT 例程同值 */
#define configTOTAL_HEAP_SIZE            ((size_t)(8 * 1024)) /* heap_4 兜底预算 */
#define configMAX_TASK_NAME_LEN          (16)
#define configUSE_TRACE_FACILITY         0 /* osThreadEnumerate 已裁掉 */
#define configUSE_16_BIT_TICKS           0
#define configIDLE_SHOULD_YIELD          1
#define configUSE_MUTEXES                1
#define configUSE_COUNTING_SEMAPHORES    1
#define configQUEUE_REGISTRY_SIZE        8
#define configUSE_RECURSIVE_MUTEXES      1
#define configUSE_MALLOC_FAILED_HOOK     1
#define configUSE_APPLICATION_TASK_TAG   0
/* 56 优先级超过位图选优上限（32），必须用通用链表选优（portmacro.h 校验） */
#define configUSE_PORT_OPTIMISED_TASK_SELECTION 0
#define configSUPPORT_STATIC_ALLOCATION  1
#define configSUPPORT_DYNAMIC_ALLOCATION 0
#define configUSE_TASK_NOTIFICATIONS     1
#define configCHECK_FOR_STACK_OVERFLOW   2
#define configRECORD_STACK_HIGH_ADDRESS  1

/* Co-routine 不启用 */
#define configUSE_CO_ROUTINES            0
#define configMAX_CO_ROUTINE_PRIORITIES  (2)

/* 软件定时器：CMSIS osTimer API 需要；timer 任务静态内存由应用提供 */
#define configUSE_TIMERS                 1
#define configTIMER_TASK_PRIORITY        (configMAX_PRIORITIES - 1)
#define configTIMER_QUEUE_LENGTH         8
#define configTIMER_TASK_STACK_DEPTH     (configMINIMAL_STACK_SIZE)

/* CMSIS-RTOS2 包装功能裁剪开关（freertos_os2.h 消费）：
   枚举接口需要 TRACE_FACILITY 与动态内存，骨架阶段裁掉；
   其余保持完整以覆盖后续 §9 任务拆分所需的线程/互斥/定时器/事件标志 */
#define configUSE_OS2_THREAD_SUSPEND_RESUME 1
#define configUSE_OS2_THREAD_ENUMERATE      0
#define configUSE_OS2_EVENTFLAGS_FROM_ISR   1
#define configUSE_OS2_THREAD_FLAGS          1
#define configUSE_OS2_TIMER                 1
#define configUSE_OS2_MUTEX                 1

/* CMSIS-RTOS2 包装要求的 API 集（freertos_os2.h 编译期校验） */
#define INCLUDE_vTaskPrioritySet        1
#define INCLUDE_uxTaskPriorityGet       1
#define INCLUDE_vTaskDelete             1
#define INCLUDE_vTaskCleanUpResources   0
#define INCLUDE_vTaskSuspend            1
#define INCLUDE_vTaskDelayUntil         1
#define INCLUDE_vTaskDelay              1
#define INCLUDE_eTaskGetState           1
#define INCLUDE_xTimerPendFunctionCall  1
#define INCLUDE_xTaskAbortDelay         1
#define INCLUDE_xTaskGetHandle          1
#define INCLUDE_uxTaskGetStackHighWaterMark 1
#define INCLUDE_xTaskGetCurrentTaskHandle   1
#define INCLUDE_xTaskGetSchedulerState      1
#define INCLUDE_xSemaphoreGetMutexHolder    1

/* SysTick_Handler 由 WCH port.c 提供（强符号 + WCH-Interrupt-fast），
   CMSIS 包装的 ARM 版实现（引用 SysTick->CTRL/xPortSysTickHandler）不编译 */
#define USE_CUSTOM_SYSTICK_HANDLER_IMPLEMENTATION 1

/* 断言：关中断死循环保留现场，IWDG 到期复位（与 3833024 同款处置） */
#define configASSERT(x)                 \
    if ((x) == 0) {                     \
        taskDISABLE_INTERRUPTS();       \
        for (;;) {                      \
        }                               \
    }

#endif /* FREERTOS_CONFIG_H */
