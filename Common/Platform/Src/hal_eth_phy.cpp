/**
 * @file    hal_eth_phy.cpp
 * @brief   hal::EthPhy 实现：内置 PHY 的 SMI 访问、上电/软复位/自协商与链路状态
 *
 * 契约见 hal_eth_phy.hpp 文件头；跨类接口经 friend（EthMac）访问。
 * 详见 docs/②架构契约/②接口契约.md §6.1
 */

#include "hal_eth_phy.hpp"

#include <cstdint>
#include <stddef.h>

#include "ch32v4x7.h"
#include "hal_eth_mac.hpp"
#include "hal_log.hpp"
#include "hal_tick.hpp"

/* ---- chip access ----：MACMIIAR 与内置 PHY 寄存器（EVT ch32v4x7_eth.h §PHY） */
namespace
{

constexpr std::uint32_t k_mii_mb = 0x00000001U; /* MII busy */
constexpr std::uint32_t k_mii_mw = 0x00000002U; /* MII write */
constexpr std::uint32_t k_mii_pa_mask = 0x0000F800U;
constexpr std::uint32_t k_mii_mr_mask = 0x000007C0U;
constexpr std::uint32_t k_mii_cr_div102 = 0x00000010U; /* HCLK/102（200MHz → 1.96MHz） */

constexpr std::uint16_t k_phy_addr = 0x01U;
constexpr std::uint16_t k_reg_bcr = 0x00U;           /* 基本控制 */
constexpr std::uint16_t k_reg_bsr = 0x01U;           /* 基本状态 */
constexpr std::uint16_t k_reg_id1 = 0x02U;           /* PHY 标识 1（预期 0x7371） */
constexpr std::uint16_t k_reg_id2 = 0x03U;           /* PHY 标识 2（预期 0x9011） */
constexpr std::uint16_t k_reg_status = 0x1AU;        /* 内置 PHY 状态（速率/双工） */
constexpr std::uint16_t k_reg_interrupt_ind = 0x1EU; /* 读即清 PHY 中断状态 */
constexpr std::uint16_t k_pag_sel = 0x1FU;           /* 页选择寄存器 */
constexpr std::uint16_t k_reg_page0 = 0x00U;
constexpr std::uint16_t k_reg_page7 = 0x07U;      /* LED/中断配置页 */
constexpr std::uint16_t k_led_ctrl = 0x15U;       /* page7：LED 控制 */
constexpr std::uint16_t k_interrupt_mask = 0x13U; /* page7：中断屏蔽/LED 使能 */

constexpr std::uint16_t k_bcr_reset = 0x8000U;
constexpr std::uint16_t k_bsr_ancomplete = 0x0020U;
constexpr std::uint16_t k_bsr_linked = 0x0004U;
constexpr std::uint16_t k_bsr_invalid = 0xFFFFU; /* SMI 超时的读回值 */
constexpr std::uint16_t k_status_speed100 = 0x0008U;
constexpr std::uint16_t k_status_fullduplex = 0x0002U;
/* page7 LED/中断位（照抄官方 eth_driver.c PHY_LEDCfg 语义） */
constexpr std::uint16_t k_led_ctrl_mode = 0x0060U;        /* LED 模式：官方 |= 3<<5 */
constexpr std::uint16_t k_int_mask_led_inv_dis = 0x0020U; /* 官方 &= ~(1<<5) */
constexpr std::uint16_t k_int_mask_led_enable = 0x0200U;  /* 官方 |= 1<<9（led_enable） */

/* MAC 私有 PHY_CR（只写，读回恒 0）：bit30 = Powerdown（1=掉电）、bit31 = Rstn
   （1=释放复位）。上电必须两相整字写入：先 0x00000000（上电+复位保持）、延时、
   再 0x80000000（释放复位），与官方 EVT 驱动一致。 */
constexpr std::uint32_t k_phy_cr_reset_release = 0x80000000U;

constexpr std::uint32_t k_mii_timeout_loops = 0x0004FFFFU; /* 与 EVT PHY_WRITE_TO 同量级 */
constexpr std::uint32_t k_reset_settle_ms = 50U;           /* 软复位后盲等（官方从不读复位位：
                                                    实测 200MHz 下复位位读回长期为 1
                                                    的假象，轮询等待会误判失败） */
constexpr std::uint16_t k_id1_expected = 0x7371U;          /* WCH 内置 PHY 标识 1 */
constexpr std::uint16_t k_id2_expected = 0x9011U;          /* WCH 内置 PHY 标识 2 */
constexpr std::uint32_t k_power_up_delay_ms = 2U;          /* PHY_CR 上电后到 SMI 可用 */

/* PHY 状态轮询最小间隔。实测：本内置 PHY 的 AN 需要 1.4~2s 完成；1kHz 连续 SMI
   读 BSR/清中断会阻断 AN 推进（BSR 停在 0x7849、ANLPAR 停在 0x0001），5Hz 实测
   AN 正常完成（官方 WCHNET 的 ETH_PHYLink 轮询约 1Hz）。故 PHY 状态轮询统一
   节流到 5Hz：PHY 初始化的 AN 等待、EthMac::start 的 3s 等待、EthMac::poll_link
   的周期轮询都用这个间隔。 */
constexpr std::uint32_t k_link_poll_period_ms = 200U;

/* 事务基值：CR 固定 HCLK/102（200MHz → 1.96MHz，≤2.5MHz MII 上限） */
std::uint32_t smi_base(std::uint16_t reg)
{
    return k_mii_cr_div102 | ((static_cast<std::uint32_t>(k_phy_addr) << 11) & k_mii_pa_mask) |
           ((static_cast<std::uint32_t>(reg) << 6) & k_mii_mr_mask);
}

bool smi_wait_done()
{
    std::uint32_t timeout = 0U;

    while (((ETH->MACMIIAR & k_mii_mb) != 0U) && (timeout < k_mii_timeout_loops))
    {
        timeout++;
    }

    return (timeout < k_mii_timeout_loops);
}

std::uint16_t phy_read(std::uint16_t reg)
{
    ETH->MACMIIAR = smi_base(reg) | k_mii_mb;
    if (!smi_wait_done())
    {
        return k_bsr_invalid;
    }

    return static_cast<std::uint16_t>(ETH->MACMIIDR);
}

/* 先写 MACMIIDR 装数据，再写 MACMIIAR（含 MB）启动：置 MB 的写操作立即发起 SMI
   帧，数据必须先就位，否则 PHY 收到的是上一次的残值。 */
bool phy_write(std::uint16_t reg, std::uint16_t value)
{
    ETH->MACMIIDR = static_cast<std::uint32_t>(value);
    ETH->MACMIIAR = smi_base(reg) | k_mii_mw | k_mii_mb;

    return smi_wait_done();
}

} // namespace

namespace hal
{

EthPhy &EthPhy::instance()
{
    static EthPhy s_inst;

    return s_inst;
}

std::uint32_t EthPhy::last_poll_ms_ = 0U;
std::uint32_t EthPhy::invalid_count_ = 0U;
EthPhy::ResetState EthPhy::reset_state_ = EthPhy::ResetState::Idle;
std::uint32_t EthPhy::reset_deadline_ms_ = 0U;

void EthPhy::init()
{
    /* 占位：无操作（无独立 initcall；首次配置由 EthMac::setup → reset 完成） */
}

void EthPhy::config_smi_clock()
{
    ETH->MACMIIAR = k_mii_cr_div102;
}

/* PHY 状态轮询节流：距上次 read_link_status 不足 k_link_poll_period_ms 时返回
   false（理由见 k_link_poll_period_ms 注释）。 */
bool EthPhy::poll_due()
{
    const std::uint32_t now = hal::Tick::ms();

    if (static_cast<std::int32_t>(now - last_poll_ms_) < static_cast<std::int32_t>(k_link_poll_period_ms))
    {
        return false;
    }
    last_poll_ms_ = now;
    return true;
}

EthPhy::LinkStatus EthPhy::read_link_status()
{
    const std::uint16_t bsr = phy_read(k_reg_bsr);
    std::uint16_t stat = 0U;

    if (bsr == k_bsr_invalid)
    {
        if (invalid_count_ < 0xFFFFFFFFU)
        {
            invalid_count_++;
        }
        return LinkStatus{LinkState::Down, false}; /* SMI 无响应（PHY 无时钟/掉电） */
    }
    invalid_count_ = 0U;

    if ((bsr & (k_bsr_linked | k_bsr_ancomplete)) != (k_bsr_linked | k_bsr_ancomplete))
    {
        return LinkStatus{LinkState::Down, false};
    }

    stat = phy_read(k_reg_status);
    if ((stat & k_status_speed100) != 0U)
    {
        return LinkStatus{LinkState::Up100, (stat & k_status_fullduplex) != 0U};
    }
    return LinkStatus{LinkState::Up10, (stat & k_status_fullduplex) != 0U};
}

bool EthPhy::read_link()
{
    return read_link_status().state != LinkState::Down;
}

bool EthPhy::smi_ok()
{
    return (invalid_count_ < 3U);
}

/* 分段复位状态机：把原先 2ms+2ms+50ms 的盲等拆成跨 tick 的步骤，
   供 NetAO 的 RESTARTING 状态在 10ms RTC 内推进；不等待自协商。 */
void EthPhy::reset_begin()
{
    invalid_count_ = 0U;
    reset_state_ = ResetState::PowerDown;
    reset_deadline_ms_ = 0U;
}

int EthPhy::reset_step()
{
    const std::uint32_t now = hal::Tick::ms();

    switch (reset_state_)
    {
    case ResetState::Idle:
        reset_begin();
        return 0;
    case ResetState::PowerDown:
        ETH->PHY_CR = 0x00000000U;
        reset_deadline_ms_ = now + k_power_up_delay_ms;
        reset_state_ = ResetState::PowerUp;
        return 0;
    case ResetState::PowerUp:
        if (static_cast<std::int32_t>(now - reset_deadline_ms_) < 0)
        {
            return 0;
        }
        ETH->PHY_CR = k_phy_cr_reset_release;
        reset_deadline_ms_ = now + k_power_up_delay_ms;
        reset_state_ = ResetState::ResetAssert;
        return 0;
    case ResetState::ResetAssert:
        if (static_cast<std::int32_t>(now - reset_deadline_ms_) < 0)
        {
            return 0;
        }
        (void)phy_write(k_reg_bcr, k_bcr_reset);
        reset_deadline_ms_ = now + k_reset_settle_ms;
        reset_state_ = ResetState::ResetSettle;
        return 0;
    case ResetState::ResetSettle:
    {
        if (static_cast<std::int32_t>(now - reset_deadline_ms_) < 0)
        {
            return 0;
        }
        if ((phy_read(k_reg_id1) != k_id1_expected) || (phy_read(k_reg_id2) != k_id2_expected))
        {
            hal::Log::write(hal::Log::Level::Err, "eth", "PHY no response");
            reset_state_ = ResetState::Error;
            return -1;
        }
        const std::uint16_t bcr = phy_read(k_reg_bcr);

        hal::Log::write(hal::Log::Level::Info, "eth", "phy id %04x:%04x bcr %04x", phy_read(k_reg_id1),
                        phy_read(k_reg_id2), bcr);
        reset_state_ = ResetState::LedCfg;
        return 0;
    }
    case ResetState::LedCfg:
    {
        std::uint16_t v = 0U;

        (void)phy_write(k_pag_sel, k_reg_page7);
        v = phy_read(k_led_ctrl);
        (void)phy_write(k_led_ctrl, static_cast<std::uint16_t>(v | k_led_ctrl_mode));
        v = phy_read(k_interrupt_mask);
        (void)phy_write(k_interrupt_mask,
                        static_cast<std::uint16_t>((v & ~k_int_mask_led_inv_dis) | k_int_mask_led_enable));
        (void)phy_write(k_pag_sel, k_reg_page0);
        reset_state_ = ResetState::IrqClear;
        return 0;
    }
    case ResetState::IrqClear:
        (void)phy_write(k_pag_sel, k_reg_page0);
        (void)phy_read(k_reg_interrupt_ind);
        reset_state_ = ResetState::Done;
        return 1;
    case ResetState::Done:
        return 1;
    case ResetState::Error:
    default:
        return -1;
    }
}

/* 阻塞版复位：分段状态机跑完（不做自协商等待）；供 EthMac::setup 使用。 */
err_t EthPhy::reset()
{
    int step = 0;

    reset_begin();
    while ((step = reset_step()) == 0)
    {
        hal::Tick::delay_ms(1U);
    }
    if (step < 0)
    {
        return ERR_IO;
    }

    return ERR_OK;
}

/* 自协商完成等待：无网线/对端时不会完成，但它不是 setup 的失败条件 ——
   MAC 先跑起来，链路由 EthMac::poll_link 持续轮询，插线后可自动恢复。
   按 k_link_poll_period_ms 步进读 BSR：高频（1kHz）读会阻断 AN 推进。 */
err_t EthPhy::negotiate(std::uint32_t timeout_ms)
{
    std::uint32_t waited = 0U;
    std::uint16_t bsr = k_bsr_invalid;

    for (waited = 0U; waited < timeout_ms; waited += k_link_poll_period_ms)
    {
        bsr = phy_read(k_reg_bsr);
        if ((bsr & k_bsr_ancomplete) != 0U)
        {
            hal::Log::write(hal::Log::Level::Info, "eth", "an complete bsr %04x", bsr);
            break;
        }
        hal::Tick::delay_ms(k_link_poll_period_ms);
    }
    if (waited >= timeout_ms)
    {
        hal::Log::write(hal::Log::Level::Warn, "eth", "an pending bsr %04x (no link?)", bsr);
    }

    return ERR_OK;
}

void EthPhy::clear_irq()
{
    (void)phy_write(k_pag_sel, k_reg_page0);
    (void)phy_read(k_reg_interrupt_ind);
}

} // namespace hal
