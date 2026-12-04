/**
 * @file    pl_sys.h
 * @brief   时钟树、复位原因、唯一 ID、软件复位与跳转原语
 *
 * 契约（改错静默致现场故障）：① pl_sys_init 先于依赖 PCLK 的初始化；
 * ② pl_sys_clk_hz 返回实测值，非宏常量；③ 复位原因在清标志前读；
 * ④ pl_sys_jump 关中断停外设后跳转，不返回；
 * ⑤ 停振只在本模块处理；时钟变后先重配 UART 波特率。
 * 详见 docs/②架构契约/②接口契约.md §1.1
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stdint.h>

#include "err_code.h"

/** @brief 时钟事件：HSE 失效（首次进入失效态，或启动兜底后首次上报）。 */
#define PL_SYS_EV_HSE_LOST       (0x1U)
/** @brief 时钟事件：HSE 已恢复并回到 HSE-PLL 200MHz。 */
#define PL_SYS_EV_HSE_RECOVERED  (0x2U)
/** @brief 时钟事件：实际频率/时钟树发生变化（含失效自适应、运行中被硬件改档）。 */
#define PL_SYS_EV_CLK_CHANGED    (0x4U)
/** @brief 时钟事件：CSS 触发（HSE 失效被硬件捕获并进入 NMI，系统已由硬件切到 HSI）。 */
#define PL_SYS_EV_CSS_TRIGGERED  (0x8U)

/** @brief 时钟频率变化回调：pl_sys 采纳新 HCLK 后调用（旧值、新值，Hz）。 */
typedef void (*pl_sys_clk_cb_t)(uint32_t old_hz, uint32_t new_hz);

typedef struct {
    uint32_t raw;       /**< 复位状态寄存器原值 */
    bool por;           /**< 上电/掉电复位 */
    bool pin;           /**< NRST 引脚复位 */
    bool iwdg;          /**< 独立看门狗复位 */
    bool soft;          /**< 软件复位 */
    bool lowpower;      /**< 低功耗复位 */
} pl_reset_cause_t;

/** @brief 建立 25MHz HSE → 200MHz HCLK；幂等。
 *
 * 正常路径（EVT 顺序，防烧录残留写保护）：SW=HSI→SWS=HSI → PLLON=0→PLLRDY=0
 * → 配 CFGR0(PLLSRC=HSE/PLLMULL16) 与 CFGR2(SYSPLLSRC=PLL 档/SYSPLLDIV1)
 * → 等 HSERDY → PLLON=1→PLLRDY → Flash SCKMOD=SYSPLL/2 → HPRE=2 → SYSPLL_GATE
 * → SW=PLL→SWS=RCC_SWS_PLL。任一环节失败走 HSI 20MHz 兜底（pl_sys_last_error=ERR_IO），
 * 并置 HSE 失效态，由 pl_sys_clk_service() 周期重试恢复。
 * 完成后注册 TIM6 1ms 回调做运行中 HSE 停振监测（每 100ms 检查）。 */
void pl_sys_init(void);

/**
 * @brief  主循环周期服务：HSE 失效后的频率自适应、HSE 重试与恢复。
 * @note   必须在主循环按毫秒级周期调用（本工程 1ms）。内部会在时钟变化时
 *         重配 TIM6 时基并置事件位；调用方随后应立即取事件、按新 PCLK 重配
 *         UART 波特率（否则波特率随 SYSCLK 变化而错），恢复事件还要重建网口。
 *         不修改 CFGR0/CTLR（仅状态非法时做一次安全 HSI 直连切换），不与硬件兜底抢写。
 */
void pl_sys_clk_service(void);

/**
 * @brief  取走并清零待处理的时钟事件位（PL_SYS_EV_*，可组合）。
 * @return 事件位掩码；无事件返回 0。
 */
uint32_t pl_sys_clk_events_take(void);

/** @brief 返回当前 HCLK，Hz。 */
uint32_t pl_sys_clk_hz(void);

/**
 * @brief  返回外设总线时钟。
 * @param  bus  0 = APB1，1 = APB2；其余值返回 0。
 * @return 总线时钟 Hz。
 */
uint32_t pl_sys_pclk_hz(uint8_t bus);

/**
 * @brief  读 mcycle 低 32 位（CPU 周期计数；200MHz 下约 21.5s 回绕）。
 * @note   供短窗口时序测量（如串口自适应波特率的边沿间隔）；无符号相减即得
 *         周期差，跨回绕亦正确。计数频率随 HCLK 变化，换算时间必须配合
 *         pl_sys_clk_hz() 的当前值。
 */
uint32_t pl_sys_cycles(void);

/** @brief 最近一次时钟配置结果；HSE 失败或运行中停振失效期间为 ERR_IO。 */
err_t pl_sys_last_error(void);

/**
 * @brief  当前是否处于 HSE 失效状态。
 * @return true 表示 HSE 不可用（首次检出即置位，恢复后清零；可反复置位/清零）。
 * @note   只表示 HSE 状态；实际运行频率请用 pl_sys_clk_hz()（可能为硬件兜底的
 *         PLL-from-HSI 180MHz，也可能是 HSI 直连 20MHz）。
 */
bool pl_sys_hse_lost(void);

/**
 * @brief  返回 CSS（时钟安全系统）触发累计次数。
 * @note   NMI 中自增，跨复位清零；与 PL_SYS_EV_CSS_TRIGGERED 配套用于观测。
 */
uint32_t pl_sys_css_events(void);

/** @brief 返回 CTLR.CSSON 实际状态（读硬件）。 */
bool pl_sys_css_enabled(void);

/**
 * @brief  注册时钟频率变化回调（RTOS 接入后 App 用它重算 SysTick CMP，保持
 *         RTOS tick 恒 1kHz；boot/recovery 不使用）。
 * @param  cb  回调，非 NULL；频率每次实际变化（自适应采纳/恢复/强制 HSI）后
 *             在 pl_sys_clk_service() 调用栈内、pl_tick_reconfig() 之后同步执行。
 * @return ERR_OK；已有注册者返回 ERR_BUSY；cb 为 NULL 返回 ERR_PARAM。
 * @note   回调上下文为任务/主循环（中断开启、非 ISR/NMI），必须快速返回、不得
 *         阻塞；注册一次即可（单槽、覆盖式语义同 pl_tick_register_1ms）。
 */
err_t pl_sys_clk_change_register(pl_sys_clk_cb_t cb);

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
 * @note   骨架阶段为桩，跳转序列待 docs/②架构契约/③Flash分区与Bootloader.md §6.4 落地。
 */
void pl_sys_jump(uint32_t entry);

/** @brief 关闭本工程使能的外设时钟并把 SYSCLK 切回 HSI。 */
void pl_sys_deinit(void);

#ifdef __cplusplus
}
#endif
