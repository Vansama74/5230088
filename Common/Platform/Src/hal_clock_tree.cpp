/**
 * @file    hal_clock_tree.cpp
 * @brief   hal::ClockTree 公开方法与编排（M12-c）；寄存器原语见 hal_clock_tree_impl.cpp
 *
 * 初始化形态：HsiOnly（Boot：SW=HSI → 关 PLL → 修 mux → 关 HSE）与
 * HsePll200（App/Recovery：EVT 顺序建立，失败兜底 HSI）。deinit/jump 采用
 * Boot 版救命序列（板上实证：跳转前必须把时钟稳定落到 HSI）。
 * M13 ① 类壳收归：形态/初始化/错误状态收归实例成员。
 * ISR 锁存豁免清单：无 ISR 写入成员；sig0_/sig1_ 被 ISR（TIM6 监测回调经
 * sig_matches）读取、仅任务上下文整写，保持原非 volatile 语义。
 */

#include "hal_clock_tree.hpp"

#include "ch32v4x7.h"
#include "ch32v4x7_rcc.h"
#include "hal_clock_tree_internal.h"
#include "hal_irq.hpp"
#include "hal_tick.hpp"

namespace hal
{

namespace
{

constexpr std::uint32_t k_uid_base = 0x1FFFF7E8U; /**< UID 基址按 CH32V307 惯例，待 RM 复核 */

} // namespace

ClockTree &ClockTree::instance()
{
    static ClockTree inst;
    return inst;
}

void ClockTree::init(Config cfg)
{
    if (initialized_)
    {
        return;
    }
    config_ = cfg;

    clock_detail::sdi_printf_enable();

    if (cfg == Config::HsiOnly)
    {
        /* Boot 只跑 HSI 20MHz，不建 HSE-PLL：HSE 晶振间歇停振（板上
           实证），Boot 每次在停振瞬间挂死；Boot 职责（决策/安装/跳转/UART 115200）
           在 20MHz 下完全够用。200MHz 由 App 建立。 */
        clock_detail::switch_hsi();
        clock_detail::pll_off_repair();
        RCC->CTLR &= ~RCC_HSEON; /* 不驱动不稳定的 HSE 晶振 */
        clock_detail::Access::cache_set_hsi();
        last_error_ = ERR_OK;
    }
    else
    {
        /* 阶段 1：HSE 提前起振（起振等待在 enter_hse_pll 内）；
           阶段 2：无论上电默认还是烧录残留（SW=PLL、PLLON=1），先落回 HSI。 */
        RCC->CTLR |= RCC_HSEON;
        clock_detail::switch_hsi();
        if (!clock_detail::enter_hse_pll())
        {
            clock_detail::force_hsi();
            last_error_ = ERR_IO;
            initialized_ = true;
            clock_detail::Access::sig_capture();
            return;
        }
        clock_detail::Access::cache_set_200();
        clock_detail::css_on(); /* HSE/PLL 已稳定，开启硬件级停振兜底 */
    }

    initialized_ = true;
    clock_detail::Access::sig_capture();
}

void ClockTree::deinit()
{
    RCC->PB2PCENR &= ~(RCC_PB2Periph_GPIOA | RCC_PB2Periph_GPIOB | RCC_PB2Periph_GPIOC | RCC_PB2Periph_GPIOD |
                       RCC_PB2Periph_GPIOE | RCC_PB2Periph_USART1 | RCC_PB2Periph_AFIO);
    RCC->PB1PCENR &= ~(RCC_PB1Periph_TIM6);
    RCC->CTLR &= ~RCC_CSSON;
    /* HSE 运行中停振后硬件兜底（PLL 切 HSI 源保持 ~180MHz）会短暂把持时钟：
       一次性 SW=HSI/关 PLL 会被硬件覆盖（SWS 被拉回 PLL）。跳转前必须把时钟
       稳定落到 HSI：循环「切 SW=HSI → 关 PLL → 修 mux」直到 SWS=HSI 且 PLLON=0
       稳定读回（板上实证：PLL 关掉后硬件不再把持）。 */
    for (std::uint32_t attempt = 0U; attempt < 8U; attempt++)
    {
        clock_detail::switch_hsi();
        clock_detail::pll_off_repair();
        clock_detail::Access::cache_set_hsi();
        if (((RCC->CFGR0 & RCC_SWS) == RCC_SWS_HSI) && ((RCC->CTLR & RCC_PLLON) == 0U))
        {
            break;
        }
    }
    RCC->CTLR &= ~RCC_HSEON;

    initialized_ = false;
    last_error_ = ERR_OK;
}

void ClockTree::reset()
{
    NVIC_SystemReset();
    for (;;)
    {
    }
}

void ClockTree::jump(std::uint32_t entry)
{
    /* 顺序（docs/②架构契约/③Flash分区与Bootloader.md §6.4）：关中断 → 清 PFIC
       IENR/IPRR → 停外设/时钟回 HSI → 冗余设 sp → fence.i → jr。 */
    hal::Irq::disable();
    __asm__ volatile("csrw mie, 0" : : : "memory");
    /* csrw mie 只清 MIE，PFIC 侧仍是 Boot 留下的 TIM6 等使能 + 挂起；App 一开
       MIE 挂起中断立即进 App 的 ISR，此时 .bss 未初始化（回调表为垃圾）→
       跳飞 → 反复重启（板上实证）。 */
    for (std::uint32_t i = 0U; i < 8U; i++)
    {
        PFIC->IRER[i] = 0xFFFFFFFFU;
        PFIC->IPRR[i] = 0xFFFFFFFFU;
    }
    deinit();

    __asm__ volatile("la sp, _eusrstack" : : : "memory");
    __asm__ volatile("fence.i\n"
                     "jr %0\n"
                     :
                     : "r"(entry)
                     : "memory");
    __builtin_unreachable();
}

ResetCause ClockTree::reset_cause()
{
    ResetCause cause{};
    const std::uint32_t raw = RCC->RSTSCKR;

    cause.raw = raw;
    cause.por = (raw & RCC_PORRSTF) != 0U;
    cause.pin = (raw & RCC_PINRSTF) != 0U;
    cause.iwdg = (raw & RCC_IWDGRSTF) != 0U;
    cause.soft = (raw & RCC_SFTRSTF) != 0U;
    cause.lowpower = (raw & RCC_LPWRRSTF) != 0U;

    return cause;
}

void ClockTree::uid(std::uint8_t out[12])
{
    const volatile std::uint32_t *uid = reinterpret_cast<const volatile std::uint32_t *>(k_uid_base);

    if (out == nullptr)
    {
        return;
    }

    for (std::uint32_t i = 0U; i < 3U; i++)
    {
        const std::uint32_t word = uid[i];
        out[4U * i] = static_cast<std::uint8_t>(word & 0xFFU);
        out[4U * i + 1U] = static_cast<std::uint8_t>((word >> 8) & 0xFFU);
        out[4U * i + 2U] = static_cast<std::uint8_t>((word >> 16) & 0xFFU);
        out[4U * i + 3U] = static_cast<std::uint8_t>((word >> 24) & 0xFFU);
    }
}

std::uint32_t ClockTree::hclk_hz() const
{
    return clock_detail::Access::cached_hclk();
}

std::uint32_t ClockTree::pclk_hz(Bus bus) const
{
    return clock_detail::Access::cached_pclk(bus);
}

err_t ClockTree::last_error() const
{
    return last_error_;
}

void ClockTree::set_last_error(err_t error)
{
    last_error_ = error;
}

bool ClockTree::initialized() const
{
    return initialized_;
}

ClockTree::Config ClockTree::config() const
{
    return config_;
}

bool ClockTree::css_enabled() const
{
    return (RCC->CTLR & RCC_CSSON) != 0U;
}

bool ClockTree::rebuild_hse_pll()
{
    /* 先离开 PLL 才能写 CFGR0.PLLSRC/PLLMULL；失败保持/落回 HSI 直连，
       由调用方（HseMonitor）安排下次退避重试（不死循环阻塞）。 */
    clock_detail::switch_hsi();
    if (!clock_detail::enter_hse_pll())
    {
        clock_detail::force_hsi();
        clock_detail::Access::sig_capture();
        last_error_ = ERR_IO;
        return false;
    }
    return true;
}

void ClockTree::apply_hse_pll_200()
{
    clock_detail::Access::cache_set_200();
    Tick::reconfig(); /* 时基与频率状态在同一次动作内对齐 */
    clock_detail::Access::sig_capture();
    if (config_ == Config::HsePll200)
    {
        /* 回到 HSE-PLL 后重新武装 CSS（幂等；Boot 的 HSI-only 形态不武装，
           其无停振恢复链，CSS 反复进 NMI 会卡死启动流程）。 */
        clock_detail::css_on();
    }
}

bool ClockTree::hse_start_and_wait()
{
    return clock_detail::hse_start_and_wait();
}

ClockTree::AdoptResult ClockTree::adopt_actual()
{
    /* 接受硬件当前实际时钟状态：解码频率、更新缓存与 TIM6 时基，不写 CFGR0/CTLR。
       状态非法时才做一次安全 HSI 直连切换（含关 PLL），随后按 20MHz 重配。 */
    std::uint32_t hclk = 0U;
    std::uint32_t pclk1 = 0U;
    std::uint32_t pclk2 = 0U;
    AdoptResult result{clock_detail::Access::cached_hclk(), false};

    result.hse_pll_healthy = clock_detail::hse_pll_healthy();
    if (!clock_detail::decode_hz(hclk, pclk1, pclk2))
    {
        clock_detail::force_hsi();
        result.hse_pll_healthy = false;
    }
    else
    {
        clock_detail::Access::cache_set(hclk, pclk1, pclk2);
    }
    Tick::reconfig();
    clock_detail::Access::sig_capture();

    return result;
}

bool ClockTree::hse_path_alive() const
{
    return clock_detail::hse_path_alive();
}

bool ClockTree::state_ok() const
{
    return clock_detail::state_ok();
}

bool ClockTree::sig_matches() const
{
    return clock_detail::Access::sig_matches();
}

bool ClockTree::sws_pll() const
{
    return clock_detail::sws_pll();
}

bool ClockTree::hse_pll_healthy() const
{
    return clock_detail::hse_pll_healthy();
}

} // namespace hal
