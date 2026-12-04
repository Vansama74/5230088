/**
 * @file    pl_sys.c
 * @brief   25MHz HSE → 400MHz SYSPLL → HCLK 200MHz；契约见 pl_sys.h
 *
 * 停振处理分三层：TIM6 回调 ISR 内只检测置标志 → 主循环自适应（按寄存器解码
 * 实际频率并重配 TIM6）→ 退避重试 HSE 恢复 200MHz。本文件只上报事件，
 * 网口重建由 Application 层执行。
 * CSS（时钟安全系统，RM §3.3.6）作为硬件级兜底：HSE 故障由硬件捕获并切到
 * HSI，经 NMI 上报；NMI 只清 CSSF、计数、置标志，恢复仍走既有自适应流程。
 * 详见 docs/②架构契约/②接口契约.md §1.1
 */

#include "pl_sys.h"

#include <stddef.h>

#include "board_config.h"
#include "ch32v4x7.h"
#include "ch32v4x7_rcc.h"
#include "core_clk.h"
#include "initcall.h"
#include "pl_irq.h"
#include "hal_tick.hpp"

#define HSE_STARTUP_LOOP    (0x6000U)       /**< 与 EVT HSE_STARTUP_TIMEOUT 同值（@20MHz≈15ms） */
#define PLL_STARTUP_LOOP    (0x10000U)
#define SWITCH_LOOP         (0x4000U)       /**< SWS 切换等待：HSI 常开，数个周期完成 */
#define MONITOR_PERIOD_MS   (100U)          /**< 停振检测节流周期（TIM6 1ms 回调计数） */
#define HSE_RETRY_MIN_MS    (1000U)         /**< HSE 重试起始间隔 */
#define HSE_RETRY_MAX_MS    (2000U)         /**< 重试间隔退避上限 */
#define HSE_RETRY_WAIT_US   (5000U)         /**< 单次重试等 HSERDY 的上限（实测 HSEON=1 后 <5ms 起振；
                                                2ms 过于贴近极限，5ms 仍属短探测窗） */
#define HSE_SETTLE_MS       (150U)          /**< 检出失效后等硬件兜底落定的宽限，期内不抢写 */
#define FLASH_KEY1          (0x45670123U)
#define FLASH_KEY2          (0xCDEF89ABU)
#define FLASH_FAST_LOCK     (0x00008080U)   /**< FAST_LOCK | LOCK，见 EVT 时钟配置 */
#define SDI_DATA0_ADDR      (0xE0000340U)   /**< 调试模块数据寄存器 0：SDI printf 通道 */
#define SDI_SETTLE_LOOPS    (20000U)        /**< 使能后粗等数毫秒（HSI 20MHz），让调试器就绪 */

/* TODO(verify): UID 基址按 CH32V307 惯例取 0x1FFFF7E8，需 RM/实测确认 */
#define UID_BASE            (0x1FFFF7E8U)

/** @brief 时钟状态机：初始化中 / 正常 HSE-PLL / HSE 失效后按实际状态运行 */
typedef enum {
    SYS_CLK_BOOT = 0,
    SYS_CLK_HSE_PLL,
    SYS_CLK_ADAPT,
} sys_clk_state_t;

/* HPRE[3:0] → 分频值（WCH 编码与 STM32 不同：0x8=/2、0x9=/4 … 0xF=/512） */
static const uint16_t k_hpre_div[16] = {1U, 2U, 4U, 8U, 16U, 64U, 128U, 256U,
                                        2U, 4U, 8U, 16U, 64U, 128U, 256U, 512U};
/* PPRE1/PPRE2[2:0] → 分频值（0x4=/2 … 0x7=/16） */
static const uint16_t k_ppre_div[8] = {1U, 1U, 1U, 1U, 2U, 4U, 8U, 16U};
/* PLLMULL[4:0] → 倍频×2（含半档），按 WCH EVT 头文件常量表反推；
   锚点：编码 12 = ×16、编码 16 = ×18。 */
static const uint16_t k_pll_mull_x2[32] = {
    16U, 18U, 20U, 22U, 24U, 25U, 26U, 27U,
    28U, 29U, 30U, 31U, 32U, 33U, 34U, 35U,
    36U, 37U, 38U, 39U, 40U, 42U, 44U, 48U,
    52U, 56U, 60U, 64U, 68U, 72U, 76U, 80U,
};

static uint32_t s_sysclk_hz = CORE_HSI_HZ;
static uint32_t s_pclk1_hz = CORE_HSI_HZ;
static uint32_t s_pclk2_hz = CORE_HSI_HZ;
static err_t s_last_error = ERR_OK;
static bool s_initialized = false;
static sys_clk_state_t s_state = SYS_CLK_BOOT;

static volatile bool s_hse_lost = false;        /**< 当前处于 HSE 失效状态（进入即置，恢复后清） */
static volatile uint32_t s_service_req = 0U;    /**< ISR → 主循环：时钟树变化待处理 */
static volatile uint32_t s_lost_ms = 0U;        /**< 首次检出失效的 tick（主循环打印用） */
static volatile uint32_t s_events = 0U;         /**< PL_SYS_EV_* 事件位，主循环取走 */
static uint32_t s_monitor_ticks = 0U;           /**< 检测节流计数，仅 ISR 访问 */
static uint32_t s_sig0 = 0U;                    /**< 已采纳的 CFGR0 时钟字段快照 */
static uint32_t s_sig1 = 0U;                    /**< 已采纳的 CFGR2+CTLR 时钟字段快照 */
static bool s_lost_reported = false;            /**< 失效事件已上报（恢复后清零） */
static uint32_t s_retry_interval_ms = HSE_RETRY_MIN_MS;
static uint32_t s_next_retry_ms = 0U;
static volatile uint32_t s_css_events = 0U;     /**< CSS 触发累计次数，仅 NMI 自增 */
static uint32_t s_css_reported = 0U;            /**< 已上报到事件位的 CSS 计数，仅主循环访问 */
static pl_sys_clk_cb_t s_clk_cb = NULL;         /**< 时钟变化回调（单槽），主循环上下文注册/调用 */

static bool wait_set(volatile uint32_t *reg, uint32_t mask, uint32_t value, uint32_t loops)
{
    while (loops > 0U) {
        if ((*reg & mask) == value) {
            return true;
        }
        loops--;
    }

    return false;
}

/* 只把 SYSCLK 切到 HSI 并恢复 AHB/APB 1:1 分频；不碰 PLL（PLL 关断由调用者负责）。
   HSI 恒开，切换只需数个时钟周期；上电默认或烧录残留 SW=PLL 时都能安全落回 HSI。
   顺序必须是「先 SW=HSI 等 SWS，再关 PLL」：SYSCLK 还在 PLL 上时关 PLL 会立刻失钟。 */
static void clock_switch_hsi(void)
{
    RCC->CFGR0 = (RCC->CFGR0 & ~RCC_SW) | RCC_SW_HSI;
    (void)wait_set(&RCC->CFGR0, RCC_SWS, RCC_SWS_HSI, SWITCH_LOOP);
    RCC->CFGR0 &= ~(RCC_HPRE | RCC_PPRE1 | RCC_PPRE2);
    SystemCoreClock = CORE_HSI_HZ;
}

/* 关断 PLL 并把其输入 mux 修回 HSI 派生（SYSPLLSRC=PLL 档 + CFGR0.PLLSRC=HSI），
   防止残留的 HSE 源在 PLL 再次使能时被选中。前提：SYSCLK 已不在 PLL 上。
   CFGR0.PLLSRC/PLLMULL 在 PLLON=1 期间存在写保护（实测写不进去），
   必须先停 PLL 等 PLLRDY 清零再写。 */
static void clock_pll_off_repair(void)
{
    RCC->CTLR &= ~RCC_PLLON;
    (void)wait_set(&RCC->CTLR, RCC_PLLRDY, 0U, PLL_STARTUP_LOOP);
    RCC->CFGR0 &= ~RCC_PLLSRC;
    RCC->CFGR2 = (RCC->CFGR2 & ~RCC_SYSPLLSRC) | RCC_SYSPLLSRC_PLL;
}

/* 频率状态整体落回 HSI 基线（SYSCLK=HCLK=PCLK=20MHz） */
static void clock_state_hsi(void)
{
    s_sysclk_hz = CORE_HSI_HZ;
    s_pclk1_hz = CORE_HSI_HZ;
    s_pclk2_hz = CORE_HSI_HZ;
    SystemCoreClock = CORE_HSI_HZ;
}

/* 频率已更新（s_sysclk_hz 为最新值）后通知注册者。
   调用顺序固定：调用方先 hal::Tick::reconfig() 对齐 TIM6 1ms 时基（延时函数依赖
   新频率），再调本函数——App 侧回调此时重算 SysTick CMP（RTOS tick 保持 1kHz）。
   上下文：pl_sys_clk_service()（任务/主循环，中断开启），非 ISR/NMI；
   回调必须非阻塞（契约见 pl_sys.h）。 */
static void clock_notify_changed(uint32_t previous)
{
    if ((s_clk_cb != NULL) && (s_sysclk_hz != previous)) {
        s_clk_cb(previous, s_sysclk_hz);
    }
}

/* 一次性安全落回 HSI 直连：SW=HSI（等 SWS）→ 关 PLL → 修 mux → 频率状态 */
static void clock_force_hsi(void)
{
    clock_switch_hsi();
    clock_pll_off_repair();
    clock_state_hsi();
}

/* HSE 路径健康判据：任一异常（HSEON=0/HSERDY=0/PLL 输入被切走）即失效。
   停振时硬件会同时清 HSEON 并切 PLL 输入，只判 HSERDY 会漏检。 */
static bool hse_path_alive(void)
{
    return ((RCC->CTLR & RCC_HSEON) != 0U) &&
           ((RCC->CTLR & RCC_HSERDY) != 0U) &&
           ((RCC->CFGR0 & RCC_PLLSRC) != 0U) &&
           ((RCC->CFGR2 & RCC_SYSPLLSRC) == RCC_SYSPLLSRC_PLL);
}

/* 时钟树签名：CFGR0 的时钟字段 + CFGR2 的 SYSPLL 字段 + CTLR 的 HSE/PLL 就绪位。
   两组位域互不重叠，用两个快照比较即可发现「硬件把 SW/PLL 改回去了」。
   这是变化检测，不追求唯一编码；任何真实变化都会翻转其中一位。 */
static void clock_sig_capture(void)
{
    s_sig0 = RCC->CFGR0 & (RCC_SWS | RCC_HPRE | RCC_PPRE1 | RCC_PPRE2 |
                           RCC_PLLSRC | RCC_PLLMULL);
    s_sig1 = (RCC->CFGR2 & (RCC_SYSPLLSRC | RCC_SYSPLLDIV | RCC_SYSPLL_GATE)) |
             (RCC->CTLR & (RCC_PLLON | RCC_PLLRDY | RCC_HSEON | RCC_HSERDY));
}

/* ISR 可调用的变化检测（纯读 + 两个比较，无除法） */
static bool clock_sig_matches(void)
{
    uint32_t sig0 = RCC->CFGR0 & (RCC_SWS | RCC_HPRE | RCC_PPRE1 | RCC_PPRE2 |
                                  RCC_PLLSRC | RCC_PLLMULL);
    uint32_t sig1 = (RCC->CFGR2 & (RCC_SYSPLLSRC | RCC_SYSPLLDIV | RCC_SYSPLL_GATE)) |
                    (RCC->CTLR & (RCC_PLLON | RCC_PLLRDY | RCC_HSEON | RCC_HSERDY));

    return (sig0 == s_sig0) && (sig1 == s_sig1);
}

/* 当前时钟状态是否「可解释」：SWS 指向的源必须真的在跑。
   仅用位测试与比较，无除法，ISR 可调用。 */
static bool clock_state_ok(void)
{
    uint32_t cfgr0 = RCC->CFGR0;
    uint32_t ctlr = RCC->CTLR;
    uint32_t cfgr2 = RCC->CFGR2;

    switch (cfgr0 & RCC_SWS) {
    case RCC_SWS_HSI:
        return true;
    case RCC_SWS_HSE:
        return (ctlr & RCC_HSERDY) != 0U;
    case RCC_SWS_PLL:
        if ((ctlr & (RCC_PLLON | RCC_PLLRDY)) != (RCC_PLLON | RCC_PLLRDY)) {
            return false;
        }
        if (((cfgr2 & RCC_SYSPLL_GATE) == 0U) ||
            ((cfgr2 & RCC_SYSPLLSRC) != RCC_SYSPLLSRC_PLL)) {
            return false;
        }
        if ((cfgr0 & RCC_PLLSRC) != 0U) {
            return (ctlr & RCC_HSERDY) != 0U;   /* PLL 输入为 HSE，必须真的就绪 */
        }
        return true;
    default:
        return false;
    }
}

/* 按寄存器解码当前实际频率（Hz）。不解码成功返回 false，调用方走安全兜底。
   现场关键点：HSE 失效后硬件把 PLLSRC 切到 HSI、PLLMULL 保持 18、SYSPLLDIV=2，
   HCLK 不分频 → 这里必须报 180MHz 而不是固件以为的 200MHz。 */
static bool clock_decode(uint32_t *sysclk_hz, uint32_t *pclk1_hz, uint32_t *pclk2_hz)
{
    uint32_t cfgr0 = RCC->CFGR0;
    uint32_t cfgr2 = RCC->CFGR2;
    uint32_t sysclk = 0U;
    uint32_t hclk = 0U;
    uint32_t hpre = 0U;
    uint32_t ppre1 = 0U;
    uint32_t ppre2 = 0U;

    if (!clock_state_ok()) {
        return false;
    }

    if ((cfgr0 & RCC_SWS) == RCC_SWS_HSI) {
        sysclk = CORE_HSI_HZ;
    }
    else if ((cfgr0 & RCC_SWS) == RCC_SWS_HSE) {
        sysclk = CORE_HSE_HZ;
    }
    else {
        uint32_t mull_x2 = k_pll_mull_x2[(cfgr0 & RCC_PLLMULL) >> 17];
        uint32_t div = ((cfgr2 & RCC_SYSPLLDIV) >> 8) + 1U;   /* 0..7 → ÷1..÷8 */
        uint32_t pll_in = ((cfgr0 & RCC_PLLSRC) != 0U) ? CORE_HSE_HZ : CORE_HSI_HZ;

        if (mull_x2 == 0U) {
            return false;
        }
        /* (in/2)×mull_x2÷div：in 为 20/25MHz 偶数，先除 2 保证不溢出且无舍入 */
        sysclk = ((pll_in / 2U) * mull_x2) / div;
    }

    hpre = k_hpre_div[(cfgr0 & RCC_HPRE) >> 4];
    ppre1 = k_ppre_div[(cfgr0 & RCC_PPRE1) >> 8];
    ppre2 = k_ppre_div[(cfgr0 & RCC_PPRE2) >> 11];
    if ((hpre == 0U) || (ppre1 == 0U) || (ppre2 == 0U)) {
        return false;
    }

    hclk = sysclk / hpre;
    *sysclk_hz = hclk;              /* 本工程 pl_sys_clk_hz() 语义是 HCLK，见 pl_sys.h */
    *pclk1_hz = hclk / ppre1;
    *pclk2_hz = hclk / ppre2;

    return true;
}

/* 接受硬件当前实际时钟状态：解码频率、更新缓存与 TIM6 时基，不写 CFGR0/CTLR。
   状态非法时才做一次安全 HSI 直连切换（含关 PLL），随后按 20MHz 重配。
   若此刻 HSE-PLL 已健康（例如恢复流程刚完成、ISR 仍留下一次滞后的处理请求），
   则保持正常态，避免把 200MHz 误判为失效态而周期性回退。 */
static void clock_adopt_actual(void)
{
    uint32_t sysclk = 0U;
    uint32_t pclk1 = 0U;
    uint32_t pclk2 = 0U;
    uint32_t previous = s_sysclk_hz;
    bool hse_pll_ok = hse_path_alive() &&
                      ((RCC->CFGR0 & RCC_SWS) == RCC_SWS_PLL) &&
                      ((RCC->CFGR2 & RCC_SYSPLL_GATE) != 0U);

    if (!clock_decode(&sysclk, &pclk1, &pclk2)) {
        clock_force_hsi();
        sysclk = CORE_HSI_HZ;
        pclk1 = CORE_HSI_HZ;
        pclk2 = CORE_HSI_HZ;
        hse_pll_ok = false;
    }

    s_sysclk_hz = sysclk;
    s_pclk1_hz = pclk1;
    s_pclk2_hz = pclk2;
    SystemCoreClock = sysclk;
    if (hse_pll_ok) {
        s_state = SYS_CLK_HSE_PLL;
        s_hse_lost = false;
        s_lost_reported = false;
    }
    else {
        s_state = SYS_CLK_ADAPT;
        if (!hse_path_alive()) {
            s_hse_lost = true;
        }
    }
    hal::Tick::reconfig();             /* 时基与频率状态在同一次动作内对齐 */
    clock_sig_capture();

    if (sysclk != previous) {
        s_events |= PL_SYS_EV_CLK_CHANGED;
        clock_notify_changed(previous);
    }
}

/* 在 SYSCLK 已安全落在 HSI、PLL 已可重配的前提下建立 HSE→400MHz→÷2→200MHz。
   与 pl_sys_init 共用，保证两条路径的寄存器顺序完全一致（EVT 顺序）：
   PLL 关断（解除 CFGR0 写保护）→ CFGR0/CFGR2 → 等 HSERDY → PLLON/PLLRDY
   → Flash SCKMOD=SYSPLL/2 → HPRE=÷2 → SYSPLL_GATE → SW=PLL/SWS 判定。 */
static bool clock_enter_hse_pll(void)
{
    /* PLL 重配：HSE×16=400MHz；SYSPLL mux=PLL 档、SYSPLLDIV1。
       TODO(verify): 倍频/分频与 Flash SCKMOD 取自 EVT，需用 MCO 或串口误差复核 */
    clock_pll_off_repair();

    RCC->CFGR0 &= ~(RCC_PLLSRC | RCC_PLLMULL);
    RCC->CFGR0 |= RCC_PLLSRC_HSE | RCC_PLLMULL16;
    RCC->CFGR2 &= ~(RCC_SYSPLLSRC | RCC_SYSPLLDIV);
    RCC->CFGR2 |= RCC_SYSPLLSRC_PLL | RCC_SYSPLLDIV1;
    (void)wait_set(&RCC->CFGR2, RCC_SYSPLLSRC, RCC_SYSPLLSRC_PLL, PLL_STARTUP_LOOP);

    /* 等 HSE 稳定（超时阈值按 HSI 20MHz 算，≈15ms） */
    if (!wait_set(&RCC->CTLR, RCC_HSERDY, RCC_HSERDY, HSE_STARTUP_LOOP)) {
        return false;
    }

    /* 开 PLL 等锁定 */
    RCC->CTLR |= RCC_PLLON;
    if (!wait_set(&RCC->CTLR, RCC_PLLRDY, RCC_PLLRDY, PLL_STARTUP_LOOP)) {
        return false;
    }

    /* Flash 取指时钟切 SYSPLL/2（200MHz），配后立即上锁。
       必须先于 HCLK 提升到 200MHz，否则 Flash 取指跟不上会挂死 */
    FLASH->KEYR = FLASH_KEY1;
    FLASH->KEYR = FLASH_KEY2;
    FLASH->MODEKEYR = FLASH_KEY1;
    FLASH->MODEKEYR = FLASH_KEY2;
    FLASH->CTLR = (FLASH->CTLR & ~FLASH_CTLR_SCKMOD) | FLASH_CTLR_SCKMOD_Div2;
    FLASH->CTLR |= FLASH_FAST_LOCK;

    /* 选 PLL 前恢复 HCLK 2 分频。若先 SW=PLL 再写 HPRE，HCLK 会瞬态
       冲到 400MHz（超 200MHz 上限），故提前到切换之前 */
    RCC->CFGR0 |= RCC_HPRE_DIV2;

    /* SYSPLL 输出门控打开，再切 SYSCLK 到 PLL。
       SWS 判定必须用状态位 RCC_SWS_PLL（0x8），不是写入值 RCC_SW_PLL（0x2） */
    RCC->CFGR2 |= RCC_SYSPLL_GATE;
    RCC->CFGR0 = (RCC->CFGR0 & ~RCC_SW) | RCC_SW_PLL;
    if (!wait_set(&RCC->CFGR0, RCC_SWS, RCC_SWS_PLL, PLL_STARTUP_LOOP)) {
        return false;
    }

    return true;
}

/* 短超时置 HSEON 等 HSERDY（单次重试探测）。失败清 HSEON，避免对死晶振持续驱动。
   等待用 pl_delay_us：TIM6 已按当前实际频率重配，2ms 窗口受 ±10% 影响可忽略。 */
static bool hse_start_and_wait(void)
{
    uint32_t waited_us = 0U;

    RCC->CTLR |= RCC_HSEON;
    while (waited_us < HSE_RETRY_WAIT_US) {
        if ((RCC->CTLR & RCC_HSERDY) != 0U) {
            return true;
        }
        hal::Tick::delay_us(50U);
        waited_us += 50U;
    }
    RCC->CTLR &= ~RCC_HSEON;

    return false;
}

/* 使能 CSS（RM §3.3.6）：监测器由硬件按 HSERDY 门控（就绪才监测、关闭即停测），
   因此本函数只在 HSE 稳定后调用；恢复流程里重写一次以覆盖硬件可能的清除动作。 */
static void __attribute__((unused)) clock_css_on(void)
{
    RCC->CTLR |= RCC_CSSON;
}

/* 一次完整恢复尝试：HSERDY 就绪 → 先切 HSI 再建 HSE-PLL → 200MHz。
   失败保持/落回 HSI 直连，由调用方安排下次退避重试（不死循环阻塞）。 */
static bool clock_try_recover(void)
{
    uint32_t previous = s_sysclk_hz;

    if (!hse_start_and_wait()) {
        return false;
    }

    clock_switch_hsi();             /* 先离开 PLL 才能写 CFGR0.PLLSRC/PLLMULL */
    if (!clock_enter_hse_pll()) {
        clock_force_hsi();
        clock_sig_capture();
        s_last_error = ERR_IO;
        return false;
    }

    s_sysclk_hz = CORE_SYSCLK_HZ;
    s_pclk1_hz = CORE_SYSCLK_HZ;
    s_pclk2_hz = CORE_SYSCLK_HZ;
    SystemCoreClock = CORE_SYSCLK_HZ;
    s_state = SYS_CLK_HSE_PLL;
    s_hse_lost = false;
    s_lost_reported = false;
    s_last_error = ERR_OK;
    s_service_req = 0U;             /* 丢弃恢复过程中 ISR 产生的滞后处理请求 */
    s_retry_interval_ms = HSE_RETRY_MIN_MS;
    hal::Tick::reconfig();
    clock_sig_capture();
    /* Boot 不做 CSS 武装：Boot 版 pl_sys 没有 HSE 停振恢复链（NMI 只计数），
       HSE 间歇停振时 CSS 会反复进 NMI，主代码近乎停滞、启动流程卡死
       （2026-12-04 板上实证：pl_sys_init 成功分支后启动流程不再推进）。
       CSS 兜底只属于 App（有完整 NMI + 退避恢复逻辑）。 */
    s_events |= PL_SYS_EV_HSE_RECOVERED | PL_SYS_EV_CLK_CHANGED;
    clock_notify_changed(previous);

    return true;
}

/* 运行中 HSE 停振监测：注册为 TIM6 1ms 回调（ISR），每 100ms 检查一次。
   ISR 只「读寄存器 → 锁存标志」，切换时钟与日志全部交主循环 pl_sys_clk_service()。
   判据：正常态「HSE 路径不健康或 SWS 离开 PLL」；自适应态「时钟状态非法或
   签名与已采纳不一致」（硬件改写 SW/PLL 时频率已变，只能重新解码，不能压回）。 */
static void clock_monitor_1ms(void)
{
    s_monitor_ticks++;
    if (s_monitor_ticks < MONITOR_PERIOD_MS) {
        return;
    }
    s_monitor_ticks = 0U;

    if (!s_initialized) {
        return;
    }

    if (s_state == SYS_CLK_HSE_PLL) {
        if ((!hse_path_alive()) || ((RCC->CFGR0 & RCC_SWS) != RCC_SWS_PLL)) {
            if (!s_hse_lost) {
                s_hse_lost = true;          /* 首次检出立即锁存，不延迟 */
                s_lost_ms = hal::Tick::ms();
            }
            s_service_req = 1U;
            return;
        }
        if (!clock_sig_matches()) {
            s_service_req = 1U;
        }
        return;
    }

    if ((!clock_state_ok()) || (!clock_sig_matches())) {
        s_service_req = 1U;
    }
}

/* 初始化收尾：标记完成并挂上停振监测回调（幂等，重复注册同函数返回 ERR_BUSY 无害） */
static void clock_setup_finish(void)
{
    s_initialized = true;
    clock_sig_capture();
    (void)hal::Tick::register_1ms(clock_monitor_1ms);
}

/* CSS 中断（RM §3.3.6）固定路由到 NMI 向量，无需 PFIC 使能位（RCC_INTR 无 CSSIE）。
   触发时硬件已完成兜底：切 SYSCLK 到 HSI、关 HSE 与 PLL、置 CSSF。ISR 纪律：
   只清 CSSF（同时撤销 NMI 挂起，否则 NMI 反复进入）、计数、置标志，把后续恢复
   交给主循环既有自适应流程；不打印、不分配、不操作网口。 */
extern "C" void NMI_Handler(void) __attribute__((interrupt("WCH-Interrupt-fast")));

extern "C" void NMI_Handler(void)
{
    if ((RCC->INTR & RCC_CSSF) != 0U) {
        RCC->INTR |= RCC_CSSC;
        s_css_events++;
        if (!s_hse_lost) {
            s_hse_lost = true;
            s_lost_ms = hal::Tick::ms();
        }
        s_service_req = 1U;
        return;
    }

    /* 其它 NMI 源（向量异常/嵌套溢出）：本工程均未使能，保持无动作避免误清时钟状态 */
}

/* SDI printf 使能：等价 EVT debug.c 的 SDI_Printf_Enable（写 data0=0 + 短延时）。
   需要 WCH-LinkE 固件 ≥2.10 才能在调试器侧显示；仅调试构建调用
   （BOARD_SDI_PRINTF_ENABLE）。不依赖任何外设，最早使能。 */
#if BOARD_SDI_PRINTF_ENABLE
static void sdi_printf_enable(void)
{
    volatile uint32_t *data0 = (volatile uint32_t *)SDI_DATA0_ADDR;
    volatile uint32_t i = 0U;

    *data0 = 0U;
    for (i = 0U; i < SDI_SETTLE_LOOPS; i++) {
    }
}
#endif

void pl_sys_init(void)
{
    if (s_initialized) {
        return;
    }

#if BOARD_SDI_PRINTF_ENABLE
    sdi_printf_enable();
#endif

    /* Boot 只跑 HSI 20MHz，不建 HSE-PLL：
       HSE 晶振存在间歇停振（2026-12-04 板上实证：RCC->CTLR/CFGR0 在 200MHz
       HSE-PLL 正常态与 180MHz 硬件兜底态（PLL 源被硬件切 HSI）之间摇摆，
       Boot 每次在 HSE 停振瞬间挂死、启动流程停在 pl_sys_init 成功分支
       之后）。Boot 职责（决策/安装/跳转/UART 115200）在 20MHz 下完全够用，
       flash 擦写时间由 FPEC 硬件定时决定、与 CPU 频率无关。
       200MHz 由 App 建立——App 有完整的 HSE 停振监测与退避恢复链。
       收益：Boot 完全不依赖 HSE，晶振好坏都能完成升级/引导。 */
    clock_switch_hsi();   /* 确保 SYSCLK=HSI（含烧录残留下 SW=PLL 的收敛） */
    clock_pll_off_repair(); /* 关 PLL 并修正 SYSPLL 输入 mux，防残留 HSE 源 */
    RCC->CTLR &= ~RCC_HSEON; /* 不驱动不稳定的 HSE 晶振 */

    s_sysclk_hz = CORE_HSI_HZ;
    s_pclk1_hz = CORE_HSI_HZ;
    s_pclk2_hz = CORE_HSI_HZ;
    SystemCoreClock = CORE_HSI_HZ;
    s_state = SYS_CLK_ADAPT;
    s_last_error = ERR_OK;
    clock_setup_finish();
}

/* 主循环周期服务（1ms 级调用）：
   ① 处理 ISR 上报的时钟树变化：宽限后按实际状态自适应并重配 TIM6；
   ② HSE 失效期间按 1s→2s 退避重试，成功走完整恢复流程回 200MHz；
   ③ 置事件位，由应用重配 UART 波特率、打日志、重建网口。 */
void pl_sys_clk_service(void)
{
    uint32_t now = 0U;

    if (!s_initialized) {
        return;
    }
    now = hal::Tick::ms();

    /* NMI 侧 CSS 计数变化 → 上报事件（与 HSE_LOST 状态机解耦，多次触发都能看到） */
    if (s_css_events != s_css_reported) {
        s_css_reported = s_css_events;
        s_events |= PL_SYS_EV_CSS_TRIGGERED;
    }

    if (s_service_req != 0U) {
        /* 检出失效后先给硬件兜底一点时间落定（实测数个周期内完成），
           避免固件抢在硬件前面写 SW 造成来回切换；超时仍非法才强制 HSI。 */
        if ((!clock_state_ok()) &&
            ((int32_t)(now - s_lost_ms) < (int32_t)HSE_SETTLE_MS)) {
            return;
        }
        s_service_req = 0U;
        clock_adopt_actual();
        s_events |= PL_SYS_EV_CLK_CHANGED;
    }

    if ((s_state == SYS_CLK_HSE_PLL) && (!s_hse_lost)) {
        return;
    }

    /* 首次进入失效态：上报一次失效事件并安排首次重试 */
    if (s_hse_lost && (!s_lost_reported)) {
        s_lost_reported = true;
        s_events |= PL_SYS_EV_HSE_LOST | PL_SYS_EV_CLK_CHANGED;
        s_retry_interval_ms = HSE_RETRY_MIN_MS;
        s_next_retry_ms = now + HSE_RETRY_MIN_MS;
        s_last_error = ERR_IO;
        return;
    }

    if ((int32_t)(now - s_next_retry_ms) >= 0) {
        s_next_retry_ms = now + s_retry_interval_ms;
        if (s_retry_interval_ms < HSE_RETRY_MAX_MS) {
            s_retry_interval_ms *= 2U;      /* 退避到 2s 上限 */
        }
        if (clock_try_recover()) {
            s_lost_reported = false;
        }
    }
}

uint32_t pl_sys_clk_events_take(void)
{
    uint32_t events = 0U;
    uint32_t irq_state = 0U;

    irq_state = pl_irq_save();
    events = s_events;
    s_events = 0U;
    pl_irq_restore(irq_state);

    return events;
}

bool pl_sys_hse_lost(void)
{
    return s_hse_lost;
}

uint32_t pl_sys_css_events(void)
{
    return s_css_events;
}

bool pl_sys_css_enabled(void)
{
    return (RCC->CTLR & RCC_CSSON) != 0U;
}

err_t pl_sys_clk_change_register(pl_sys_clk_cb_t cb)
{
    if (cb == NULL) {
        return ERR_PARAM;
    }
    if (s_clk_cb != NULL) {
        return ERR_BUSY;
    }

    s_clk_cb = cb;
    return ERR_OK;
}

uint32_t pl_sys_clk_hz(void)
{
    return s_sysclk_hz;
}

uint32_t pl_sys_pclk_hz(uint8_t bus)
{
    if (bus == 0U) {
        return s_pclk1_hz;
    }
    if (bus == 1U) {
        return s_pclk2_hz;
    }

    return 0U;
}

uint32_t pl_sys_cycles(void)
{
    uint32_t cycles = 0U;

    __asm__ volatile("csrr %0, mcycle" : "=r"(cycles));

    return cycles;
}

err_t pl_sys_last_error(void)
{
    return s_last_error;
}

pl_reset_cause_t pl_sys_reset_cause(void)
{
    pl_reset_cause_t cause = {};
    uint32_t raw = RCC->RSTSCKR;

    cause.raw = raw;
    cause.por = (raw & RCC_PORRSTF) != 0U;
    cause.pin = (raw & RCC_PINRSTF) != 0U;
    cause.iwdg = (raw & RCC_IWDGRSTF) != 0U;
    cause.soft = (raw & RCC_SFTRSTF) != 0U;
    cause.lowpower = (raw & RCC_LPWRRSTF) != 0U;

    return cause;
}

void pl_sys_uid(uint8_t out[12])
{
    const volatile uint32_t *uid = (const volatile uint32_t *)UID_BASE;
    uint32_t i = 0U;
    uint32_t word = 0U;

    if (out == NULL) {
        return;
    }

    for (i = 0U; i < 3U; i++) {
        word = uid[i];
        out[4U * i] = (uint8_t)(word & 0xFFU);
        out[4U * i + 1U] = (uint8_t)((word >> 8) & 0xFFU);
        out[4U * i + 2U] = (uint8_t)((word >> 16) & 0xFFU);
        out[4U * i + 3U] = (uint8_t)((word >> 24) & 0xFFU);
    }
}

void pl_sys_reset(void)
{
    NVIC_SystemReset();
    for (;;) {
    }
}

void pl_sys_jump(uint32_t entry)
{
    /* docs/②架构契约/③Flash分区与Bootloader.md §6.4：关中断 → 停外设/时钟回 HSI → 冗余设 sp → fence.i → jr */
    pl_irq_disable();
    __asm__ volatile("csrw mie, 0" : : : "memory");
    /* 清 PFIC 全部中断使能与挂起位：csrw mie 只清 MIE，PFIC 侧（IENR/IPSR）
       仍是 Boot 留下的 TIM6 等使能 + 挂起。App reset_entry 一开 MIE，
       挂起中断立即进 App 的 ISR，而此时 .bss 未初始化（回调表为垃圾）→
       跳飞 → 反复重启（2026-12-04 板上实证）。 */
    for (uint32_t i = 0U; i < 8U; i++) {
        PFIC->IRER[i] = 0xFFFFFFFFU;
        PFIC->IPRR[i] = 0xFFFFFFFFU;
    }
    pl_sys_deinit();

    __asm__ volatile("la sp, _eusrstack" : : : "memory");

    __asm__ volatile(
        "fence.i\n"
        "jr %0\n"
        :
        : "r"(entry)
        : "memory");
    __builtin_unreachable();
}

void pl_sys_deinit(void)
{
    RCC->PB2PCENR &= ~(RCC_PB2Periph_GPIOA | RCC_PB2Periph_GPIOB | RCC_PB2Periph_GPIOC |
                       RCC_PB2Periph_GPIOD | RCC_PB2Periph_GPIOE | RCC_PB2Periph_USART1 |
                       RCC_PB2Periph_AFIO);
    RCC->PB1PCENR &= ~(RCC_PB1Periph_TIM6);
    RCC->CTLR &= ~RCC_CSSON;
    /* HSE 运行中停振后硬件兜底（PLL 切 HSI 源保持 ~180MHz）会短暂把持时钟：
       一次性 SW=HSI/关 PLL 会被硬件覆盖（SWS 被拉回 PLL），跳转后 App 在
       90MHz flash 访问时钟 + 预取未建立的窗口取指饿死（2026-12-04 板上实证：
       App 首指令 fetch 风暴，gp 永不更新）。
       跳转前必须把时钟稳定落到 HSI：循环"切 SW=HSI → 关 PLL → 修 mux"直到
       SWS=HSI 且 PLLRDY=0 稳定读回（实测 PLL 关掉后硬件不再把持）。 */
    for (uint32_t attempt = 0U; attempt < 8U; attempt++) {
        clock_switch_hsi();
        clock_pll_off_repair();
        clock_state_hsi();
        if (((RCC->CFGR0 & RCC_SWS) == RCC_SWS_HSI) &&
            ((RCC->CTLR & RCC_PLLON) == 0U)) {
            break;
        }
    }
    RCC->CTLR &= ~RCC_HSEON;

    s_hse_lost = false;
    s_lost_reported = false;
    s_service_req = 0U;
    s_events = 0U;
    s_css_events = 0U;
    s_css_reported = 0U;
    s_state = SYS_CLK_BOOT;
    s_initialized = false;
}

hw_pre_initcall(pl_sys_init);
