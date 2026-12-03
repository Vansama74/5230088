/**
 * @file    dev_led.h
 * @brief   板载指示灯（LED_STAT=PE0 蓝 / LED_RUN=PE1 红）模式设置与周期轮询
 *
 * 契约（改错静默致现场故障）：① 两灯均高电平点亮，先写电平再切输出的毛刺
 * 规避由 dev_led_init 内化；② dev_led_poll() 只允许任务/主循环循环体调用，
 * 禁止 ISR 与软定时器回调——RUN 存活语义由调用点保证（卡死即停闪）；
 * ③ set_* 即时生效，闪烁从灭相起计时、相位按 tick 累计；④ 越出可用子集的
 * 模式归一为 OFF。
 * 详见 docs/02_HAL_BSP接口设计.md §3.2
 */

#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief LED 显示模式：一次 set 后由 dev_led_poll() 周期刷新，调用方不关心翻转细节 */
typedef enum {
    DEV_LED_MODE_OFF = 0,      /**< 常灭 */
    DEV_LED_MODE_SOLID,        /**< 常亮 */
    DEV_LED_MODE_BLINK_500MS,  /**< 500ms 周期闪烁（亮 250ms/灭 250ms）—— boot 分区 STAT */
    DEV_LED_MODE_BLINK_2S,     /**< 2s 周期闪烁（亮 1s/灭 1s）—— recovery 分区 STAT */
    DEV_LED_MODE_HEARTBEAT_1S, /**< 1s 周期心跳（亮 500ms/灭 500ms）—— app 分区 RUN 存活 */
} dev_led_mode_t;

/**
 * @brief  两灯 GPIO 初始化（推挽输出、初始熄灭；毛刺规避内化）。
 * @note   注册于 .hw_initcall.2（hw_dev 段，docs/02 §1.0），RTOS 前执行；
 *         分区模式由各目标的 set_* 在 init_task 一次性段建立。
 */
void dev_led_init(void);

/**
 * @brief  设置 LED_STAT 模式。
 * @param  mode  可用子集：OFF / SOLID / BLINK_500MS / BLINK_2S；其余归一为 OFF。
 */
void dev_led_set_stat(dev_led_mode_t mode);

/**
 * @brief  设置 LED_RUN 模式。
 * @param  mode  可用子集：OFF / HEARTBEAT_1S；其余归一为 OFF。
 */
void dev_led_set_run(dev_led_mode_t mode);

/**
 * @brief  周期刷新：到点自动翻转闪烁模式的灯，非阻塞（pl_tick_ms + 有符号差值）。
 * @note   只允许在周期维护任务/主循环的循环体内调用（契约②）；常亮/常灭模式
 *         为恒等操作。每次调用至多翻转一次。
 */
void dev_led_poll(void);

#ifdef __cplusplus
}
#endif
