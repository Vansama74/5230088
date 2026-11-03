/**
 * @file    pl_eth.c
 * @brief   CH32V407 内置 MAC + 10M/100M PHY 驱动：时钟、PHY 自协商、描述符环、收发与链路
 *
 * 契约见 pl_eth.h 文件头；本文件实现契约 ①②③④。
 * 寄存器语义与初值以 WCH EVT ch32v4x7_eth.c/h（V1.0.1）与
 * EVT/EXAM/ETH/NetLib/eth_driver.c 为准（寄存器直接编程，不依赖标准外设库）。
 * 详见 docs/02_HAL_BSP接口设计.md §6.1
 */

#include "pl_eth.h"

#include <stddef.h>
#include <string.h>

#include "board_config.h"
#include "ch32v4x7.h"
#include "ch32v4x7_rcc.h"
#include "initcall.h"
#include "pl_gpio.h"
#include "pl_irq_internal.h"
#include "pl_log.h"
#include "pl_tick.h"

/* ---------------------------------------------------------------------------
 * 寄存器位定义（EVT ch32v4x7_eth.h 摘录，本文件私有）
 * ------------------------------------------------------------------------ */
/* MACMIIAR：SMI 管理接口 */
#define ETH_MACMIIAR_MB            (0x00000001U)   /* MII busy */
#define ETH_MACMIIAR_MW            (0x00000002U)   /* MII write */
#define ETH_MACMIIAR_CR_DIV102     (0x00000010U)   /* HCLK 150-200MHz */
#define ETH_MACMIIAR_PA_MASK       (0x0000F800U)
#define ETH_MACMIIAR_MR_MASK       (0x000007C0U)

/* MACCR：MAC 配置 */
#define ETH_MACCR_RE               (0x00000004U)   /* 接收使能 */
#define ETH_MACCR_TE               (0x00000008U)   /* 发送使能 */
#define ETH_MACCR_DM               (0x00000800U)   /* 全双工 */
#define ETH_MACCR_FES              (0x00004000U)   /* 100M */

/* MACFFR：帧过滤 */
#define ETH_MACFFR_PCF_BLOCKALL    (0x00000040U)   /* 控制帧全部过滤 */

/* MMCRIMR：MMC 计数中断屏蔽 */
#define ETH_MMCRIMR_RGUFM          (0x00020000U)
#define ETH_MMCRIMR_RFCEM          (0x00000020U)
#define ETH_MMCTIMR_TGFM           (0x00200000U)

/* DMABMR：DMA 总线模式 */
#define ETH_DMABMR_SR              (0x00000001U)   /* 软件复位 */
#define ETH_DMABMR_PBL_32BEAT      (0x00002000U)
#define ETH_DMABMR_RDP_32BEAT      (0x00400000U)
#define ETH_DMABMR_USP             (0x00800000U)   /* 独立 PBL */

/* DMAOMR：DMA 操作模式 */
#define ETH_DMAOMR_SR              (0x00000002U)   /* 接收启停 */
#define ETH_DMAOMR_FUGF            (0x00000040U)   /* 转发短好帧 */
#define ETH_DMAOMR_FEF             (0x00000080U)   /* 转发错误帧 */
#define ETH_DMAOMR_FTF             (0x00100000U)   /* 冲发送 FIFO */
#define ETH_DMAOMR_ST              (0x00002000U)   /* 发送启停 */
#define ETH_DMAOMR_TSF             (0x00200000U)   /* 发送 store-and-forward */

/* DMAIER / DMASR */
#define ETH_DMAIER_TIE             (0x00000001U)
#define ETH_DMAIER_RIE             (0x00000040U)
#define ETH_DMAIER_RBUIE           (0x00000080U)
#define ETH_DMAIER_AISE            (0x00008000U)
#define ETH_DMAIER_NISE            (0x00010000U)
#define ETH_DMA_FLAG_T             (0x00000001U)
#define ETH_DMA_FLAG_TBUS          (0x00000004U)
#define ETH_DMA_FLAG_R             (0x00000040U)
#define ETH_DMA_FLAG_RBU           (0x00000080U)
#define ETH_DMA_FLAG_AIS           (0x00008000U)
#define ETH_DMA_FLAG_NIS           (0x00010000U)

/* 描述符 */
#define ETH_DESC_OWN               (0x80000000U)   /* Status[31]：1=DMA 所有 */
#define ETH_DESC_TX_IC             (0x40000000U)   /* TX 完成中断 */
#define ETH_DESC_TX_LS             (0x20000000U)
#define ETH_DESC_TX_FS             (0x10000000U)
#define ETH_DESC_TX_TCH            (0x00100000U)   /* 第二地址链式 */
#define ETH_DESC_RX_ES             (0x00008000U)
#define ETH_DESC_RX_FS             (0x00000200U)
#define ETH_DESC_RX_LS             (0x00000100U)
#define ETH_DESC_RX_RCH            (0x00004000U)   /* ControlBufferSize：链式 */
#define ETH_DESC_RX_FL_MASK        (0x3FFF0000U)
#define ETH_DESC_RX_FL_SHIFT       (16U)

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
#define HSE_STARTUP_LOOP           (0x6000U)       /* 与 pl_sys.c HSE_STARTUP_LOOP 同值 */
#define ETHPLL_STARTUP_LOOP        (0x00100000U)   /* ETHPLL 锁定等待，@200MHz≈26ms */

#define LINK_START_TIMEOUT_MS      (3000U)
/* PHY 状态轮询最小间隔。实测：本内置 PHY 的 AN 需要 1.4~2s 完成；1kHz 连续 SMI
   读 BSR/清中断会阻断 AN 推进（BSR 停在 0x7849、ANLPAR 停在 0x0001），5Hz 实测
   AN 正常完成（官方 WCHNET 的 ETH_PHYLink 轮询约 1Hz）。故 PHY 状态轮询统一
   节流到 5Hz：phy_init 的 AN 等待、pl_eth_start 的 3s 等待、pl_eth_poll_link
   的周期轮询都用这个间隔。 */
#define LINK_POLL_PERIOD_MS        (200U)

typedef struct {
    volatile uint32_t status;               /**< 状态（含 own 位） */
    volatile uint32_t ctrl_buf_size;        /**< 长度控制（RX 含 RCH） */
    volatile uint32_t buf1_addr;            /**< 缓冲地址 */
    volatile uint32_t next_desc_addr;       /**< 下一描述符地址（链式） */
} eth_desc_t;

/* 描述符与缓冲：.bss 静态分配、4 字节对齐；数量按 board_config.h 固定 */
static __attribute__((aligned(4))) eth_desc_t s_rx_desc[BOARD_ETH_RX_DESC_COUNT];
static __attribute__((aligned(4))) eth_desc_t s_tx_desc[BOARD_ETH_TX_DESC_COUNT];
static __attribute__((aligned(4))) uint8_t s_rx_buf[BOARD_ETH_RX_DESC_COUNT][PL_ETH_FRAME_BUF_SIZE];
static __attribute__((aligned(4))) uint8_t s_tx_buf[BOARD_ETH_TX_DESC_COUNT][PL_ETH_FRAME_BUF_SIZE];

static uint8_t s_mac[6];
static pl_eth_link_t s_link = PL_ETH_LINK_DOWN;
static pl_eth_link_cb_t s_link_cb = NULL;
static bool s_setup_done = false;
static bool s_started = false;
static eth_desc_t *s_tx_cur = &s_tx_desc[0];
static eth_desc_t *s_rx_cur = &s_rx_desc[0];
static uint32_t s_last_link_poll_ms = 0U;   /* 上次 PHY 状态轮询时刻（节流用） */

/* 中断服务强符号（覆盖 startup_ch32v407.c 的 weak Default_Handler 别名）。
   必须带 interrupt("WCH-Interrupt-fast")：PFIC 以 VTF 跳转方式进入（不写 ra），
   该属性让编译器以 mret 结尾并保存恢复上下文，与 WCH EVT ch32v4x7_it.c 一致。 */
void ETH_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));
void ETH_WKUP_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));

/* ---------------------------------------------------------------------------
 * SMI（PHY 管理接口）
 * ------------------------------------------------------------------------ */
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

/* ---------------------------------------------------------------------------
 * 链路状态
 * ------------------------------------------------------------------------ */
/* PHY 状态轮询节流：距上次 read_link 不足 LINK_POLL_PERIOD_MS 时返回 false
   （理由见 LINK_POLL_PERIOD_MS 注释）。 */
static bool link_poll_due(void)
{
    uint32_t now = pl_tick_ms();

    if ((int32_t)(now - s_last_link_poll_ms) < (int32_t)LINK_POLL_PERIOD_MS) {
        return false;
    }
    s_last_link_poll_ms = now;
    return true;
}

static pl_eth_link_t read_link(void)
{
    uint16_t bsr = phy_read(PHY_REG_BSR);
    uint16_t stat = 0U;

    if (bsr == PHY_BSR_INVALID) {
        return PL_ETH_LINK_DOWN;    /* SMI 无响应（PHY 无时钟/掉电），不能当 link+AN 完成 */
    }

    if ((bsr & (PHY_BSR_LINKED | PHY_BSR_ANCOMPLETE)) != (PHY_BSR_LINKED | PHY_BSR_ANCOMPLETE)) {
        return PL_ETH_LINK_DOWN;
    }

    stat = phy_read(PHY_REG_STATUS);
    if ((stat & PHY_STATUS_SPEED100) != 0U) {
        return ((stat & PHY_STATUS_FULLDUPLEX) != 0U) ? PL_ETH_LINK_100M_FD : PL_ETH_LINK_100M_HD;
    }
    return ((stat & PHY_STATUS_FULLDUPLEX) != 0U) ? PL_ETH_LINK_10M_FD : PL_ETH_LINK_10M_HD;
}

static void apply_link_to_mac(void)
{
    uint32_t maccr = ETH->MACCR;

    maccr &= ~(ETH_MACCR_DM | ETH_MACCR_FES);
    if ((s_link == PL_ETH_LINK_100M_FD) || (s_link == PL_ETH_LINK_100M_HD)) {
        maccr |= ETH_MACCR_FES;
    }
    if ((s_link == PL_ETH_LINK_100M_FD) || (s_link == PL_ETH_LINK_10M_FD)) {
        maccr |= ETH_MACCR_DM;
    }
    ETH->MACCR = maccr;
}

/* ---------------------------------------------------------------------------
 * 初始化
 * ------------------------------------------------------------------------ */
static err_t eth_clocks_on(void)
{
    uint32_t loops = HSE_STARTUP_LOOP;

    /* 内置 PHY 以 HSE 为参考时钟；HSE 已被 pl_sys_init 使能，这里幂等确认。
       HSERDY 死等改为带超时（与 pl_sys_init 同量级）：晶振不起振时返回错误，
       由 pl_eth_setup 放弃 MAC/PHY 上电，主循环的 LED 心跳照常运行。 */
    RCC->CTLR |= RCC_HSEON;
    while (((RCC->CTLR & RCC_HSERDY) == 0U) && (loops > 0U)) {
        loops--;
    }
    if (loops == 0U) {
        pl_log(PL_LOG_WARN, "eth", "HSE not ready (timeout), skip MAC/PHY bring-up");
        return ERR_IO;
    }

    /* ETH PLL：OSC_IN(HSE) → ETH PLL → /5 → ETH PHY（数据手册图 1-3），内置 PHY
       无此时钟则 SMI 读回全 0/0xFFFF、自协商不可能工作。ETHPLL 只能由 HSE 驱动，
       放在 HSERDY 之后；HSE 失效期间 ETHPLL 失锁，重新使能前先关一次并等 RDY
       清零（首次初始化是空操作，重建网口时必需）；锁定超时按硬件故障处理。 */
    RCC->CTLR &= ~RCC_ETHPLLON;
    loops = ETHPLL_STARTUP_LOOP;
    while (((RCC->CTLR & RCC_ETHPLLRDY) != 0U) && (loops > 0U)) {
        loops--;
    }

    RCC->CTLR |= RCC_ETHPLLON;
    loops = ETHPLL_STARTUP_LOOP;
    while (((RCC->CTLR & RCC_ETHPLLRDY) == 0U) && (loops > 0U)) {
        loops--;
    }
    if (loops == 0U) {
        pl_log(PL_LOG_WARN, "eth", "ETHPLL not ready (timeout), skip MAC/PHY bring-up");
        return ERR_IO;
    }

    /* ETH MAC 时钟在 AHB 总线（HBPCENR bit14）；MDI 为 PHY 专用模拟脚，无需配置 */
    RCC->HBPCENR |= RCC_HBPeriph_ETH_MAC;

#if (BOARD_ETH_LED_AF == 1)
    /* 链路灯 LED0/LED1：默认映射 RM=0 是本板走线所在的 PE8/PE9（数据手册表
       2-3-13）；RM=1 会改到 PD14/PD15（板上没接灯）。清 RM 并把两脚配成复用
       推挽（CFGHR nibble=0xB）；CFGHR 复位默认 0x4=浮空输入，不配则灯不亮。 */
    RCC->PB2PCENR |= RCC_PB2Periph_GPIOE | RCC_PB2Periph_AFIO;
    AFIO->PCFR1 &= ~AFIO_PCFR1_ETHPHY_LED_REMAP;
    (void)pl_gpio_config_af(PL_PORT_E, 8U, 0U);
    (void)pl_gpio_config_af(PL_PORT_E, 9U, 0U);
#endif

    return ERR_OK;
}

static void desc_ring_init(void)
{
    uint32_t i = 0U;

    for (i = 0U; i < BOARD_ETH_RX_DESC_COUNT; i++) {
        s_rx_desc[i].status = ETH_DESC_OWN;
        s_rx_desc[i].ctrl_buf_size = ETH_DESC_RX_RCH | PL_ETH_FRAME_BUF_SIZE;
        s_rx_desc[i].buf1_addr = (uint32_t)&s_rx_buf[i][0];
        s_rx_desc[i].next_desc_addr = (uint32_t)&s_rx_desc[(i + 1U) % BOARD_ETH_RX_DESC_COUNT];
    }

    for (i = 0U; i < BOARD_ETH_TX_DESC_COUNT; i++) {
        s_tx_desc[i].status = ETH_DESC_TX_TCH | ETH_DESC_TX_IC;
        s_tx_desc[i].ctrl_buf_size = 0U;
        s_tx_desc[i].buf1_addr = (uint32_t)&s_tx_buf[i][0];
        s_tx_desc[i].next_desc_addr = (uint32_t)&s_tx_desc[(i + 1U) % BOARD_ETH_TX_DESC_COUNT];
    }

    ETH->DMARDLAR = (uint32_t)&s_rx_desc[0];
    ETH->DMATDLAR = (uint32_t)&s_tx_desc[0];
    s_rx_cur = &s_rx_desc[0];
    s_tx_cur = &s_tx_desc[0];
}

static void eth_hw_reset(void)
{
    uint32_t timeout = 0U;

    /* MAC 软件复位并等待完成 */
    ETH->DMABMR |= ETH_DMABMR_SR;
    while (((ETH->DMABMR & ETH_DMABMR_SR) != 0U) && (timeout < 100000U)) {
        timeout++;
    }

    /* MAC 寄存器初值与官方 ETH_RegInit 逐项一致（全部选项取 Disable 枚举值 0），
       MACCR 写 0x00000000：看门狗/jabber 使能、IFG=96bit、无 pad/CRC 剥离
       （APCS=0，帧一律带 FCS 与填充，收包侧统一减 4）、无校验和卸载、无回环；
       速率/双工位待 link up 后按 PHY 结果置位。 */
    ETH->MACCR = 0U;
    /* 过滤：广播通过、单播/组播完美过滤、控制帧全部过滤 */
    ETH->MACFFR = ETH_MACFFR_PCF_BLOCKALL;
    ETH->MACHTHR = 0U;
    ETH->MACHTLR = 0U;
    ETH->MACFCR = 0U;
    ETH->MACVLANTR = 0U;
    /* MMC 计数中断屏蔽（EVT 默认） */
    ETH->MMCTIMR = ETH_MMCTIMR_TGFM;
    ETH->MMCRIMR = ETH_MMCRIMR_RGUFM | ETH_MMCRIMR_RFCEM;
    /* SMI 时钟：HCLK/102（200MHz → 1.96MHz） */
    ETH->MACMIIAR = ETH_MACMIIAR_CR_DIV102;
}

/* PHY 上电：PHY_CR 只写不可读（读回恒 0），必须两相整字写入，与官方
   eth_driver.c ETH_Configuration() 一致：
   ① 0x00000000：bit30=0 上电（清 Powerdown）、bit31=0 复位保持；
   ② 0x80000000：bit31=1 释放复位，bit30 保持 0。
   不能 &=/|= 拼位（读到 0 再写等于只做一相）。 */
static void phy_power_on(void)
{
    ETH->PHY_CR = 0x00000000U;
    pl_delay_ms(PHY_POWER_UP_DELAY_MS);
    ETH->PHY_CR = PHY_CR_RESET_RELEASE;
    pl_delay_ms(PHY_POWER_UP_DELAY_MS);
}

/* 内置 PHY 软复位 + 自协商。软复位后与官方一致「盲等」固定时长，不轮询复位位
   （实测 200MHz 下 BCR 复位位读回长期为 1 的假象，官方驱动从不读复位位），
   以 PHY ID 可读作为复位完成的判据。 */
static err_t phy_init(void)
{
    uint32_t waited = 0U;
    uint16_t bcr = PHY_BSR_INVALID;
    uint16_t bsr = PHY_BSR_INVALID;

    phy_power_on();
    (void)phy_write(PHY_REG_BCR, PHY_BCR_RESET);
    pl_delay_ms(PHY_RESET_SETTLE_MS);

    if ((phy_read(PHY_REG_ID1) != PHY_ID1_EXPECTED) ||
        (phy_read(PHY_REG_ID2) != PHY_ID2_EXPECTED)) {
        pl_log(PL_LOG_ERR, "eth", "PHY no response");
        return ERR_IO;
    }
    bcr = phy_read(PHY_REG_BCR);

    pl_log(PL_LOG_INFO, "eth", "phy id %04x:%04x bcr %04x",
           phy_read(PHY_REG_ID1), phy_read(PHY_REG_ID2), bcr);

    /* 自协商：软复位后 BCR 保持复位默认 0x3100（ANEN+速率+双工位），与官方驱动
       一致不再写 BCR——官方软复位后从不改 BCR、从不写 ANRESTART，AN 靠复位默认
       自动完成。 */

    /* page7 LED 配置：与官方 PHY_LEDCfg 一致——切 page7 → 0x15 |= 3<<5（LED
       模式）、0x13 清 bit5、置 bit9（led_enable）→ 切回 page0，保证后续 BSR/BCR
       读的仍是 page0（官方 PHY_LEDCfg 不回 page0，此处按工程惯例切回）。 */
    {
        uint16_t v = 0U;

        (void)phy_write(PHY_PAG_SEL, PHY_REG_PAGE7);
        v = phy_read(PHY_LED_CTRL);
        (void)phy_write(PHY_LED_CTRL, (uint16_t)(v | PHY_LED_CTRL_MODE));
        v = phy_read(PHY_INTERRUPT_MASK);
        (void)phy_write(PHY_INTERRUPT_MASK,
                        (uint16_t)((v & ~PHY_INT_MASK_LED_INV_DIS) | PHY_INT_MASK_LED_ENABLE));
        (void)phy_write(PHY_PAG_SEL, PHY_REG_PAGE0);
    }

    /* 清 PHY 中断状态：官方 PHY_InterruptInit 结尾「写 page0 → 读 0x1E」。上电/
       复位瞬间的 link-change 挂起中断不清掉，实测自协商会一直不推进（BSR 停在
       0x7849、ANLPAR 停在 0x0001）；官方每次 ETH_PHYLink 轮询也重复此动作。
       注意：只清中断，不使能官方 0x13 bit13 的链路灯中断——本工程 ISR 不处理
       DMASR.PHYSR，使能后中断会不断重触发。 */
    (void)phy_write(PHY_PAG_SEL, PHY_REG_PAGE0);
    (void)phy_read(PHY_REG_INTERRUPT_IND);

    /* 自协商完成等待：无网线/对端时不会完成，但它不是 setup 的失败条件 ——
       MAC 先跑起来，链路由 pl_eth_poll_link() 持续轮询，插线后可自动恢复。
       按 LINK_POLL_PERIOD_MS 步进读 BSR：高频（1kHz）读会阻断 AN 推进。 */
    for (waited = 0U; waited < PHY_AN_WAIT_MS; waited += LINK_POLL_PERIOD_MS) {
        bsr = phy_read(PHY_REG_BSR);
        if ((bsr & PHY_BSR_ANCOMPLETE) != 0U) {
            pl_log(PL_LOG_INFO, "eth", "an complete bsr %04x", bsr);
            break;
        }
        pl_delay_ms(LINK_POLL_PERIOD_MS);
    }
    if (waited >= PHY_AN_WAIT_MS) {
        pl_log(PL_LOG_WARN, "eth", "an pending bsr %04x (no link?)", bsr);
    }

    return ERR_OK;
}

static err_t dma_start(void)
{
    uint32_t dmaomr = 0U;
    uint32_t flush_timeout = 0U;

    /* DMA 操作模式：与官方 ETH_Configuration 一致 —— TSF|FEF|FUGF
       （DTCEFD 位=0、无接收 store-and-forward，官方未开 RSF） */
    dmaomr = ETH_DMAOMR_TSF | ETH_DMAOMR_FUGF | ETH_DMAOMR_FEF;
    ETH->DMAOMR = dmaomr;

    ETH->DMAIER |= (ETH_DMAIER_NISE | ETH_DMAIER_AISE | ETH_DMAIER_RIE |
                    ETH_DMAIER_RBUIE | ETH_DMAIER_TIE);
    ETH->DMASR = 0xFFFFFFFFU;

    /* 启动顺序与官方 ETH_Start 一致：TE → 冲 TX FIFO（FTF，ST 置位前写，冲掉
       重启前残留帧）→ RE → ST → SR */
    ETH->MACCR |= ETH_MACCR_TE;
    ETH->DMAOMR |= ETH_DMAOMR_FTF;
    while (((ETH->DMAOMR & ETH_DMAOMR_FTF) != 0U) && (flush_timeout < 100000U)) {
        flush_timeout++;
    }
    if (flush_timeout >= 100000U) {
        pl_log(PL_LOG_WARN, "eth", "tx fifo flush timeout");
    }
    ETH->MACCR |= ETH_MACCR_RE;
    ETH->DMAOMR |= (ETH_DMAOMR_ST | ETH_DMAOMR_SR);

    NVIC_SetPriority(ETH_IRQn, 0U);
    NVIC_EnableIRQ(ETH_IRQn);

    return ERR_OK;
}

void pl_eth_init(void)
{
    /* initcall 占位：无操作，配置由 pl_eth_setup() 完成 */
}

err_t pl_eth_setup(const pl_eth_cfg_t *cfg)
{
    err_t err = ERR_OK;

    if (cfg == NULL) {
        return ERR_PARAM;
    }
    if (s_setup_done) {
        return ERR_OK;
    }

    (void)memcpy(s_mac, cfg->mac, sizeof(s_mac));

    err = eth_clocks_on();
    if (err != ERR_OK) {
        return err;
    }
    eth_hw_reset();

    /* MAC 地址：以太网字节序写入 MACA0H/L（EVT 布局） */
    ETH->MACA0HR = (uint32_t)(((uint32_t)s_mac[5] << 8) | (uint32_t)s_mac[4]);
    ETH->MACA0LR = (uint32_t)((uint32_t)s_mac[0] | ((uint32_t)s_mac[1] << 8) |
                              ((uint32_t)s_mac[2] << 16) | ((uint32_t)s_mac[3] << 24));

    /* 内置 PHY 上电、软复位与自协商 */
    err = phy_init();
    if (err != ERR_OK) {
        return err;
    }

    desc_ring_init();

    /* DMA 总线模式：独立 PBL 32 拍（收发同）、DSL=0 描述符连续 */
    ETH->DMABMR = ETH_DMABMR_USP | ETH_DMABMR_RDP_32BEAT | ETH_DMABMR_PBL_32BEAT;

    s_setup_done = true;
    return ERR_OK;
}

err_t pl_eth_start(void)
{
    uint32_t t0 = 0U;

    if (!s_setup_done) {
        return ERR_STATE;
    }
    if (s_started) {
        return ERR_OK;
    }

    (void)dma_start();
    s_started = true;

    /* 等待链路建立：3s 超时返回 ERR_TIMEOUT，MAC 保持运行供插线恢复。
       按 LINK_POLL_PERIOD_MS 节流读 BSR（高频读会阻断 AN 推进）。 */
    t0 = pl_tick_ms();
    while ((int32_t)(pl_tick_ms() - t0) < (int32_t)LINK_START_TIMEOUT_MS) {
        if (!link_poll_due()) {
            pl_delay_ms(10U);
            continue;
        }
        s_link = read_link();
        if (s_link != PL_ETH_LINK_DOWN) {
            apply_link_to_mac();
            return ERR_OK;
        }
        pl_delay_ms(10U);
    }

    s_link = PL_ETH_LINK_DOWN;
    return ERR_TIMEOUT;
}

err_t pl_eth_stop(void)
{
    if (!s_started) {
        return ERR_OK;
    }

    NVIC_DisableIRQ(ETH_IRQn);
    ETH->DMAOMR &= ~(ETH_DMAOMR_ST | ETH_DMAOMR_SR);
    ETH->MACCR &= ~(ETH_MACCR_TE | ETH_MACCR_RE);
    ETH->DMAIER = 0U;
    s_started = false;

    return ERR_OK;
}

/* HSE 停振恢复后重建网口：ETH PLL 在 HSE 失效期间失锁，PHY 无工作时钟，
   MAC/DMA 状态也不可信。按「停 DMA → 重新 setup（时钟/软复位/PHY 上电自协商/
   描述符环）→ 直接启动 DMA」重建；不等链路（链路由 pl_eth_poll_link 周期性发现，
   无网线时也不会阻塞主循环 3s）。s_mac 在首次 setup 已保存，重启无需上层再给配置。 */
err_t pl_eth_restart(void)
{
    pl_eth_cfg_t cfg = {0};
    err_t err = ERR_OK;

    (void)pl_eth_stop();
    NVIC_DisableIRQ(ETH_IRQn);
    s_started = false;
    s_setup_done = false;
    s_link = PL_ETH_LINK_DOWN;
    if (s_link_cb != NULL) {
        s_link_cb(PL_ETH_LINK_DOWN);    /* 上层先把 netif 置 down，链路恢复后再 up */
    }

    (void)memcpy(cfg.mac, s_mac, sizeof(s_mac));

    err = pl_eth_setup(&cfg);
    if (err != ERR_OK) {
        pl_log(PL_LOG_ERR, "eth", "restart setup failed %d", (int)err);
        return err;
    }

    (void)dma_start();
    s_started = true;
    pl_log(PL_LOG_INFO, "eth", "mac/phy restart ok");

    return ERR_OK;
}

err_t pl_eth_get_mac(uint8_t mac[6])
{
    if (mac == NULL) {
        return ERR_PARAM;
    }

    (void)memcpy(mac, s_mac, sizeof(s_mac));
    return ERR_OK;
}

pl_eth_link_t pl_eth_link_state(void)
{
    return s_link;
}

uint32_t pl_eth_link_mbps(void)
{
    if ((s_link == PL_ETH_LINK_100M_FD) || (s_link == PL_ETH_LINK_100M_HD)) {
        return 100U;
    }
    if ((s_link == PL_ETH_LINK_10M_FD) || (s_link == PL_ETH_LINK_10M_HD)) {
        return 10U;
    }

    return 0U;
}

bool pl_eth_link_full_duplex(void)
{
    return ((s_link == PL_ETH_LINK_100M_FD) || (s_link == PL_ETH_LINK_10M_FD));
}

err_t pl_eth_set_link_cb(pl_eth_link_cb_t cb)
{
    s_link_cb = cb;
    return ERR_OK;
}

int32_t pl_eth_receive(void *buf, uint16_t *len)
{
    uint32_t status = 0U;
    uint32_t frame_len = 0U;

    if ((buf == NULL) || (len == NULL)) {
        return ERR_PARAM;
    }
    if (!s_setup_done) {
        return ERR_STATE;       /* HSE 失效回退路径：描述符环未初始化，不得解析 */
    }

    status = s_rx_cur->status;
    if ((status & ETH_DESC_OWN) != 0U) {
        /* 官方 ETH_RxPkt_ChainMode 惯例：当前描述符仍归 DMA 时若 RBUS（接收缓冲
           耗尽）挂起，清标志并写 DMARPDR=0 恢复接收 —— 只清标志不够，DMA 会一直
           停在挂起态不再收帧（RX 环被突发流量打满后自愈所必需）。 */
        if ((ETH->DMASR & ETH_DMA_FLAG_RBU) != 0U) {
            ETH->DMASR = ETH_DMA_FLAG_RBU;
            ETH->DMARPDR = 0U;
        }
        return ERR_NOT_FOUND;   /* 无完成帧 */
    }

    if (((status & (ETH_DESC_RX_FS | ETH_DESC_RX_LS)) != (ETH_DESC_RX_FS | ETH_DESC_RX_LS)) ||
        ((status & ETH_DESC_RX_ES) != 0U)) {
        /* 丢弃错误帧并归还描述符 */
        s_rx_cur->status = ETH_DESC_OWN;
        s_rx_cur = (eth_desc_t *)(uint32_t)s_rx_cur->next_desc_addr;
        return ERR_IO;
    }

    frame_len = (status & ETH_DESC_RX_FL_MASK) >> ETH_DESC_RX_FL_SHIFT;
    /* 与官方一致：APCS=0 时 DMA 交付的帧长含 4 字节 FCS，统一减掉再交上层 */
    if (frame_len >= 4U) {
        frame_len -= 4U;
    }
    else {
        frame_len = 0U;         /* 病态短帧按 runt 丢弃 */
    }
    if (frame_len > PL_ETH_FRAME_BUF_SIZE) {
        frame_len = PL_ETH_FRAME_BUF_SIZE;  /* 超长截断 */
    }
    if (frame_len < 60U) {
        /* 超短帧（runt）丢弃 */
    }
    else {
        (void)memcpy(buf, (const void *)(uint32_t)s_rx_cur->buf1_addr, frame_len);
        *len = (uint16_t)frame_len;
    }

    s_rx_cur->status = ETH_DESC_OWN;
    s_rx_cur = (eth_desc_t *)(uint32_t)s_rx_cur->next_desc_addr;

    if (frame_len < 60U) {
        return ERR_NOT_FOUND;
    }
    return (int32_t)frame_len;
}

err_t pl_eth_transmit(const void *buf, uint16_t len)
{
    uint32_t irq_state = 0U;

    if ((buf == NULL) || (len < 14U) || (len > PL_ETH_FRAME_BUF_SIZE)) {
        return ERR_PARAM;
    }
    if (s_link == PL_ETH_LINK_DOWN) {
        return ERR_STATE;
    }

    irq_state = pl_irq_save();
    if ((s_tx_cur->status & ETH_DESC_OWN) != 0U) {
        pl_irq_restore(irq_state);
        return ERR_BUSY;        /* 无空闲描述符 */
    }

    (void)memcpy((void *)(uint32_t)s_tx_cur->buf1_addr, buf, (size_t)len);
    s_tx_cur->ctrl_buf_size = (uint32_t)len;
    s_tx_cur->status = ETH_DESC_TX_TCH | ETH_DESC_TX_IC | ETH_DESC_TX_FS | ETH_DESC_TX_LS |
                       ETH_DESC_OWN;
    s_tx_cur = (eth_desc_t *)(uint32_t)s_tx_cur->next_desc_addr;
    pl_irq_restore(irq_state);

    ETH->DMASR = ETH_DMA_FLAG_TBUS; /* 清 TBUS 并写 DMATPDR 唤醒发送轮询（官方惯例） */
    ETH->DMATPDR = 0U;

    return ERR_OK;
}

uint32_t pl_eth_rx_pending(void)
{
    uint32_t i = 0U;
    uint32_t n = 0U;

    for (i = 0U; i < BOARD_ETH_RX_DESC_COUNT; i++) {
        if ((s_rx_desc[i].status & ETH_DESC_OWN) == 0U) {
            n++;
        }
    }

    return n;
}

err_t pl_eth_set_rx_cb(pl_eth_rx_cb_t cb, void *ctx)
{
    (void)cb;   /* 本设计收包由主循环轮询 pl_eth_receive()，无需回调 */
    (void)ctx;

    return ERR_UNSUPPORTED;
}

void pl_eth_poll_link(void)
{
    pl_eth_link_t link = PL_ETH_LINK_DOWN;

    if (!s_setup_done) {
        return;                 /* MAC 时钟未使能（HSE 失效），不访问 PHY */
    }

    /* 节流到 5Hz：1kHz 高频 SMI 读 BSR/清中断会阻断 AN 推进（见 LINK_POLL_PERIOD_MS） */
    if (!link_poll_due()) {
        return;
    }

    link = read_link();

    /* 官方 ETH_PHYLink 惯例：每次轮询「写 page0 → 读 0x1E」清 PHY 中断状态，
       与 phy_init 的清中断同理由（挂起中断会阻塞自协商推进）。 */
    (void)phy_write(PHY_PAG_SEL, PHY_REG_PAGE0);
    (void)phy_read(PHY_REG_INTERRUPT_IND);

    if (link == s_link) {
        return;
    }

    s_link = link;
    apply_link_to_mac();
    if (s_link_cb != NULL) {
        s_link_cb(link);
    }
}

/* ---------------------------------------------------------------------------
 * 中断服务：仅清标志，不取描述符、不调 LwIP、不打日志（docs/02 §6.1）
 * ------------------------------------------------------------------------ */
void ETH_IRQHandler(void)
{
    uint32_t stat = ETH->DMASR;

    if ((stat & ETH_DMA_FLAG_R) != 0U) {
        ETH->DMASR = ETH_DMA_FLAG_R;    /* 帧由主循环 pl_eth_receive() 取走 */
    }
    if ((stat & ETH_DMA_FLAG_T) != 0U) {
        ETH->DMASR = ETH_DMA_FLAG_T;
    }
    if ((stat & ETH_DMA_FLAG_AIS) != 0U) {
        if ((stat & ETH_DMA_FLAG_RBU) != 0U) {
            ETH->DMASR = ETH_DMA_FLAG_RBU;
        }
        ETH->DMASR = ETH_DMA_FLAG_AIS;
    }
    if ((stat & ETH_DMA_FLAG_NIS) != 0U) {
        ETH->DMASR = ETH_DMA_FLAG_NIS;
    }
}

void ETH_WKUP_IRQHandler(void)
{
    /* 唤醒中断不启用，空实现覆盖 weak Default_Handler */
}

hw_pl_initcall(pl_eth_init);
