/**
 * @file    pl_eth.cpp
 * @brief   CH32V407 内置 MAC 驱动：时钟、描述符环、DMA 收发与中断
 *
 * 契约见 pl_eth.h 文件头；本文件实现契约 ①②③④。
 * PHY/SMI/链路轮询在 pl_eth_phy.c（接口见 pl_eth_internal.h）。
 * 寄存器语义以 WCH EVT ch32v4x7_eth.c/h（V1.0.1）与 eth_driver.c 为准。
 * 详见 docs/②架构契约/②接口契约.md §6.1
 */

#include "pl_eth.h"

#include <cstdint>
#include <stddef.h>
#include <string.h>

#include "board_config.h"
#include "ch32v4x7.h"
#include "ch32v4x7_rcc.h"
#include "initcall.h"
#include "pl_eth_internal.h"
#include "pl_gpio.h"
#include "pl_irq.h"
#include "hal_log.hpp"
#include "hal_tick.hpp"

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

/* DMASR 错误/停止状态（本地定义，避免引入 ch32v4x7_eth.h 的整套宏） */
#define ETH_DMASR_FBES             (0x00002000U)
#define ETH_DMASR_EBS              (0x03800000U)
#define ETH_DMASR_RPSS             (0x00000100U)
#define ETH_DMASR_TPSS             (0x00000002U)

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

#define HSE_STARTUP_LOOP           (0x6000U)       /* 与 pl_sys.c HSE_STARTUP_LOOP 同值 */
#define ETHPLL_STARTUP_LOOP        (0x00100000U)   /* ETHPLL 锁定等待，@200MHz≈26ms */
#define LINK_START_TIMEOUT_MS      (3000U)

typedef struct {
    volatile uint32_t status;               /**< 状态（含 own 位） */
    volatile uint32_t ctrl_buf_size;        /**< 长度控制（RX 含 RCH） */
    volatile uint32_t buf1_addr;            /**< 缓冲地址 */
    volatile uint32_t next_desc_addr;       /**< 下一描述符地址（链式） */
} eth_desc_t;

/* 描述符与缓冲：.bss 静态分配、4 字节对齐；环深取 Platform 批量策略宏
   （pl_eth.h，RX/TX 各 16）。board_config 的 BOARD_ETH_*_DESC_COUNT 是板级
   最小预留：大于环深说明容量预算与驱动策略不一致，编译期直接报错。 */
#if ((BOARD_ETH_RX_DESC_COUNT) > (PL_ETH_RX_DESC_COUNT))
#error "BOARD_ETH_RX_DESC_COUNT exceeds PL_ETH_RX_DESC_COUNT (pl_eth.h)"
#endif
#if ((BOARD_ETH_TX_DESC_COUNT) > (PL_ETH_TX_DESC_COUNT))
#error "BOARD_ETH_TX_DESC_COUNT exceeds PL_ETH_TX_DESC_COUNT (pl_eth.h)"
#endif

static __attribute__((aligned(4))) eth_desc_t s_rx_desc[PL_ETH_RX_DESC_COUNT];
static __attribute__((aligned(4))) eth_desc_t s_tx_desc[PL_ETH_TX_DESC_COUNT];
static __attribute__((aligned(4))) uint8_t s_rx_buf[PL_ETH_RX_DESC_COUNT][PL_ETH_FRAME_BUF_SIZE];
static __attribute__((aligned(4))) uint8_t s_tx_buf[PL_ETH_TX_DESC_COUNT][PL_ETH_FRAME_BUF_SIZE];

static uint8_t s_mac[6];
static pl_eth_link_t s_link = PL_ETH_LINK_DOWN;
static pl_eth_link_cb_t s_link_cb = NULL;
static bool s_setup_done = false;
static bool s_started = false;
static eth_desc_t *s_tx_cur = &s_tx_desc[0];
static eth_desc_t *s_rx_cur = &s_rx_desc[0];

/* 诊断计数：风暴/错误路径可观测性（只在任务上下文递增/打印） */
static uint32_t s_rx_rbu = 0U;
static uint32_t s_rx_err = 0U;
static uint32_t s_rx_runt = 0U;
static uint32_t s_tx_busy = 0U;

/* 健康监测/热自愈状态（任务上下文；ISR 只置标志） */
static volatile bool s_rx_rbu_irq = false;
static volatile bool s_dma_fatal = false;
static uint32_t s_rx_progress = 0U;
static uint32_t s_rx_progress_last = 0U;
static uint32_t s_tx_stall_since = 0U;
static uint32_t s_rx_stall_since = 0U;

static void eth_count_log(uint32_t *counter, const char *what)
{
    (*counter)++;
    if ((*counter == 1U) || ((*counter % 512U) == 0U)) {
        hal::Log::write(hal::Log::Level::Warn, "eth", "%s %lu", what, (unsigned long)*counter);
    }
}

/* RX 环满（RBU）后，在归还描述符之后清标志并写 DMARPDR 让 DMA 继续接收；
   与官方 ETH_RxPkt_ChainMode 的顺序一致（描述符先归还，DMA 才有空位）。 */
static void rx_resume_after_reclaim(void)
{
    if ((ETH->DMASR & ETH_DMA_FLAG_RBU) != 0U) {
        ETH->DMASR = ETH_DMA_FLAG_RBU;
        ETH->DMARPDR = 0U;
        eth_count_log(&s_rx_rbu, "rx rbu resume");
    }
}

/* 中断服务强符号（覆盖 startup_ch32v407.c 的 weak Default_Handler 别名）。
   必须带 interrupt("WCH-Interrupt-fast")：PFIC 以 VTF 跳转方式进入（不写 ra），
   该属性让编译器以 mret 结尾并保存恢复上下文，与 WCH EVT ch32v4x7_it.c 一致。 */
extern "C" void ETH_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));
extern "C" void ETH_WKUP_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));

/* ---- 链路状态访问（供 pl_eth_phy.c 使用，所有权在本文件） ---- */
bool pl_eth_state_setup_done(void)
{
    return s_setup_done;
}

pl_eth_link_t pl_eth_state_link(void)
{
    return s_link;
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

void pl_eth_state_set_link(pl_eth_link_t link)
{
    s_link = link;
    apply_link_to_mac();
}

void pl_eth_state_notify_link(pl_eth_link_t link)
{
    if (s_link_cb != NULL) {
        s_link_cb(link);
    }
}

/* ---- 初始化 ---- */
enum class EthClockState : std::uint8_t {
    Idle = 0,
    HseCheck,
    PllOff,
    PllOffWait,
    PllOn,
    PllOnWait,
    Gpio,
    Done,
    Error,
};

static EthClockState s_clk_state = EthClockState::Idle;
static uint32_t s_clk_deadline_ms = 0U;

static void eth_clocks_begin(void)
{
    s_clk_state = EthClockState::Idle;
    s_clk_deadline_ms = 0U;
}

/* 分段时钟使能：HSE 就绪、ETHPLL 关/开/锁定、MAC 时钟与 LED 复用脚。
   返回 1=完成，0=进行中，-1=超时。 */
static int eth_clocks_step(void)
{
    const uint32_t now = hal::Tick::ms();

    switch (s_clk_state) {
        case EthClockState::Idle:
            /* 内置 PHY 以 HSE 为参考时钟；HSE 已被 pl_sys_init 使能，这里幂等确认。 */
            RCC->CTLR |= RCC_HSEON;
            s_clk_deadline_ms = now + 100U;
            s_clk_state = EthClockState::HseCheck;
            return 0;
        case EthClockState::HseCheck:
            if ((RCC->CTLR & RCC_HSERDY) != 0U) {
                s_clk_state = EthClockState::PllOff;
                return 0;
            }
            if ((int32_t)(now - s_clk_deadline_ms) >= 0) {
                hal::Log::write(hal::Log::Level::Warn, "eth", "HSE not ready (timeout), skip MAC/PHY bring-up");
                s_clk_state = EthClockState::Error;
                return -1;
            }
            return 0;
        case EthClockState::PllOff:
            /* ETHPLL 只能由 HSE 驱动；重建前先关一次并等 RDY 清零（首次为空操作）。 */
            RCC->CTLR &= ~RCC_ETHPLLON;
            s_clk_deadline_ms = now + 100U;
            s_clk_state = EthClockState::PllOffWait;
            return 0;
        case EthClockState::PllOffWait:
            if ((RCC->CTLR & RCC_ETHPLLRDY) == 0U) {
                s_clk_state = EthClockState::PllOn;
                return 0;
            }
            if ((int32_t)(now - s_clk_deadline_ms) >= 0) {
                hal::Log::write(hal::Log::Level::Warn, "eth", "ETHPLL off timeout, skip MAC/PHY bring-up");
                s_clk_state = EthClockState::Error;
                return -1;
            }
            return 0;
        case EthClockState::PllOn:
            RCC->CTLR |= RCC_ETHPLLON;
            s_clk_deadline_ms = now + 100U;
            s_clk_state = EthClockState::PllOnWait;
            return 0;
        case EthClockState::PllOnWait:
            if ((RCC->CTLR & RCC_ETHPLLRDY) != 0U) {
                s_clk_state = EthClockState::Gpio;
                return 0;
            }
            if ((int32_t)(now - s_clk_deadline_ms) >= 0) {
                hal::Log::write(hal::Log::Level::Warn, "eth", "ETHPLL not ready (timeout), skip MAC/PHY bring-up");
                s_clk_state = EthClockState::Error;
                return -1;
            }
            return 0;
        case EthClockState::Gpio:
            /* ETH MAC 时钟在 AHB 总线（HBPCENR bit14）；MDI 为 PHY 专用模拟脚。 */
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
            s_clk_state = EthClockState::Done;
            return 1;
        case EthClockState::Done:
            return 1;
        case EthClockState::Error:
        default:
            return -1;
    }
}

/* 阻塞版时钟使能：供 pl_eth_setup 的首次初始化使用。 */
static err_t eth_clocks_on(void)
{
    int step = 0;

    eth_clocks_begin();
    while ((step = eth_clocks_step()) == 0) {
        hal::Tick::delay_ms(1U);
    }

    return (step > 0) ? ERR_OK : ERR_IO;
}

static void desc_ring_init(void)
{
    uint32_t i = 0U;

    for (i = 0U; i < PL_ETH_RX_DESC_COUNT; i++) {
        s_rx_desc[i].status = ETH_DESC_OWN;
        s_rx_desc[i].ctrl_buf_size = ETH_DESC_RX_RCH | PL_ETH_FRAME_BUF_SIZE;
        s_rx_desc[i].buf1_addr = (uint32_t)&s_rx_buf[i][0];
        s_rx_desc[i].next_desc_addr = (uint32_t)&s_rx_desc[(i + 1U) % PL_ETH_RX_DESC_COUNT];
    }

    for (i = 0U; i < PL_ETH_TX_DESC_COUNT; i++) {
        s_tx_desc[i].status = ETH_DESC_TX_TCH | ETH_DESC_TX_IC;
        s_tx_desc[i].ctrl_buf_size = 0U;
        s_tx_desc[i].buf1_addr = (uint32_t)&s_tx_buf[i][0];
        s_tx_desc[i].next_desc_addr = (uint32_t)&s_tx_desc[(i + 1U) % PL_ETH_TX_DESC_COUNT];
    }

    ETH->DMARDLAR = (uint32_t)&s_rx_desc[0];
    ETH->DMATDLAR = (uint32_t)&s_tx_desc[0];
    s_rx_cur = &s_rx_desc[0];
    s_tx_cur = &s_tx_desc[0];
}

/* MAC 地址：以太网字节序写入 MACA0H/L（EVT 布局）。 */
static void eth_write_mac(void)
{
    ETH->MACA0HR = (uint32_t)(((uint32_t)s_mac[5] << 8) | (uint32_t)s_mac[4]);
    ETH->MACA0LR = (uint32_t)((uint32_t)s_mac[0] | ((uint32_t)s_mac[1] << 8) |
                              ((uint32_t)s_mac[2] << 16) | ((uint32_t)s_mac[3] << 24));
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
        hal::Log::write(hal::Log::Level::Warn, "eth", "tx fifo flush timeout");
    }
    ETH->MACCR |= ETH_MACCR_RE;
    ETH->DMAOMR |= (ETH_DMAOMR_ST | ETH_DMAOMR_SR);

    (void)pl_irq_set_priority((uint16_t)ETH_IRQn, PL_IRQ_PRIO_ETH);
    (void)pl_irq_enable_irq((uint16_t)ETH_IRQn);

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

    s_rx_rbu_irq = false;
    s_dma_fatal = false;
    s_rx_progress = 0U;
    s_rx_progress_last = 0U;
    s_tx_stall_since = 0U;
    s_rx_stall_since = 0U;

    (void)memcpy(s_mac, cfg->mac, sizeof(s_mac));

    err = eth_clocks_on();
    if (err != ERR_OK) {
        return err;
    }
    eth_hw_reset();

    eth_write_mac();

    /* 内置 PHY 上电、软复位与自协商 */
    err = pl_eth_phy_init();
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
    pl_eth_link_t link = PL_ETH_LINK_DOWN;

    if (!s_setup_done) {
        return ERR_STATE;
    }
    if (s_started) {
        return ERR_OK;
    }

    (void)dma_start();
    s_started = true;

    /* 等待链路建立：3s 超时返回 ERR_TIMEOUT，MAC 保持运行供插线恢复。
       按 5Hz 节流读 BSR（高频读会阻断 AN 推进）。 */
    t0 = hal::Tick::ms();
    while ((int32_t)(hal::Tick::ms() - t0) < (int32_t)LINK_START_TIMEOUT_MS) {
        if (!pl_eth_phy_poll_due()) {
            hal::Tick::delay_ms(10U);
            continue;
        }
        link = pl_eth_phy_read_link();
        if (link != PL_ETH_LINK_DOWN) {
            pl_eth_state_set_link(link);
            return ERR_OK;
        }
        hal::Tick::delay_ms(10U);
    }

    pl_eth_state_set_link(PL_ETH_LINK_DOWN);
    return ERR_TIMEOUT;
}

err_t pl_eth_stop(void)
{
    if (!s_started) {
        return ERR_OK;
    }

    (void)pl_irq_disable_irq((uint16_t)ETH_IRQn);
    ETH->DMAOMR &= ~(ETH_DMAOMR_ST | ETH_DMAOMR_SR);
    ETH->MACCR &= ~(ETH_MACCR_TE | ETH_MACCR_RE);
    ETH->DMAIER = 0U;
    s_started = false;

    return ERR_OK;
}

/* 分段重建状态机：停 DMA → HSE/PLL → MAC 复位 → 描述符 → PHY → DMA。
   每步只做一个硬件动作；PHY 自协商不在这里等待，链路由 pl_eth_poll_link()
   随后发现。s_mac 在首次 setup 已保存，重启无需上层再给配置。 */
enum class EthRestartState : uint8_t {
    Idle = 0,
    Clocks,
    HwReset,
    Desc,
    Phy,
    DmaStart,
    Done,
    Error,
};

static EthRestartState s_rs_state = EthRestartState::Idle;
static err_t s_rs_err = ERR_OK;

err_t pl_eth_restart_begin(void)
{
    if ((s_rs_state != EthRestartState::Idle) && (s_rs_state != EthRestartState::Done) &&
        (s_rs_state != EthRestartState::Error)) {
        return ERR_STATE;
    }

    (void)pl_eth_stop();
    (void)pl_irq_disable_irq((uint16_t)ETH_IRQn);
    s_started = false;
    s_setup_done = false;
    s_link = PL_ETH_LINK_DOWN;
    if (s_link_cb != NULL) {
        s_link_cb(PL_ETH_LINK_DOWN);    /* 上层先把 netif 置 down，链路恢复后再 up */
    }

    s_rx_rbu_irq = false;
    s_dma_fatal = false;
    s_rx_progress = 0U;
    s_rx_progress_last = 0U;
    s_tx_stall_since = 0U;
    s_rx_stall_since = 0U;

    eth_clocks_begin();
    s_rs_err = ERR_OK;
    s_rs_state = EthRestartState::Clocks;
    return ERR_OK;
}

err_t pl_eth_restart_step(void)
{
    switch (s_rs_state) {
        case EthRestartState::Idle:
            return ERR_STATE;
        case EthRestartState::Clocks: {
            const int r = eth_clocks_step();

            if (r == 0) {
                return ERR_BUSY;
            }
            if (r < 0) {
                s_rs_err = ERR_IO;
                s_rs_state = EthRestartState::Error;
                return s_rs_err;
            }
            s_rs_state = EthRestartState::HwReset;
            return ERR_BUSY;
        }
        case EthRestartState::HwReset:
            eth_hw_reset();
            eth_write_mac();
            s_rs_state = EthRestartState::Desc;
            return ERR_BUSY;
        case EthRestartState::Desc:
            desc_ring_init();
            ETH->DMABMR = ETH_DMABMR_USP | ETH_DMABMR_RDP_32BEAT | ETH_DMABMR_PBL_32BEAT;
            s_setup_done = true;
            pl_eth_phy_init_begin();
            s_rs_state = EthRestartState::Phy;
            return ERR_BUSY;
        case EthRestartState::Phy: {
            const int r = pl_eth_phy_init_step();

            if (r == 0) {
                return ERR_BUSY;
            }
            if (r < 0) {
                s_rs_err = ERR_IO;
                s_rs_state = EthRestartState::Error;
                return s_rs_err;
            }
            s_rs_state = EthRestartState::DmaStart;
            return ERR_BUSY;
        }
        case EthRestartState::DmaStart:
            (void)dma_start();
            s_started = true;
            s_setup_done = true;
            hal::Log::write(hal::Log::Level::Info, "eth", "mac/phy restart ok");
            s_rs_state = EthRestartState::Done;
            return ERR_OK;
        case EthRestartState::Done:
            return ERR_OK;
        case EthRestartState::Error:
        default:
            return s_rs_err;
    }
}

/* 阻塞版：保留给非 AO 调用方；AO 路径使用 begin/step 分段执行。 */
err_t pl_eth_restart(void)
{
    err_t err = pl_eth_restart_begin();

    if (err != ERR_OK) {
        return err;
    }

    while ((err = pl_eth_restart_step()) == ERR_BUSY) {
        hal::Tick::delay_ms(1U);
    }

    if (err != ERR_OK) {
        hal::Log::write(hal::Log::Level::Err, "eth", "restart failed %d", (int)err);
    }

    return err;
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
        return ERR_NOT_FOUND;   /* 无完成帧；RBU 在归还描述符后处理 */
    }

    s_rx_rbu_irq = false;   /* 有完成帧：RX 队列已推进 */
    s_rx_progress++;

    if (((status & (ETH_DESC_RX_FS | ETH_DESC_RX_LS)) != (ETH_DESC_RX_FS | ETH_DESC_RX_LS)) ||
        ((status & ETH_DESC_RX_ES) != 0U)) {
        /* 丢弃错误帧并归还描述符 */
        s_rx_cur->status = ETH_DESC_OWN;
        s_rx_cur = (eth_desc_t *)(uint32_t)s_rx_cur->next_desc_addr;
        eth_count_log(&s_rx_err, "rx error frame");
        rx_resume_after_reclaim();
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
        eth_count_log(&s_rx_runt, "rx runt");
        rx_resume_after_reclaim();
        return ERR_IO;      /* 已归还描述符：按错误帧处理，批量继续 */
    }
    rx_resume_after_reclaim();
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

    /* 每次调用占用一个空闲描述符并前移 s_tx_cur：连续调用即可在同一轮内
       填满多个描述符（批量发送），环满后返回 ERR_BUSY 由上层丢帧/重试。
       取描述符+提交状态放在临界区内，保证 s_tx_cur 与 OWN 位不会被并发推进
       （NO_SYS=1 下发送只在 compat_task，临界区同时覆盖链路状态变化路径）。 */
    irq_state = pl_irq_save();
    if ((s_tx_cur->status & ETH_DESC_OWN) != 0U) {
        pl_irq_restore(irq_state);
        eth_count_log(&s_tx_busy, "tx busy");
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
    eth_desc_t *desc = s_rx_cur;
    uint32_t n = 0U;

    if (!s_setup_done) {
        return 0U;      /* 环未建立（HSE 失效回退路径）：.bss 全 0 不得当成完成帧 */
    }

    /* 环按 FIFO 推进：完成的描述符从 s_rx_cur 起连续，遇到仍归 DMA 的就停。
       批量取帧用它决定本轮还能取几帧（比全环扫描更省，且语义就是「可消费数」）。 */
    while ((n < PL_ETH_RX_DESC_COUNT) && ((desc->status & ETH_DESC_OWN) == 0U)) {
        n++;
        desc = (eth_desc_t *)(uint32_t)desc->next_desc_addr;
    }

    return n;
}

/* RX 事件桥（M3-3）：ISR 帧到达时回调，供 NetAO 投 SIG_RX_READY。
   回调在 ISR 上下文，只允许投事件。 */
static volatile pl_eth_rx_cb_t s_rx_cb = NULL;
static void *volatile s_rx_ctx = NULL;

err_t pl_eth_set_rx_cb(pl_eth_rx_cb_t cb, void *ctx)
{
    s_rx_cb = cb;
    s_rx_ctx = ctx;

    return ERR_OK;
}

pl_eth_health_t pl_eth_health_poll(void)
{
    uint32_t now = 0U;
    uint32_t tx_busy = 0U;
    uint32_t i = 0U;
    bool link_up = false;

    if (!s_setup_done || !s_started) {
        return PL_ETH_HEALTH_OK;
    }

    if (s_dma_fatal) {
        s_dma_fatal = false;
        return PL_ETH_HEALTH_DMA_FATAL;
    }

    now = hal::Tick::ms();
    link_up = (s_link != PL_ETH_LINK_DOWN);

    if ((ETH->DMASR & (ETH_DMASR_FBES | ETH_DMASR_EBS | ETH_DMASR_RPSS | ETH_DMASR_TPSS)) != 0U) {
        return PL_ETH_HEALTH_DMA_FATAL;
    }

    for (i = 0U; i < PL_ETH_TX_DESC_COUNT; i++) {
        if ((s_tx_desc[i].status & ETH_DESC_OWN) != 0U) {
            tx_busy++;
        }
    }
    if (link_up && (tx_busy == PL_ETH_TX_DESC_COUNT)) {
        if (s_tx_stall_since == 0U) {
            s_tx_stall_since = now;
        } else if ((int32_t)(now - s_tx_stall_since) >= 2000) {
            return PL_ETH_HEALTH_TX_STALL;
        }
    } else {
        s_tx_stall_since = 0U;
    }

    if (s_rx_progress != s_rx_progress_last) {
        s_rx_progress_last = s_rx_progress;
        s_rx_stall_since = 0U;
    } else if (link_up && s_rx_rbu_irq && (pl_eth_rx_pending() == 0U)) {
        if (s_rx_stall_since == 0U) {
            s_rx_stall_since = now;
        } else if ((int32_t)(now - s_rx_stall_since) >= 3000) {
            return PL_ETH_HEALTH_RX_STALL;
        }
    } else {
        s_rx_stall_since = 0U;
    }

    if (!pl_eth_phy_smi_ok()) {
        return PL_ETH_HEALTH_PHY;
    }

    return PL_ETH_HEALTH_OK;
}

/* ---------------------------------------------------------------------------
 * 中断服务：仅清标志，不取描述符、不调 LwIP、不打日志（docs/②架构契约/②接口契约.md §6.1）
 * ------------------------------------------------------------------------ */
extern "C" void ETH_IRQHandler(void)
{
    uint32_t stat = ETH->DMASR;

    if ((stat & ETH_DMA_FLAG_R) != 0U) {
        ETH->DMASR = ETH_DMA_FLAG_R;    /* 帧由 NetAO 的 pl_net_poll 批量取走 */
        if (s_rx_cb != NULL) {
            s_rx_cb(s_rx_ctx);          /* ISR 上下文：只允许投事件 */
        }
    }
    if ((stat & ETH_DMA_FLAG_T) != 0U) {
        ETH->DMASR = ETH_DMA_FLAG_T;
    }
    if ((stat & ETH_DMA_FLAG_AIS) != 0U) {
        if ((stat & ETH_DMA_FLAG_RBU) != 0U) {
            s_rx_rbu_irq = true;
            ETH->DMASR = ETH_DMA_FLAG_RBU;
        }
        if ((stat & ETH_DMASR_FBES) != 0U) {
            s_dma_fatal = true;
            ETH->DMASR = ETH_DMASR_FBES;
        }
        if ((stat & ETH_DMASR_EBS) != 0U) {
            s_dma_fatal = true;
            ETH->DMASR = ETH_DMASR_EBS;
        }
        ETH->DMASR = ETH_DMA_FLAG_AIS;
    }
    if ((stat & ETH_DMA_FLAG_NIS) != 0U) {
        ETH->DMASR = ETH_DMA_FLAG_NIS;
    }
}

extern "C" void ETH_WKUP_IRQHandler(void)
{
    /* 唤醒中断不启用，空实现覆盖 weak Default_Handler */
}

hw_pl_initcall(pl_eth_init);
