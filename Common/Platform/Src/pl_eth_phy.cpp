/**
 * @file    pl_eth_phy.cpp
 * @brief   内置 PHY 的 SMI 访问、上电/自协商与链路状态轮询
 *
 * pl_eth.c 的职责拆分文件（PHY/SMI/链路）；跨文件接口见 pl_eth_internal.h。
 * 详见 docs/02_HAL_BSP接口设计.md §6.1
 */

#include "pl_eth_internal.h"

#include <cstdint>
#include <stddef.h>

#include "ch32v4x7.h"
#include "hal_log.hpp"
#include "hal_tick.hpp"

/* MACMIIAR：SMI 管理接口 */
#define ETH_MACMIIAR_MB            (0x00000001U)   /* MII busy */
#define ETH_MACMIIAR_MW            (0x00000002U)   /* MII write */
#define ETH_MACMIIAR_PA_MASK       (0x0000F800U)
#define ETH_MACMIIAR_MR_MASK       (0x000007C0U)

/* 内置 PHY 寄存器（页面 0 与状态页，见 EVT ch32v4x7_eth.h §PHY） */
#define PHY_ADDR                   (0x01U)
#define PHY_REG_BCR                (0x00U)         /* 基本控制 */
#define PHY_REG_BSR                (0x01U)         /* 基本状态 */
#define PHY_REG_ID1                (0x02U)         /* PHY 标识 1（预期 0x7371） */
#define PHY_REG_ID2                (0x03U)         /* PHY 标识 2（预期 0x9011） */
#define PHY_REG_STATUS             (0x1AU)         /* 内置 PHY 状态（速率/双工） */
#define PHY_REG_INTERRUPT_IND      (0x1EU)         /* 中断指示：读即清 PHY 中断状态 */
#define PHY_PAG_SEL                (0x1FU)         /* 页选择寄存器 */
#define PHY_REG_PAGE0              (0x00U)
#define PHY_REG_PAGE7              (0x07U)         /* LED/中断配置页 */
#define PHY_LED_CTRL               (0x15U)         /* page7：LED 控制 */
#define PHY_INTERRUPT_MASK         (0x13U)         /* page7：中断屏蔽/LED 使能 */
#define PHY_BCR_RESET              (0x8000U)
/* 软复位后 BCR 保持复位默认 0x3100（ANEN+速率+双工位），与官方驱动一致不再改写 */
#define PHY_BSR_ANCOMPLETE         (0x0020U)
#define PHY_BSR_LINKED             (0x0004U)
#define PHY_BSR_INVALID            (0xFFFFU)       /* SMI 超时的读回值，不是合法状态 */
#define PHY_STATUS_SPEED100        (0x0008U)
#define PHY_STATUS_FULLDUPLEX      (0x0002U)
/* page7 LED/中断位（照抄官方 eth_driver.c PHY_LEDCfg 语义） */
#define PHY_LED_CTRL_MODE          ((uint16_t)0x0060U)    /* LED 模式：官方 |= 3<<5 */
#define PHY_INT_MASK_LED_INV_DIS   ((uint16_t)0x0020U)    /* 官方 &= ~(1<<5) */
#define PHY_INT_MASK_LED_ENABLE    ((uint16_t)0x0200U)    /* 官方 |= 1<<9（led_enable） */

/* MAC 私有 PHY_CR（只写，读回恒 0）：bit30 = Powerdown（1=掉电）、bit31 = Rstn
   （1=释放复位）。上电必须两相整字写入：先 0x00000000（上电+复位保持）、延时、
   再 0x80000000（释放复位），与官方 EVT 驱动一致。 */
#define PHY_CR_RESET_RELEASE       (0x80000000U)

#define PHY_MII_TIMEOUT_LOOPS      (0x0004FFFFU)   /* 与 EVT PHY_WRITE_TO 同量级 */
#define PHY_RESET_SETTLE_MS        (50U)           /* 软复位后盲等（官方从不读复位位：
                                                     实测 200MHz 下复位位读回长期为 1
                                                     的假象，轮询等待会误判失败） */
#define PHY_ID1_EXPECTED           (0x7371U)       /* WCH 内置 PHY 标识 1 */
#define PHY_ID2_EXPECTED           (0x9011U)       /* WCH 内置 PHY 标识 2 */
#define PHY_POWER_UP_DELAY_MS      (2U)            /* PHY_CR 上电后到 SMI 可用 */
#define PHY_AN_WAIT_MS             (2200U)         /* 自协商完成等待；超时不阻断 setup */

/* PHY 状态轮询最小间隔。实测：本内置 PHY 的 AN 需要 1.4~2s 完成；1kHz 连续 SMI
   读 BSR/清中断会阻断 AN 推进（BSR 停在 0x7849、ANLPAR 停在 0x0001），5Hz 实测
   AN 正常完成（官方 WCHNET 的 ETH_PHYLink 轮询约 1Hz）。故 PHY 状态轮询统一
   节流到 5Hz：phy_init 的 AN 等待、pl_eth_start 的 3s 等待、pl_eth_poll_link
   的周期轮询都用这个间隔。 */
#define LINK_POLL_PERIOD_MS        (200U)

static uint32_t s_last_link_poll_ms = 0U;   /* 上次 PHY 状态轮询时刻（节流用） */
static uint32_t s_phy_invalid = 0U;         /* 连续 SMI 0xFFFF 次数（健康检查用） */

/* 事务基值：CR 固定 HCLK/102（200MHz → 1.96MHz，≤2.5MHz MII 上限） */
static uint32_t smi_base(uint16_t reg)
{
    return ETH_MACMIIAR_CR_DIV102 |
           (((uint32_t)PHY_ADDR << 11) & ETH_MACMIIAR_PA_MASK) |
           (((uint32_t)reg << 6) & ETH_MACMIIAR_MR_MASK);
}

static bool smi_wait_done(void)
{
    uint32_t timeout = 0U;

    while (((ETH->MACMIIAR & ETH_MACMIIAR_MB) != 0U) && (timeout < PHY_MII_TIMEOUT_LOOPS)) {
        timeout++;
    }

    return (timeout < PHY_MII_TIMEOUT_LOOPS);
}

static uint16_t phy_read(uint16_t reg)
{
    ETH->MACMIIAR = smi_base(reg) | ETH_MACMIIAR_MB;
    if (!smi_wait_done()) {
        return PHY_BSR_INVALID;
    }

    return (uint16_t)ETH->MACMIIDR;
}

/* 先写 MACMIIDR 装数据，再写 MACMIIAR（含 MB）启动：置 MB 的写操作立即发起 SMI
   帧，数据必须先就位，否则 PHY 收到的是上一次的残值。 */
static bool phy_write(uint16_t reg, uint16_t value)
{
    ETH->MACMIIDR = (uint32_t)value;
    ETH->MACMIIAR = smi_base(reg) | ETH_MACMIIAR_MW | ETH_MACMIIAR_MB;

    return smi_wait_done();
}

/* PHY 状态轮询节流：距上次 read_link 不足 LINK_POLL_PERIOD_MS 时返回 false
   （理由见 LINK_POLL_PERIOD_MS 注释）。 */
bool pl_eth_phy_poll_due(void)
{
    uint32_t now = hal::Tick::ms();

    if ((int32_t)(now - s_last_link_poll_ms) < (int32_t)LINK_POLL_PERIOD_MS) {
        return false;
    }
    s_last_link_poll_ms = now;
    return true;
}

pl_eth_link_t pl_eth_phy_read_link(void)
{
    uint16_t bsr = phy_read(PHY_REG_BSR);
    uint16_t stat = 0U;

    if (bsr == PHY_BSR_INVALID) {
        if (s_phy_invalid < 0xFFFFFFFFU) {
            s_phy_invalid++;
        }
        return PL_ETH_LINK_DOWN;    /* SMI 无响应（PHY 无时钟/掉电），不能当 link+AN 完成 */
    }
    s_phy_invalid = 0U;

    if ((bsr & (PHY_BSR_LINKED | PHY_BSR_ANCOMPLETE)) != (PHY_BSR_LINKED | PHY_BSR_ANCOMPLETE)) {
        return PL_ETH_LINK_DOWN;
    }

    stat = phy_read(PHY_REG_STATUS);
    if ((stat & PHY_STATUS_SPEED100) != 0U) {
        return ((stat & PHY_STATUS_FULLDUPLEX) != 0U) ? PL_ETH_LINK_100M_FD : PL_ETH_LINK_100M_HD;
    }
    return ((stat & PHY_STATUS_FULLDUPLEX) != 0U) ? PL_ETH_LINK_10M_FD : PL_ETH_LINK_10M_HD;
}

bool pl_eth_phy_smi_ok(void)
{
    return (s_phy_invalid < 3U);
}

/* 分段 PHY 初始化状态机：把原先 2ms+2ms+50ms 的盲等拆成跨 tick 的步骤，
   供 NetAO 的 RESTARTING 状态在 10ms RTC 内推进；不等待自协商。 */
enum class PhyInitState : std::uint8_t {
    Idle = 0,
    PowerDown,
    PowerUp,
    ResetAssert,
    ResetSettle,
    CheckId,
    LedCfg,
    IrqClear,
    Done,
    Error,
};

static PhyInitState s_pi_state = PhyInitState::Idle;
static std::uint32_t s_pi_deadline_ms = 0U;

void pl_eth_phy_init_begin(void)
{
    s_phy_invalid = 0U;
    s_pi_state = PhyInitState::PowerDown;
    s_pi_deadline_ms = 0U;
}

int pl_eth_phy_init_step(void)
{
    const std::uint32_t now = hal::Tick::ms();

    switch (s_pi_state) {
        case PhyInitState::Idle:
            pl_eth_phy_init_begin();
            return 0;
        case PhyInitState::PowerDown:
            ETH->PHY_CR = 0x00000000U;
            s_pi_deadline_ms = now + PHY_POWER_UP_DELAY_MS;
            s_pi_state = PhyInitState::PowerUp;
            return 0;
        case PhyInitState::PowerUp:
            if ((std::int32_t)(now - s_pi_deadline_ms) < 0) {
                return 0;
            }
            ETH->PHY_CR = PHY_CR_RESET_RELEASE;
            s_pi_deadline_ms = now + PHY_POWER_UP_DELAY_MS;
            s_pi_state = PhyInitState::ResetAssert;
            return 0;
        case PhyInitState::ResetAssert:
            if ((std::int32_t)(now - s_pi_deadline_ms) < 0) {
                return 0;
            }
            (void)phy_write(PHY_REG_BCR, PHY_BCR_RESET);
            s_pi_deadline_ms = now + PHY_RESET_SETTLE_MS;
            s_pi_state = PhyInitState::ResetSettle;
            return 0;
        case PhyInitState::ResetSettle: {
            if ((std::int32_t)(now - s_pi_deadline_ms) < 0) {
                return 0;
            }
            if ((phy_read(PHY_REG_ID1) != PHY_ID1_EXPECTED) ||
                (phy_read(PHY_REG_ID2) != PHY_ID2_EXPECTED)) {
                hal::Log::write(hal::Log::Level::Err, "eth", "PHY no response");
                s_pi_state = PhyInitState::Error;
                return -1;
            }
            const std::uint16_t bcr = phy_read(PHY_REG_BCR);

            hal::Log::write(hal::Log::Level::Info, "eth", "phy id %04x:%04x bcr %04x",
                   phy_read(PHY_REG_ID1), phy_read(PHY_REG_ID2), bcr);
            s_pi_state = PhyInitState::LedCfg;
            return 0;
        }
        case PhyInitState::LedCfg: {
            uint16_t v = 0U;

            (void)phy_write(PHY_PAG_SEL, PHY_REG_PAGE7);
            v = phy_read(PHY_LED_CTRL);
            (void)phy_write(PHY_LED_CTRL, (uint16_t)(v | PHY_LED_CTRL_MODE));
            v = phy_read(PHY_INTERRUPT_MASK);
            (void)phy_write(PHY_INTERRUPT_MASK,
                            (uint16_t)((v & ~PHY_INT_MASK_LED_INV_DIS) | PHY_INT_MASK_LED_ENABLE));
            (void)phy_write(PHY_PAG_SEL, PHY_REG_PAGE0);
            s_pi_state = PhyInitState::IrqClear;
            return 0;
        }
        case PhyInitState::IrqClear:
            (void)phy_write(PHY_PAG_SEL, PHY_REG_PAGE0);
            (void)phy_read(PHY_REG_INTERRUPT_IND);
            s_pi_state = PhyInitState::Done;
            return 1;
        case PhyInitState::Done:
            return 1;
        case PhyInitState::Error:
        default:
            return -1;
    }
}

/* 内置 PHY 阻塞版初始化：分段状态机 + 自协商等待；供 pl_eth_setup 使用。 */
err_t pl_eth_phy_init(void)
{
    uint32_t waited = 0U;
    uint16_t bsr = PHY_BSR_INVALID;
    int step = 0;

    pl_eth_phy_init_begin();
    while ((step = pl_eth_phy_init_step()) == 0) {
        hal::Tick::delay_ms(1U);
    }
    if (step < 0) {
        return ERR_IO;
    }

    /* 自协商完成等待：无网线/对端时不会完成，但它不是 setup 的失败条件 ——
       MAC 先跑起来，链路由 pl_eth_poll_link() 持续轮询，插线后可自动恢复。
       按 LINK_POLL_PERIOD_MS 步进读 BSR：高频（1kHz）读会阻断 AN 推进。 */
    for (waited = 0U; waited < PHY_AN_WAIT_MS; waited += LINK_POLL_PERIOD_MS) {
        bsr = phy_read(PHY_REG_BSR);
        if ((bsr & PHY_BSR_ANCOMPLETE) != 0U) {
            hal::Log::write(hal::Log::Level::Info, "eth", "an complete bsr %04x", bsr);
            break;
        }
        hal::Tick::delay_ms(LINK_POLL_PERIOD_MS);
    }
    if (waited >= PHY_AN_WAIT_MS) {
        hal::Log::write(hal::Log::Level::Warn, "eth", "an pending bsr %04x (no link?)", bsr);
    }

    return ERR_OK;
}

void pl_eth_poll_link(void)
{
    pl_eth_link_t link = PL_ETH_LINK_DOWN;

    if (!pl_eth_state_setup_done()) {
        return;                 /* MAC 时钟未使能（HSE 失效），不访问 PHY */
    }

    /* 节流到 5Hz：1kHz 高频 SMI 读 BSR/清中断会阻断 AN 推进（见 LINK_POLL_PERIOD_MS） */
    if (!pl_eth_phy_poll_due()) {
        return;
    }

    link = pl_eth_phy_read_link();

    /* 官方 ETH_PHYLink 惯例：每次轮询「写 page0 → 读 0x1E」清 PHY 中断状态，
       与 pl_eth_phy_init 的清中断同理由（挂起中断会阻塞自协商推进）。 */
    (void)phy_write(PHY_PAG_SEL, PHY_REG_PAGE0);
    (void)phy_read(PHY_REG_INTERRUPT_IND);

    if (link == pl_eth_state_link()) {
        return;
    }

    pl_eth_state_set_link(link);
    pl_eth_state_notify_link(link);
}
