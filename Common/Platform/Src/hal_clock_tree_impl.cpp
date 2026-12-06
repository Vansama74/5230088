/**
 * @file    hal_clock_tree_impl.cpp
 * @brief   hal::ClockTree 寄存器原语与频率缓存（M12-c 自 pl_sys 机械迁移）
 *
 * 本文件是 pl_sys.cpp 时钟树寄存器层的逐段迁移：所有寄存器时序（SW/SWS、
 * PLLON/PLLRDY、Flash SCKMOD、HPRE、SYSPLL_GATE、CSSON）与现场实证的兜底
 * 顺序保持原样；频率缓存与 SystemCoreClock 同步在此维护。
 * M13 ① 类壳收归：频率缓存/签名收归 ClockTree 实例成员，经 Access 访问。
 * ISR 锁存豁免清单：无 ISR 写入成员；sig0_/sig1_ 被 ISR 读、仅 task 整写，
 * 保持原非 volatile 语义。
 */

#include "hal_clock_tree_internal.h"

#include "board_config.h"
#include "ch32v4x7.h"
#include "ch32v4x7_rcc.h"
#include "core_clk.h"
#include "hal_tick.hpp"

namespace hal
{

ClockTree::ClockTree() : hclk_hz_(CORE_HSI_HZ), pclk1_hz_(CORE_HSI_HZ), pclk2_hz_(CORE_HSI_HZ)
{
}

namespace clock_detail
{

namespace
{

constexpr std::uint32_t k_hse_startup_loop = 0x6000U; /* 同 EVT HSE_STARTUP_TIMEOUT（@20MHz≈15ms） */
constexpr std::uint32_t k_pll_startup_loop = 0x10000U;
constexpr std::uint32_t k_switch_loop = 0x4000U;     /**< SWS 切换等待：HSI 常开，数个周期完成 */
constexpr std::uint32_t k_hse_retry_wait_us = 5000U; /* 单次重试等 HSERDY 上限（实测 <5ms 起振） */
constexpr std::uint32_t k_flash_key1 = 0x45670123U;
constexpr std::uint32_t k_flash_key2 = 0xCDEF89ABU;
constexpr std::uint32_t k_flash_fast_lock = 0x00008080U; /**< FAST_LOCK | LOCK，见 EVT 时钟配置 */
constexpr std::uint32_t k_sdi_data0_addr = 0xE0000340U;  /**< 调试模块数据寄存器 0：SDI printf 通道 */
constexpr std::uint32_t k_sdi_settle_loops = 20000U;     /**< 使能后粗等数毫秒（HSI 20MHz） */

/** @brief HPRE[3:0] → 分频值（WCH 编码与 STM32 不同：0x8=/2 … 0xF=/512） */
constexpr std::uint16_t k_hpre_div[16] = {1U, 2U, 4U, 8U, 16U, 64U, 128U, 256U, 2U, 4U, 8U, 16U, 64U, 128U, 256U, 512U};
/** @brief PPRE1/PPRE2[2:0] → 分频值（0x4=/2 … 0x7=/16） */
constexpr std::uint16_t k_ppre_div[8] = {1U, 1U, 1U, 1U, 2U, 4U, 8U, 16U};
/** @brief PLLMULL[4:0] → 倍频×2（含半档）；锚点：编码 12=×16、编码 16=×18 */
constexpr std::uint16_t k_pll_mull_x2[32] = {
    16U, 18U, 20U, 22U, 24U, 25U, 26U, 27U, 28U, 29U, 30U, 31U, 32U, 33U, 34U, 35U,
    36U, 37U, 38U, 39U, 40U, 42U, 44U, 48U, 52U, 56U, 60U, 64U, 68U, 72U, 76U, 80U,
};

bool wait_set(volatile std::uint32_t *reg, std::uint32_t mask, std::uint32_t value, std::uint32_t loops)
{
    while (loops > 0U)
    {
        if ((*reg & mask) == value)
        {
            return true;
        }
        loops--;
    }
    return false;
}

} // namespace

ClockTree &Access::ctree()
{
    return ClockTree::instance();
}

std::uint32_t Access::cached_hclk()
{
    return ctree().hclk_hz_;
}

std::uint32_t Access::cached_pclk(Bus bus)
{
    switch (bus)
    {
    case Bus::Apb1:
        return ctree().pclk1_hz_;
    case Bus::Apb2:
        return ctree().pclk2_hz_;
    default:
        return 0U;
    }
}

void Access::cache_set_hsi()
{
    Access::cache_set(CORE_HSI_HZ, CORE_HSI_HZ, CORE_HSI_HZ);
}

void Access::cache_set_200()
{
    Access::cache_set(CORE_SYSCLK_HZ, CORE_SYSCLK_HZ, CORE_SYSCLK_HZ);
}

void Access::cache_set(std::uint32_t hclk, std::uint32_t pclk1, std::uint32_t pclk2)
{
    ClockTree &tree = ctree();

    tree.hclk_hz_ = hclk;
    tree.pclk1_hz_ = pclk1;
    tree.pclk2_hz_ = pclk2;
    SystemCoreClock = hclk;
}

void switch_hsi()
{
    /* 顺序必须是「先 SW=HSI 等 SWS，再关 PLL」：SYSCLK 还在 PLL 上时关 PLL 会立刻失钟。
       上电默认或烧录残留 SW=PLL 时都能安全落回 HSI。 */
    RCC->CFGR0 = (RCC->CFGR0 & ~RCC_SW) | RCC_SW_HSI;
    (void)wait_set(&RCC->CFGR0, RCC_SWS, RCC_SWS_HSI, k_switch_loop);
    RCC->CFGR0 &= ~(RCC_HPRE | RCC_PPRE1 | RCC_PPRE2);
    SystemCoreClock = CORE_HSI_HZ;
}

void pll_off_repair()
{
    /* CFGR0.PLLSRC/PLLMULL 在 PLLON=1 期间存在写保护（实测写不进去），
       必须先停 PLL 等 PLLRDY 清零再写；防止残留的 HSE 源在 PLL 再次使能时被选中。 */
    RCC->CTLR &= ~RCC_PLLON;
    (void)wait_set(&RCC->CTLR, RCC_PLLRDY, 0U, k_pll_startup_loop);
    RCC->CFGR0 &= ~RCC_PLLSRC;
    RCC->CFGR2 = (RCC->CFGR2 & ~RCC_SYSPLLSRC) | RCC_SYSPLLSRC_PLL;
}

void force_hsi()
{
    switch_hsi();
    pll_off_repair();
    Access::cache_set_hsi();
}

bool enter_hse_pll()
{
    /* EVT 顺序（与 init/恢复两条路径共用，保证寄存器顺序完全一致）：
       PLL 关断（解除 CFGR0 写保护）→ CFGR0/CFGR2 → 等 HSERDY → PLLON/PLLRDY
       → Flash SCKMOD=SYSPLL/2 → HPRE=÷2 → SYSPLL_GATE → SW=PLL/SWS 判定。 */
    pll_off_repair();

    RCC->CFGR0 &= ~(RCC_PLLSRC | RCC_PLLMULL);
    RCC->CFGR0 |= RCC_PLLSRC_HSE | RCC_PLLMULL16;
    RCC->CFGR2 &= ~(RCC_SYSPLLSRC | RCC_SYSPLLDIV);
    RCC->CFGR2 |= RCC_SYSPLLSRC_PLL | RCC_SYSPLLDIV1;
    (void)wait_set(&RCC->CFGR2, RCC_SYSPLLSRC, RCC_SYSPLLSRC_PLL, k_pll_startup_loop);

    /* 等 HSE 稳定（超时阈值按 HSI 20MHz 算，≈15ms） */
    if (!wait_set(&RCC->CTLR, RCC_HSERDY, RCC_HSERDY, k_hse_startup_loop))
    {
        return false;
    }

    /* 开 PLL 等锁定 */
    RCC->CTLR |= RCC_PLLON;
    if (!wait_set(&RCC->CTLR, RCC_PLLRDY, RCC_PLLRDY, k_pll_startup_loop))
    {
        return false;
    }

    /* Flash 取指时钟切 SYSPLL/2（200MHz），配后立即上锁。
       必须先于 HCLK 提升到 200MHz，否则 Flash 取指跟不上会挂死。 */
    FLASH->KEYR = k_flash_key1;
    FLASH->KEYR = k_flash_key2;
    FLASH->MODEKEYR = k_flash_key1;
    FLASH->MODEKEYR = k_flash_key2;
    FLASH->CTLR = (FLASH->CTLR & ~FLASH_CTLR_SCKMOD) | FLASH_CTLR_SCKMOD_Div2;
    FLASH->CTLR |= k_flash_fast_lock;

    /* 选 PLL 前恢复 HCLK 2 分频。若先 SW=PLL 再写 HPRE，HCLK 会瞬态
       冲到 400MHz（超 200MHz 上限），故提前到切换之前。 */
    RCC->CFGR0 |= RCC_HPRE_DIV2;

    /* SYSPLL 输出门控打开，再切 SYSCLK 到 PLL。
       SWS 判定必须用状态位 RCC_SWS_PLL（0x8），不是写入值 RCC_SW_PLL（0x2）。 */
    RCC->CFGR2 |= RCC_SYSPLL_GATE;
    RCC->CFGR0 = (RCC->CFGR0 & ~RCC_SW) | RCC_SW_PLL;
    return wait_set(&RCC->CFGR0, RCC_SWS, RCC_SWS_PLL, k_pll_startup_loop);
}

bool hse_start_and_wait()
{
    /* 失败清 HSEON，避免对死晶振持续驱动；等待用 Tick::delay_us：
       TIM6 已按当前实际频率重配，窗口受 ±10% 影响可忽略。 */
    std::uint32_t waited_us = 0U;

    RCC->CTLR |= RCC_HSEON;
    while (waited_us < k_hse_retry_wait_us)
    {
        if ((RCC->CTLR & RCC_HSERDY) != 0U)
        {
            return true;
        }
        Tick::delay_us(50U);
        waited_us += 50U;
    }
    RCC->CTLR &= ~RCC_HSEON;
    return false;
}

void css_on()
{
    /* RM §3.3.6：监测器由硬件按 HSERDY 门控（就绪才监测、关闭即停测），
       因此只在 HSE 稳定后调用；恢复流程里重写一次以覆盖硬件可能的清除动作。 */
    RCC->CTLR |= RCC_CSSON;
}

bool decode_hz(std::uint32_t &hclk, std::uint32_t &pclk1, std::uint32_t &pclk2)
{
    /* 现场关键点：HSE 失效后硬件把 PLLSRC 切到 HSI、PLLMULL 保持 18、SYSPLLDIV=2，
       HCLK 不分频 → 必须报 180MHz 而不是固件以为的 200MHz。 */
    const std::uint32_t cfgr0 = RCC->CFGR0;
    const std::uint32_t cfgr2 = RCC->CFGR2;
    std::uint32_t sysclk = 0U;
    std::uint32_t hpre = 0U;
    std::uint32_t ppre1 = 0U;
    std::uint32_t ppre2 = 0U;

    if (!state_ok())
    {
        return false;
    }

    if ((cfgr0 & RCC_SWS) == RCC_SWS_HSI)
    {
        sysclk = CORE_HSI_HZ;
    }
    else if ((cfgr0 & RCC_SWS) == RCC_SWS_HSE)
    {
        sysclk = CORE_HSE_HZ;
    }
    else
    {
        const std::uint32_t mull_x2 = k_pll_mull_x2[(cfgr0 & RCC_PLLMULL) >> 17];
        const std::uint32_t div = ((cfgr2 & RCC_SYSPLLDIV) >> 8) + 1U; /* 0..7 → ÷1..÷8 */
        const std::uint32_t pll_in = ((cfgr0 & RCC_PLLSRC) != 0U) ? CORE_HSE_HZ : CORE_HSI_HZ;

        if (mull_x2 == 0U)
        {
            return false;
        }
        /* (in/2)×mull_x2÷div：in 为 20/25MHz 偶数，先除 2 保证不溢出且无舍入 */
        sysclk = ((pll_in / 2U) * mull_x2) / div;
    }

    hpre = k_hpre_div[(cfgr0 & RCC_HPRE) >> 4];
    ppre1 = k_ppre_div[(cfgr0 & RCC_PPRE1) >> 8];
    ppre2 = k_ppre_div[(cfgr0 & RCC_PPRE2) >> 11];
    if ((hpre == 0U) || (ppre1 == 0U) || (ppre2 == 0U))
    {
        return false;
    }

    hclk = sysclk / hpre;
    pclk1 = hclk / ppre1;
    pclk2 = hclk / ppre2;
    return true;
}

void Access::sig_capture()
{
    /* 时钟树签名：CFGR0 时钟字段 + CFGR2 SYSPLL 字段 + CTLR 的 HSE/PLL 就绪位。
       两组位域互不重叠；这是变化检测，不追求唯一编码。 */
    ClockTree &tree = ctree();

    tree.sig0_ = RCC->CFGR0 & (RCC_SWS | RCC_HPRE | RCC_PPRE1 | RCC_PPRE2 | RCC_PLLSRC | RCC_PLLMULL);
    tree.sig1_ = (RCC->CFGR2 & (RCC_SYSPLLSRC | RCC_SYSPLLDIV | RCC_SYSPLL_GATE)) |
                 (RCC->CTLR & (RCC_PLLON | RCC_PLLRDY | RCC_HSEON | RCC_HSERDY));
}

bool Access::sig_matches()
{
    const ClockTree &tree = ctree();
    const std::uint32_t sig0 = RCC->CFGR0 & (RCC_SWS | RCC_HPRE | RCC_PPRE1 | RCC_PPRE2 | RCC_PLLSRC | RCC_PLLMULL);
    const std::uint32_t sig1 = (RCC->CFGR2 & (RCC_SYSPLLSRC | RCC_SYSPLLDIV | RCC_SYSPLL_GATE)) |
                               (RCC->CTLR & (RCC_PLLON | RCC_PLLRDY | RCC_HSEON | RCC_HSERDY));
    return (sig0 == tree.sig0_) && (sig1 == tree.sig1_);
}

bool state_ok()
{
    const std::uint32_t cfgr0 = RCC->CFGR0;
    const std::uint32_t ctlr = RCC->CTLR;
    const std::uint32_t cfgr2 = RCC->CFGR2;

    switch (cfgr0 & RCC_SWS)
    {
    case RCC_SWS_HSI:
        return true;
    case RCC_SWS_HSE:
        return (ctlr & RCC_HSERDY) != 0U;
    case RCC_SWS_PLL:
        if ((ctlr & (RCC_PLLON | RCC_PLLRDY)) != (RCC_PLLON | RCC_PLLRDY))
        {
            return false;
        }
        if (((cfgr2 & RCC_SYSPLL_GATE) == 0U) || ((cfgr2 & RCC_SYSPLLSRC) != RCC_SYSPLLSRC_PLL))
        {
            return false;
        }
        if ((cfgr0 & RCC_PLLSRC) != 0U)
        {
            return (ctlr & RCC_HSERDY) != 0U; /* PLL 输入为 HSE，必须真的就绪 */
        }
        return true;
    default:
        return false;
    }
}

bool hse_path_alive()
{
    /* 停振时硬件会同时清 HSEON 并切 PLL 输入，只判 HSERDY 会漏检。 */
    return ((RCC->CTLR & RCC_HSEON) != 0U) && ((RCC->CTLR & RCC_HSERDY) != 0U) && ((RCC->CFGR0 & RCC_PLLSRC) != 0U) &&
           ((RCC->CFGR2 & RCC_SYSPLLSRC) == RCC_SYSPLLSRC_PLL);
}

bool sws_pll()
{
    return (RCC->CFGR0 & RCC_SWS) == RCC_SWS_PLL;
}

bool hse_pll_healthy()
{
    return hse_path_alive() && sws_pll() && ((RCC->CFGR2 & RCC_SYSPLL_GATE) != 0U);
}

void sdi_printf_enable()
{
#if BOARD_SDI_PRINTF_ENABLE
    volatile std::uint32_t *data0 = reinterpret_cast<volatile std::uint32_t *>(k_sdi_data0_addr);

    *data0 = 0U;
    for (volatile std::uint32_t i = 0U; i < k_sdi_settle_loops; i++)
    {
    }
#endif
}

} // namespace clock_detail
} // namespace hal
