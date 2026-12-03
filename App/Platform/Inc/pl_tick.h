/**
 * @file    pl_tick.h
 * @brief   1kHz 硬件节拍、毫秒/微秒时间戳与忙等延时
 *
 * 契约（改错静默致现场故障）：① 超时判断写成有符号差值，禁止直接比大小；
 * ② 节拍源实例固定 board_pins.h，1ms 中断；③ ISR 只累加时间并调 1ms 回调；
 * ④ pl_delay_* 只能在中断开启的上下文使用。
 * 详见 docs/02_HAL_BSP接口设计.md §1.2
 */

#pragma once

#include <stdint.h>

#include "err_code.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PL_TICK_TIMER_HZ    (1000000U)   /**< 节拍定时器计数频率，1MHz（实例见 board_pins.h） */
#define PL_TICK_MS_PERIOD   (1000U)      /**< 自动重装值：1000 计数 = 1ms */

typedef void (*pl_tick_cb_t)(void);

/** @brief 毫秒延时委托：注册后 pl_delay_ms 的延时语义由委托实现（让出式）。 */
typedef void (*pl_tick_delay_fn_t)(uint32_t ms);

/** @brief 启动 1kHz 节拍；幂等。 */
void pl_tick_init(void);

/** @brief 32 位毫秒时间戳，49.7 天回绕。 */
uint32_t pl_tick_ms(void);

/** @brief 软件扩展的 64 位毫秒时间戳，不回绕。 */
uint64_t pl_tick_ms64(void);

/** @brief 32 位微秒时间戳，约 71.6 分钟回绕。 */
uint32_t pl_tick_us(void);

/**
 * @brief  微秒级忙等。
 * @param  us  延时长度；< 1000 时用节拍计数器忙等，≥ 1000 转 pl_delay_ms()。
 */
void pl_delay_us(uint32_t us);

/**
 * @brief  毫秒级延时。
 * @param  ms  延时长度，0 立即返回。
 * @note   未注册委托时按 TIM6 忙等（boot/recovery 以及 QK 单栈内核的 App
 *         启动路径均不注册委托）；注册委托后延时语义由委托实现。
 *         本文件不依赖任何内核，让出语义完全由委托方实现。
 */
void pl_delay_ms(uint32_t ms);

/**
 * @brief  注册 pl_delay_ms 的延时委托；NULL 恢复忙等。
 * @param  fn  委托；调度器运行后的任务上下文被调用（契约④：延时只在中断
 *             开启的上下文使用），实现方自行保证非 ISR 调用。
 */
void pl_tick_set_delay_delegate(pl_tick_delay_fn_t fn);

/**
 * @brief  注册 1ms 周期回调（主槽：pl_sys 停振监测占用）。
 * @param  cb  回调函数，非 NULL；ISR 上下文执行。
 * @return ERR_OK；已有消费者返回 ERR_BUSY；cb 为 NULL 返回 ERR_PARAM。
 */
err_t pl_tick_register_1ms(pl_tick_cb_t cb);

/**
 * @brief  注册 1ms 辅助回调（辅助槽：系统级框架挂点，如 QP QK tick）。
 * @param  cb  回调函数，非 NULL；ISR 上下文执行。
 * @return ERR_OK；已有消费者返回 ERR_BUSY；cb 为 NULL 返回 ERR_PARAM。
 */
err_t pl_tick_register_1ms_aux(pl_tick_cb_t cb);

/**
 * @brief  时钟树变更后按 pl_sys_pclk_hz(0) 重配节拍分频，保持 1kHz 不变；s_ms 不重置。
 * @note   纯寄存器写、无等待；当前由 pl_sys 的停振自适应/恢复流程调用。
 */
void pl_tick_reconfig(void);

#ifdef __cplusplus
}
#endif
