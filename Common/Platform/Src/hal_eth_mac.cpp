/**
 * @file    hal_eth_mac.cpp
 * @brief   hal::EthMac 实现（控制面）：时钟使能、MAC 配置、启停、分段重建、链路轮询
 *
 * 契约见 hal_eth_mac.hpp 文件头；收发/描述符/DMA/中断/健康检查在
 * hal_eth_mac_dma.cpp。PHY/SMI 在 hal_eth_phy.cpp（接口经 friend 访问）。
 * 寄存器语义以 WCH EVT ch32v4x7_eth.c/h 与 eth_driver.c 为准。
 * 详见 docs/②架构契约/②接口契约.md §6.1
 */

#include "hal_eth_mac.hpp"

#include <string.h>

#include "board_config.h"
#include "ch32v4x7.h"
#include "ch32v4x7_rcc.h"
#include "hal_eth_phy.hpp"
#include "hal_gpio.hpp"
#include "hal_irq.hpp"
#include "hal_log.hpp"
#include "hal_tick.hpp"
#include "initcall.h"

namespace hal
{
namespace
{

constexpr std::uint32_t k_link_start_timeout_ms = 3000U;
/* PHY 自协商完成等待上限：AN 实测需 1.4~2s；无网线时走满，但不是 setup 的
   失败条件——MAC 先跑起来，链路由周期轮询接管。 */
constexpr std::uint32_t k_phy_an_wait_ms = 2200U;

} // namespace

EthMac &EthMac::instance()
{
    static EthMac s_inst;

    return s_inst;
}

std::uint8_t EthMac::mac_[6];
LinkState EthMac::link_ = LinkState::Down;
bool EthMac::link_full_duplex_ = false;
LinkCb EthMac::link_cb_ = nullptr;
void *EthMac::link_cb_ctx_ = nullptr;
bool EthMac::setup_done_ = false;
bool EthMac::started_ = false;
EthMac::ClockState EthMac::clk_state_ = EthMac::ClockState::Idle;
std::uint32_t EthMac::clk_deadline_ms_ = 0U;
EthMac::RestartState EthMac::rs_state_ = EthMac::RestartState::Idle;
err_t EthMac::rs_err_ = ERR_OK;

/* ---- 链路状态访问（供 EthPhy 使用，所有权在本类） ---- */
bool EthMac::setup_done()
{
    return setup_done_;
}

LinkState EthMac::link()
{
    return link_;
}

void EthMac::apply_link_to_mac()
{
    std::uint32_t maccr = ETH->MACCR;

    maccr &= ~(k_maccr_dm | k_maccr_fes);
    if (link_ == LinkState::Up100)
    {
        maccr |= k_maccr_fes;
    }
    if (link_full_duplex_)
    {
        maccr |= k_maccr_dm;
    }
    ETH->MACCR = maccr;
}

void EthMac::set_link(LinkState link, bool full_duplex)
{
    link_ = link;
    link_full_duplex_ = full_duplex;
    apply_link_to_mac();
}

void EthMac::notify_link(LinkState link)
{
    if (link_cb_ != nullptr)
    {
        link_cb_(link, link_cb_ctx_);
    }
}

/* ---- 时钟使能（分段状态机，供 setup/restart 共用） ---- */
void EthMac::clocks_begin()
{
    clk_state_ = ClockState::Idle;
    clk_deadline_ms_ = 0U;
}

/* 分段时钟使能：HSE 就绪、ETHPLL 关/开/锁定、MAC 时钟与 LED 复用脚。
   返回 1=完成，0=进行中，-1=超时。 */
int EthMac::clocks_step()
{
    const std::uint32_t now = hal::Tick::ms();

    switch (clk_state_)
    {
    case ClockState::Idle:
        /* 内置 PHY 以 HSE 为参考时钟；HSE 已由 hal::ClockTree::init 使能，这里幂等确认。 */
        RCC->CTLR |= RCC_HSEON;
        clk_deadline_ms_ = now + 100U;
        clk_state_ = ClockState::HseCheck;
        return 0;
    case ClockState::HseCheck:
        if ((RCC->CTLR & RCC_HSERDY) != 0U)
        {
            clk_state_ = ClockState::PllOff;
            return 0;
        }
        if (static_cast<std::int32_t>(now - clk_deadline_ms_) >= 0)
        {
            hal::Log::write(hal::Log::Level::Warn, "eth", "HSE not ready (timeout), skip MAC/PHY bring-up");
            clk_state_ = ClockState::Error;
            return -1;
        }
        return 0;
    case ClockState::PllOff:
        /* ETHPLL 只能由 HSE 驱动；重建前先关一次并等 RDY 清零（首次为空操作）。 */
        RCC->CTLR &= ~RCC_ETHPLLON;
        clk_deadline_ms_ = now + 100U;
        clk_state_ = ClockState::PllOffWait;
        return 0;
    case ClockState::PllOffWait:
        if ((RCC->CTLR & RCC_ETHPLLRDY) == 0U)
        {
            clk_state_ = ClockState::PllOn;
            return 0;
        }
        if (static_cast<std::int32_t>(now - clk_deadline_ms_) >= 0)
        {
            hal::Log::write(hal::Log::Level::Warn, "eth", "ETHPLL off timeout, skip MAC/PHY bring-up");
            clk_state_ = ClockState::Error;
            return -1;
        }
        return 0;
    case ClockState::PllOn:
        RCC->CTLR |= RCC_ETHPLLON;
        clk_deadline_ms_ = now + 100U;
        clk_state_ = ClockState::PllOnWait;
        return 0;
    case ClockState::PllOnWait:
        if ((RCC->CTLR & RCC_ETHPLLRDY) != 0U)
        {
            clk_state_ = ClockState::Gpio;
            return 0;
        }
        if (static_cast<std::int32_t>(now - clk_deadline_ms_) >= 0)
        {
            hal::Log::write(hal::Log::Level::Warn, "eth", "ETHPLL not ready (timeout), skip MAC/PHY bring-up");
            clk_state_ = ClockState::Error;
            return -1;
        }
        return 0;
    case ClockState::Gpio:
        /* ETH MAC 时钟在 AHB 总线（HBPCENR bit14）；MDI 为 PHY 专用模拟脚。 */
        RCC->HBPCENR |= RCC_HBPeriph_ETH_MAC;

#if (BOARD_ETH_LED_AF == 1)
        /* 链路灯 LED0/LED1：默认映射 RM=0 是本板走线所在的 PE8/PE9（数据手册表
               2-3-13）；RM=1 会改到 PD14/PD15（板上没接灯）。清 RM 并把两脚配成复用
               推挽（CFGHR nibble=0xB）；CFGHR 复位默认 0x4=浮空输入，不配则灯不亮。 */
        RCC->PB2PCENR |= RCC_PB2Periph_GPIOE | RCC_PB2Periph_AFIO;
        AFIO->PCFR1 &= ~AFIO_PCFR1_ETHPHY_LED_REMAP;
        (void)hal::Gpio<4U, 8U>::configure(hal::GpioMode::AfPP);
        (void)hal::Gpio<4U, 9U>::configure(hal::GpioMode::AfPP);
#endif
        clk_state_ = ClockState::Done;
        return 1;
    case ClockState::Done:
        return 1;
    case ClockState::Error:
    default:
        return -1;
    }
}

/* 阻塞版时钟使能：供 setup 的首次初始化使用。 */
err_t EthMac::clocks_on()
{
    int step = 0;

    clocks_begin();
    while ((step = clocks_step()) == 0)
    {
        hal::Tick::delay_ms(1U);
    }

    return (step > 0) ? ERR_OK : ERR_IO;
}

/* MAC 地址：以太网字节序写入 MACA0H/L（EVT 布局）。 */
void EthMac::write_mac()
{
    ETH->MACA0HR = (static_cast<std::uint32_t>(mac_[5]) << 8) | static_cast<std::uint32_t>(mac_[4]);
    ETH->MACA0LR = static_cast<std::uint32_t>(mac_[0]) | (static_cast<std::uint32_t>(mac_[1]) << 8) |
                   (static_cast<std::uint32_t>(mac_[2]) << 16) | (static_cast<std::uint32_t>(mac_[3]) << 24);
}

void EthMac::hw_reset()
{
    std::uint32_t timeout = 0U;

    /* MAC 软件复位并等待完成 */
    ETH->DMABMR |= k_dmabmr_sr;
    while (((ETH->DMABMR & k_dmabmr_sr) != 0U) && (timeout < 100000U))
    {
        timeout++;
    }

    /* MAC 寄存器初值与官方 ETH_RegInit 逐项一致（全部选项取 Disable 枚举值 0），
       MACCR 写 0x00000000：看门狗/jabber 使能、IFG=96bit、无 pad/CRC 剥离
       （APCS=0，帧一律带 FCS 与填充，收包侧统一减 4）、无校验和卸载、无回环；
       速率/双工位待 link up 后按 PHY 结果置位。 */
    ETH->MACCR = 0U;
    /* 过滤：广播通过、单播/组播完美过滤、控制帧全部过滤 */
    ETH->MACFFR = k_macffr_pcf_blockall;
    ETH->MACHTHR = 0U;
    ETH->MACHTLR = 0U;
    ETH->MACFCR = 0U;
    ETH->MACVLANTR = 0U;
    /* MMC 计数中断屏蔽（EVT 默认） */
    ETH->MMCTIMR = k_mmctimr_tgfm;
    ETH->MMCRIMR = k_mmcrir_rgufm | k_mmcrir_rfcem;
    /* SMI 时钟：HCLK/102（200MHz → 1.96MHz） */
    EthPhy::instance().config_smi_clock();
}

void EthMac::init()
{
    /* initcall 占位：无操作，配置由 setup() 完成 */
}

err_t EthMac::setup(const std::uint8_t mac[6])
{
    err_t err = ERR_OK;

    if (mac == nullptr)
    {
        return ERR_PARAM;
    }
    if (setup_done_)
    {
        return ERR_OK;
    }

    rx_rbu_irq_ = false;
    dma_fatal_ = false;
    rx_progress_ = 0U;
    rx_progress_last_ = 0U;
    tx_stall_since_ = 0U;
    rx_stall_since_ = 0U;

    (void)memcpy(mac_, mac, sizeof(mac_));

    err = clocks_on();
    if (err != ERR_OK)
    {
        return err;
    }
    hw_reset();

    write_mac();

    /* 内置 PHY 上电、软复位与自协商 */
    err = EthPhy::instance().reset();
    if (err != ERR_OK)
    {
        return err;
    }
    err = EthPhy::instance().negotiate(k_phy_an_wait_ms);
    if (err != ERR_OK)
    {
        return err;
    }

    desc_ring_init();

    /* DMA 总线模式：独立 PBL 32 拍（收发同）、DSL=0 描述符连续 */
    ETH->DMABMR = k_dmabmr_usp | k_dmabmr_rdp_32beat | k_dmabmr_pbl_32beat;

    setup_done_ = true;
    return ERR_OK;
}

err_t EthMac::start()
{
    std::uint32_t t0 = 0U;

    if (!setup_done_)
    {
        return ERR_STATE;
    }
    if (started_)
    {
        return ERR_OK;
    }

    (void)dma_start();
    started_ = true;

    /* 等待链路建立：3s 超时返回 ERR_TIMEOUT，MAC 保持运行供插线恢复。
       按 5Hz 节流读 BSR（高频读会阻断 AN 推进）。 */
    t0 = hal::Tick::ms();
    while (static_cast<std::int32_t>(hal::Tick::ms() - t0) < static_cast<std::int32_t>(k_link_start_timeout_ms))
    {
        if (!EthPhy::instance().poll_due())
        {
            hal::Tick::delay_ms(10U);
            continue;
        }
        const EthPhy::LinkStatus st = EthPhy::instance().read_link_status();
        if (st.state != LinkState::Down)
        {
            set_link(st.state, st.full_duplex);
            return ERR_OK;
        }
        hal::Tick::delay_ms(10U);
    }

    set_link(LinkState::Down, false);
    return ERR_TIMEOUT;
}

err_t EthMac::stop()
{
    if (!started_)
    {
        return ERR_OK;
    }

    (void)hal::Irq::disable_irq(static_cast<std::uint16_t>(ETH_IRQn));
    ETH->DMAOMR &= ~(k_dmaomr_st | k_dmaomr_sr);
    ETH->MACCR &= ~(k_maccr_te | k_maccr_re);
    ETH->DMAIER = 0U;
    started_ = false;

    return ERR_OK;
}

/* 分段重建状态机：停 DMA → HSE/PLL → MAC 复位 → 描述符 → PHY → DMA。
   每步只做一个硬件动作；PHY 自协商不在这里等待，链路由 poll_link() 随后发现。
   mac_ 在首次 setup 已保存，重启无需上层再给配置。 */
err_t EthMac::restart_begin()
{
    if ((rs_state_ != RestartState::Idle) && (rs_state_ != RestartState::Done) && (rs_state_ != RestartState::Error))
    {
        return ERR_STATE;
    }

    (void)stop();
    (void)hal::Irq::disable_irq(static_cast<std::uint16_t>(ETH_IRQn));
    started_ = false;
    setup_done_ = false;
    link_ = LinkState::Down;
    link_full_duplex_ = false;
    if (link_cb_ != nullptr)
    {
        link_cb_(LinkState::Down, link_cb_ctx_); /* 上层先把 netif 置 down，链路恢复后再 up */
    }

    rx_rbu_irq_ = false;
    dma_fatal_ = false;
    rx_progress_ = 0U;
    rx_progress_last_ = 0U;
    tx_stall_since_ = 0U;
    rx_stall_since_ = 0U;

    clocks_begin();
    rs_err_ = ERR_OK;
    rs_state_ = RestartState::Clocks;
    return ERR_OK;
}

err_t EthMac::restart_step()
{
    switch (rs_state_)
    {
    case RestartState::Idle:
        return ERR_STATE;
    case RestartState::Clocks:
    {
        const int r = clocks_step();

        if (r == 0)
        {
            return ERR_BUSY;
        }
        if (r < 0)
        {
            rs_err_ = ERR_IO;
            rs_state_ = RestartState::Error;
            return rs_err_;
        }
        rs_state_ = RestartState::HwReset;
        return ERR_BUSY;
    }
    case RestartState::HwReset:
        hw_reset();
        write_mac();
        rs_state_ = RestartState::Desc;
        return ERR_BUSY;
    case RestartState::Desc:
        desc_ring_init();
        ETH->DMABMR = k_dmabmr_usp | k_dmabmr_rdp_32beat | k_dmabmr_pbl_32beat;
        setup_done_ = true;
        EthPhy::instance().reset_begin();
        rs_state_ = RestartState::Phy;
        return ERR_BUSY;
    case RestartState::Phy:
    {
        const int r = EthPhy::instance().reset_step();

        if (r == 0)
        {
            return ERR_BUSY;
        }
        if (r < 0)
        {
            rs_err_ = ERR_IO;
            rs_state_ = RestartState::Error;
            return rs_err_;
        }
        rs_state_ = RestartState::DmaStart;
        return ERR_BUSY;
    }
    case RestartState::DmaStart:
        (void)dma_start();
        started_ = true;
        setup_done_ = true;
        hal::Log::write(hal::Log::Level::Info, "eth", "mac/phy restart ok");
        rs_state_ = RestartState::Done;
        return ERR_OK;
    case RestartState::Done:
        return ERR_OK;
    case RestartState::Error:
    default:
        return rs_err_;
    }
}

err_t EthMac::get_mac(std::uint8_t mac[6])
{
    if (mac == nullptr)
    {
        return ERR_PARAM;
    }

    (void)memcpy(mac, mac_, sizeof(mac_));
    return ERR_OK;
}

LinkState EthMac::link_state() const
{
    return link_;
}

std::uint32_t EthMac::link_mbps() const
{
    if (link_ == LinkState::Up100)
    {
        return 100U;
    }
    if (link_ == LinkState::Up10)
    {
        return 10U;
    }

    return 0U;
}

bool EthMac::link_full_duplex() const
{
    return link_full_duplex_;
}

void EthMac::set_link_cb(LinkCb cb, void *ctx)
{
    link_cb_ = cb;
    link_cb_ctx_ = ctx;
}

void EthMac::set_rx_ready_cb(RxReadyCb cb, void *ctx)
{
    rx_ready_cb_ = cb;
    rx_ready_ctx_ = ctx;
}

void EthMac::poll_link()
{
    if (!setup_done_)
    {
        return; /* MAC 时钟未使能（HSE 失效），不访问 PHY */
    }

    /* 节流到 5Hz：1kHz 高频 SMI 读 BSR/清中断会阻断 AN 推进（见 EthPhy） */
    if (!EthPhy::instance().poll_due())
    {
        return;
    }

    const EthPhy::LinkStatus st = EthPhy::instance().read_link_status();

    /* 官方 ETH_PHYLink 惯例：每次轮询「写 page0 → 读 0x1E」清 PHY 中断状态，
       与 PHY 初始化的清中断同理由（挂起中断会阻塞自协商推进）。 */
    EthPhy::instance().clear_irq();

    /* 双工也算变化（原 5 态枚举的 HD/FD 拆分）：变化才更新 MACCR 并通知上层 */
    if ((st.state == link_) && (st.full_duplex == link_full_duplex_))
    {
        return;
    }

    set_link(st.state, st.full_duplex);
    notify_link(st.state);
}

} // namespace hal

static void eth_mac_initcall(void)
{
    hal::EthMac::instance().init();
}

hw_pl_initcall(eth_mac_initcall);
