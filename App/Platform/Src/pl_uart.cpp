/**
 * @file    pl_uart.cpp
 * @brief   USART1/3/7/8 中断发送 + 中断接收；契约见 pl_uart.h
 *
 * 本文件实现契约 ①②③④⑤；接收路径先用 RXNE 中断入环，DMA circular 见 docs/02 §4.1
 * 的后续阶段。USART7 需 AFIO 重映射（PCFR2 写 01b）；USART8 半双工由 dir_cb
 * 驱动 DE（PE7），发送首字节前置高、末字节 TC 后置低。
 * 详见 docs/02_HAL_BSP接口设计.md §4.1
 */

#include "pl_uart.h"

#include <stddef.h>

#include "board_config.h"
#include "board_pins.h"
#include "ch32v4x7.h"
#include "ch32v4x7_rcc.h"
#include "initcall.h"
#include "pl_gpio.h"
#include "pl_irq.h"
#include "pl_sys.h"
#include "pl_tick.h"

#if ((BOARD_UART_TX_RING & (BOARD_UART_TX_RING - 1U)) != 0U) || (BOARD_UART_TX_RING > 32768U)
#error "BOARD_UART_TX_RING must be a power of two, <= 32768"
#endif
#if ((BOARD_UART_RX_RING & (BOARD_UART_RX_RING - 1U)) != 0U) || (BOARD_UART_RX_RING > 32768U)
#error "BOARD_UART_RX_RING must be a power of two, <= 32768"
#endif

#define UART_TX_MASK        (BOARD_UART_TX_RING - 1U)
#define UART_RX_MASK        (BOARD_UART_RX_RING - 1U)
#define UART_DATA_MASK      (0xFFU)
#define UART_BRR_MAX        (0xFFFFU)
#define AUTOBAUD_MAX_IV     (64U)       /**< 自适应波特率边沿采样上限（中值样本数） */
#define AUTOBAUD_MIN_CYCLES (200U)      /**< 1M bps @200MHz 的位宽下限（轮询分辨率） */

/* GPIO 端口表：测量循环直接读 INDR，避免 -O0 下函数调用开销（数十周期
   会直接变成位宽测量抖动，115200 下约 2%） */
static GPIO_TypeDef *const s_gpio_port[PL_PORT_MAX] = {GPIOA, GPIOB, GPIOC, GPIOD, GPIOE};

typedef struct {
    USART_TypeDef *reg;             /**< 寄存器基址，非 NULL 表示实例存在 */
    pl_uart_id_t id;                /**< 实例编号（autobaud 重配用） */
    uint8_t pclk_bus;               /**< 0=APB1，1=APB2 */
    uint16_t irq_n;                 /**< PFIC 中断号 */
    pl_port_t tx_port;              /**< TX 引脚端口（GPIO 配置/自动波特率测量用） */
    uint8_t tx_pin;
    pl_port_t rx_port;              /**< RX 引脚端口 */
    uint8_t rx_pin;
    bool needs_remap;               /**< USART7：AFIO PCFR2 写 01b */
    uint32_t baud;                  /**< 当前波特率 */
    uint32_t brr_pclk;              /**< 计算 BRR 时的 PCLK；运行时时钟回退后用于强制重算 */
    uint8_t data_bits;              /**< 固定 8 */
    uint8_t stop_bits;              /**< 1 或 2 */
    pl_uart_parity_t parity;        /**< 校验方式 */
    bool half_duplex;               /**< USART8：DE 由 dir_cb 控制 */
    volatile uint16_t tx_head;      /**< 生产者写入位置 */
    volatile uint16_t tx_tail;      /**< ISR 读取位置 */
    volatile uint16_t rx_head;      /**< ISR 写入位置 */
    volatile uint16_t rx_tail;      /**< 消费者读取位置 */
    volatile bool tx_active;        /**< true = 已启动发送且尚未完成 */
    volatile uint32_t overrun;      /**< RX 环溢出丢弃计数 */
    pl_uart_dir_fn_t dir_cb;        /**< 半双工方向回调，可为 NULL */
    pl_uart_rx_notify_t rx_notify;  /**< 接收通知，可为 NULL */
    void *rx_ctx;                   /**< 通知回调上下文 */
    bool initialized;               /**< 已配置 */
    uint8_t tx_buf[BOARD_UART_TX_RING];
    uint8_t rx_buf[BOARD_UART_RX_RING];
} uart_ctx_t;

/* 实例表：引脚与重映射需求来自 board_pins.h（docs/02 §4.1/§4.2 口映射） */
static uart_ctx_t s_uart[PL_UART_MAX] = {
    [PL_UART1] = { .reg = USART1, .id = PL_UART1, .pclk_bus = 1U, .irq_n = (uint16_t)USART1_IRQn,
                   .tx_port = (pl_port_t)BOARD_USART1_TX_PORT, .tx_pin = BOARD_USART1_TX_PIN,
                   .rx_port = (pl_port_t)BOARD_USART1_RX_PORT, .rx_pin = BOARD_USART1_RX_PIN,
                   .needs_remap = false },
    [PL_UART3] = { .reg = USART3, .id = PL_UART3, .pclk_bus = 0U, .irq_n = (uint16_t)USART3_IRQn,
                   .tx_port = (pl_port_t)BOARD_USART3_TX_PORT, .tx_pin = BOARD_USART3_TX_PIN,
                   .rx_port = (pl_port_t)BOARD_USART3_RX_PORT, .rx_pin = BOARD_USART3_RX_PIN,
                   .needs_remap = false },
    [PL_UART7] = { .reg = USART7, .id = PL_UART7, .pclk_bus = 0U, .irq_n = (uint16_t)USART7_IRQn,
                   .tx_port = (pl_port_t)BOARD_USART7_TX_PORT, .tx_pin = BOARD_USART7_TX_PIN,
                   .rx_port = (pl_port_t)BOARD_USART7_RX_PORT, .rx_pin = BOARD_USART7_RX_PIN,
                   .needs_remap = true },
    [PL_UART8] = { .reg = USART8, .id = PL_UART8, .pclk_bus = 0U, .irq_n = (uint16_t)USART8_IRQn,
                   .tx_port = (pl_port_t)BOARD_USART8_TX_PORT, .tx_pin = BOARD_USART8_TX_PIN,
                   .rx_port = (pl_port_t)BOARD_USART8_RX_PORT, .rx_pin = BOARD_USART8_RX_PIN,
                   .needs_remap = false },
};

static uint16_t tx_count(const uart_ctx_t *ctx)
{
    return (uint16_t)(((uint16_t)(ctx->tx_head - ctx->tx_tail)) & UART_TX_MASK);
}

static uint16_t rx_count(const uart_ctx_t *ctx)
{
    return (uint16_t)(((uint16_t)(ctx->rx_head - ctx->rx_tail)) & UART_RX_MASK);
}

static uart_ctx_t *ctx_from_handle(pl_uart_handle_t h)
{
    uart_ctx_t *ctx = (uart_ctx_t *)h;

    if ((ctx == NULL) || (ctx < &s_uart[0]) || (ctx >= &s_uart[PL_UART_MAX])) {
        return NULL;
    }
    if ((!ctx->initialized) || (ctx->reg == NULL)) {
        return NULL;
    }

    return ctx;
}

static uint32_t calc_brr(uint32_t pclk, uint32_t baud)
{
    uint64_t divider = ((uint64_t)25U * (uint64_t)pclk) / ((uint64_t)4U * (uint64_t)baud);
    uint32_t brr = (uint32_t)(divider / 100U) << 4;
    uint32_t frac = (uint32_t)(divider - ((uint64_t)100U * (uint64_t)(brr >> 4)));

    frac = ((frac * 16U) + 50U) / 100U;
    if (frac > 0x0FU) {
        brr += 1U << 4;
    }
    else {
        brr |= frac & 0x0FU;
    }

    return brr;
}

/* 外设时钟：USART1 在 PB2，USART3/7/8 在 PB1（ch32v4x7_rcc.h） */
static void uart_clk_enable(const uart_ctx_t *ctx)
{
    if (ctx->pclk_bus == 0U) {
        if (ctx->reg == USART3) {
            RCC->PB1PCENR |= RCC_PB1Periph_USART3;
        }
        else if (ctx->reg == USART7) {
            RCC->PB1PCENR |= RCC_PB1Periph_USART7;
        }
        else if (ctx->reg == USART8) {
            RCC->PB1PCENR |= RCC_PB1Periph_USART8;
        }
    }
    else {
        RCC->PB2PCENR |= RCC_PB2Periph_USART1;
    }
}

/* USART7：AFIO PCFR2 重映射位写 01b → PA6=TX / PA7=RX（docs/02 §4.1 约束 1）。
   AFIO 寄存器在 PB2 总线，先使能时钟再写。 */
static void uart_apply_remap(const uart_ctx_t *ctx)
{
    if (!ctx->needs_remap) {
        return;
    }
    RCC->PB2PCENR |= RCC_PB2Periph_AFIO;
    AFIO->PCFR2 = (AFIO->PCFR2 & ~AFIO_PCFR2_USART7_REMAP) | AFIO_PCFR2_USART7_REMAP_0;
}

pl_uart_handle_t pl_uart_get(pl_uart_id_t id)
{
    if ((id < PL_UART_MAX) && (s_uart[id].reg != NULL)) {
        return (pl_uart_handle_t)&s_uart[id];
    }

    return NULL;
}

err_t pl_uart_setup(pl_uart_id_t id, const pl_uart_cfg_t *cfg)
{
    uart_ctx_t *ctx = NULL;
    uint32_t pclk = 0U;
    uint32_t brr = 0U;
    uint32_t actual = 0U;
    uint32_t diff = 0U;
    uint16_t ctlr1 = 0U;

    if ((id >= PL_UART_MAX) || (cfg == NULL)) {
        return ERR_PARAM;
    }
    ctx = &s_uart[id];
    if (ctx->reg == NULL) {
        return ERR_UNSUPPORTED;
    }
    if ((cfg->baud == 0U) || (cfg->data_bits != 8U) || (cfg->stop_bits < 1U) ||
        (cfg->stop_bits > 2U)) {
        return ERR_PARAM;
    }
    if (cfg->remap != ctx->needs_remap) {
        return ERR_PARAM;           /* USART7 必须 true，其余必须 false */
    }
    if (cfg->half_duplex && (id != PL_UART8)) {
        return ERR_PARAM;           /* 本阶段仅 USART8 支持半双工 */
    }
    if (cfg->half_duplex && (ctx->dir_cb == NULL)) {
        return ERR_STATE;           /* 半双工必须先注册 DE 回调（docs/02 §4.1 约束 2） */
    }

    pclk = pl_sys_pclk_hz((uint8_t)ctx->pclk_bus);
    if (pclk == 0U) {
        return ERR_STATE;
    }

    brr = calc_brr(pclk, cfg->baud);
    if ((brr == 0U) || (brr > UART_BRR_MAX)) {
        return ERR_PARAM;
    }

    actual = pclk / brr;
    diff = (actual > cfg->baud) ? (actual - cfg->baud) : (cfg->baud - actual);
    if ((diff * 100U) > (cfg->baud * 2U)) {
        return ERR_PARAM;
    }

    if (ctx->initialized) {
        if ((ctx->baud == cfg->baud) && (ctx->stop_bits == cfg->stop_bits) &&
            (ctx->parity == cfg->parity) && (ctx->half_duplex == cfg->half_duplex) &&
            (ctx->brr_pclk == pclk)) {
            return ERR_OK;
        }
        if ((tx_count(ctx) != 0U) || ctx->tx_active) {
            return ERR_BUSY;
        }
    }
    else {
        uart_clk_enable(ctx);
        uart_apply_remap(ctx);
        (void)pl_gpio_config_af(ctx->tx_port, ctx->tx_pin, 0U);
        (void)pl_gpio_config(ctx->rx_port, ctx->rx_pin, PL_GPIO_IN_FLOAT, PL_PULL_NONE);
        (void)pl_irq_set_priority((uint16_t)ctx->irq_n, PL_IRQ_PRIO_UART_RX);
        (void)pl_irq_enable_irq((uint16_t)ctx->irq_n);
    }

    ctlr1 = (uint16_t)(USART_CTLR1_UE | USART_CTLR1_TE | USART_CTLR1_RE |
                       USART_CTLR1_RXNEIE);
    if (cfg->parity != PL_UART_PARITY_NONE) {
        ctlr1 |= (uint16_t)USART_CTLR1_PCE;
        if (cfg->parity == PL_UART_PARITY_ODD) {
            ctlr1 |= (uint16_t)USART_CTLR1_PS;
        }
    }

    ctx->reg->CTLR1 = 0U;
    ctx->reg->CTLR2 = (uint16_t)((cfg->stop_bits == 2U) ? USART_CTLR2_STOP_1 : 0U);
    ctx->reg->BRR = (uint16_t)brr;
    ctx->reg->CTLR1 = ctlr1;
    ctx->baud = cfg->baud;
    ctx->data_bits = cfg->data_bits;
    ctx->stop_bits = cfg->stop_bits;
    ctx->parity = cfg->parity;
    ctx->half_duplex = cfg->half_duplex;
    ctx->brr_pclk = pclk;
    ctx->initialized = true;

    return ERR_OK;
}

void pl_uart_init(void)
{
    pl_uart_cfg_t cfg = {};

    cfg.baud = BOARD_UART_BAUD;
    cfg.data_bits = 8U;
    cfg.parity = PL_UART_PARITY_NONE;
    cfg.stop_bits = 1U;
    cfg.remap = false;
    cfg.half_duplex = false;

    /* 初始化失败不阻塞启动；USART1 是唯一日志口，后续 API 返回 ERR_STATE */
    (void)pl_uart_setup(PL_UART1, &cfg);
}

err_t pl_uart_set_dir_cb(pl_uart_handle_t h, pl_uart_dir_fn_t cb)
{
    uart_ctx_t *ctx = (uart_ctx_t *)h;

    if ((ctx == NULL) || (ctx < &s_uart[0]) || (ctx >= &s_uart[PL_UART_MAX])) {
        return ERR_PARAM;
    }

    ctx->dir_cb = cb;
    return ERR_OK;
}

err_t pl_uart_set_rx_notify(pl_uart_handle_t h, pl_uart_rx_notify_t cb, void *ctx_in)
{
    uart_ctx_t *ctx = (uart_ctx_t *)h;

    if ((ctx == NULL) || (ctx < &s_uart[0]) || (ctx >= &s_uart[PL_UART_MAX])) {
        return ERR_PARAM;
    }

    ctx->rx_notify = cb;
    ctx->rx_ctx = ctx_in;
    return ERR_OK;
}

err_t pl_uart_write(pl_uart_handle_t h, const void *buf, uint32_t len)
{
    uart_ctx_t *ctx = ctx_from_handle(h);
    const uint8_t *src = (const uint8_t *)buf;
    uint32_t free_bytes = 0U;
    uint32_t i = 0U;
    uint32_t irq_state = 0U;

    if ((ctx == NULL) || ((buf == NULL) && (len != 0U))) {
        return ERR_PARAM;
    }
    if (len == 0U) {
        return ERR_OK;
    }

    irq_state = pl_irq_save();
    free_bytes = (uint32_t)(BOARD_UART_TX_RING - 1U) - (uint32_t)tx_count(ctx);
    if (len > free_bytes) {
        pl_irq_restore(irq_state);
        return ERR_BUSY;
    }

    for (i = 0U; i < len; i++) {
        ctx->tx_buf[ctx->tx_head] = src[i];
        ctx->tx_head = (uint16_t)((ctx->tx_head + 1U) & UART_TX_MASK);
    }

    if (!ctx->tx_active) {
        ctx->tx_active = true;
        if (ctx->dir_cb != NULL) {
            ctx->dir_cb(true);      /* DE 先置高再写首字节（首字节前即完成 GPIO 写） */
        }
        ctx->reg->DATAR = (uint16_t)ctx->tx_buf[ctx->tx_tail];
        ctx->tx_tail = (uint16_t)((ctx->tx_tail + 1U) & UART_TX_MASK);
        ctx->reg->CTLR1 |= USART_CTLR1_TXEIE;
    }
    pl_irq_restore(irq_state);

    return ERR_OK;
}

err_t pl_uart_write_wait(pl_uart_handle_t h, const void *buf, uint32_t len, uint32_t timeout_ms)
{
    uint32_t start = pl_tick_ms();
    err_t ret = ERR_BUSY;

    for (;;) {
        ret = pl_uart_write(h, buf, len);
        if (ret != ERR_BUSY) {
            return ret;
        }
        if ((int32_t)(pl_tick_ms() - start) >= (int32_t)timeout_ms) {
            return ERR_TIMEOUT;
        }
    }
}

uint32_t pl_uart_tx_free(pl_uart_handle_t h)
{
    uart_ctx_t *ctx = ctx_from_handle(h);
    uint32_t irq_state = 0U;
    uint32_t free_bytes = 0U;

    if (ctx == NULL) {
        return 0U;
    }

    irq_state = pl_irq_save();
    free_bytes = (uint32_t)(BOARD_UART_TX_RING - 1U) - (uint32_t)tx_count(ctx);
    pl_irq_restore(irq_state);

    return free_bytes;
}

err_t pl_uart_flush(pl_uart_handle_t h, uint32_t timeout_ms)
{
    uart_ctx_t *ctx = ctx_from_handle(h);
    uint32_t start = pl_tick_ms();

    if (ctx == NULL) {
        return ERR_PARAM;
    }

    while ((tx_count(ctx) != 0U) || ctx->tx_active) {
        if ((int32_t)(pl_tick_ms() - start) >= (int32_t)timeout_ms) {
            return ERR_TIMEOUT;
        }
    }

    return ERR_OK;
}

int32_t pl_uart_read(pl_uart_handle_t h, void *buf, uint32_t len)
{
    uart_ctx_t *ctx = ctx_from_handle(h);
    uint8_t *dst = (uint8_t *)buf;
    uint32_t i = 0U;
    uint32_t irq_state = 0U;
    uint16_t available = 0U;

    if ((ctx == NULL) || ((buf == NULL) && (len != 0U))) {
        return ERR_PARAM;
    }

    irq_state = pl_irq_save();
    available = rx_count(ctx);
    if ((uint32_t)available < len) {
        len = (uint32_t)available;
    }
    for (i = 0U; i < len; i++) {
        dst[i] = ctx->rx_buf[ctx->rx_tail];
        ctx->rx_tail = (uint16_t)((ctx->rx_tail + 1U) & UART_RX_MASK);
    }
    pl_irq_restore(irq_state);

    return (int32_t)len;
}

uint32_t pl_uart_rx_available(pl_uart_handle_t h)
{
    uart_ctx_t *ctx = ctx_from_handle(h);
    uint32_t count = 0U;
    uint32_t irq_state = 0U;

    if (ctx == NULL) {
        return 0U;
    }

    irq_state = pl_irq_save();
    count = (uint32_t)rx_count(ctx);
    pl_irq_restore(irq_state);

    return count;
}

err_t pl_uart_rx_flush(pl_uart_handle_t h)
{
    uart_ctx_t *ctx = ctx_from_handle(h);
    uint32_t irq_state = 0U;

    if (ctx == NULL) {
        return ERR_PARAM;
    }

    irq_state = pl_irq_save();
    ctx->rx_tail = ctx->rx_head;
    ctx->overrun = 0U;
    pl_irq_restore(irq_state);

    return ERR_OK;
}

uint32_t pl_uart_overruns(pl_uart_handle_t h)
{
    uart_ctx_t *ctx = ctx_from_handle(h);

    return (ctx == NULL) ? 0U : (uint32_t)ctx->overrun;
}

err_t pl_uart_set_baud(pl_uart_handle_t h, uint32_t baud)
{
    uart_ctx_t *ctx = ctx_from_handle(h);
    pl_uart_cfg_t cfg = {};

    if ((ctx == NULL) || (baud == 0U)) {
        return ERR_PARAM;
    }
    if ((tx_count(ctx) != 0U) || ctx->tx_active) {
        return ERR_BUSY;
    }

    cfg.baud = baud;
    cfg.data_bits = ctx->data_bits;
    cfg.parity = ctx->parity;
    cfg.stop_bits = ctx->stop_bits;
    cfg.remap = ctx->needs_remap;
    cfg.half_duplex = ctx->half_duplex;

    return pl_uart_setup(ctx->id, &cfg);
}

uint32_t pl_uart_get_baud(pl_uart_handle_t h)
{
    uart_ctx_t *ctx = ctx_from_handle(h);

    return (ctx == NULL) ? 0U : ctx->baud;
}

err_t pl_uart_autobaud(pl_uart_handle_t h, uint32_t *baud_out, uint32_t timeout_ms)
{
    uart_ctx_t *ctx = ctx_from_handle(h);
    uint32_t iv[AUTOBAUD_MAX_IV];
    uint32_t pclk = 0U;
    uint32_t prev_cy = 0U;
    uint32_t now_cy = 0U;
    uint32_t min_cy = 0U;
    uint32_t near = 0U;
    uint32_t intervals = 0U;
    uint32_t i = 0U;
    bool prev = false;
    bool now = false;
    uint32_t baud = 0U;
    uint32_t max_cycles = 0U;
    uint32_t start_cy = 0U;
    pl_uart_cfg_t cfg = {};
    err_t err = ERR_OK;
    GPIO_TypeDef *gpio = NULL;
    uint8_t pin = 0U;

    if (ctx == NULL) {
        return ERR_PARAM;
    }
    if ((uint32_t)ctx->rx_port >= (uint32_t)PL_PORT_MAX) {
        return ERR_PARAM;
    }
    gpio = s_gpio_port[ctx->rx_port];
    pin = (uint8_t)ctx->rx_pin;
    if ((tx_count(ctx) != 0U) || ctx->tx_active) {
        return ERR_BUSY;
    }
    if (timeout_ms == 0U) {
        return ERR_PARAM;
    }
    pclk = pl_sys_clk_hz();     /* HCLK = mcycle 计数频率 */
    if (pclk == 0U) {
        return ERR_STATE;
    }
    /* 测量循环内用 mcycle 判超时：-O0 下每轮调 pl_tick_ms 的开销占 115200
       位宽的 10% 以上，是位宽抖动的最大来源。300ms 预算 ≈ 60M 周期 < 2^31。 */
    max_cycles = (uint32_t)(((uint64_t)pclk * (uint64_t)timeout_ms) / 1000U);

    /* 关 RXNE 中断：测量期间按旧波特率解码的乱码不进环；重配外设时一并清标志 */
    ctx->reg->CTLR1 &= (uint16_t)~USART_CTLR1_RXNEIE;

    /* 等起始位下降沿（总线空闲为高）：直读 INDR，缩短观测延迟 */
    __asm__ volatile("csrr %0, mcycle" : "=r"(start_cy));
    prev = ((gpio->INDR >> pin) & 1U) != 0U;
    while (prev) {
        prev = ((gpio->INDR >> pin) & 1U) != 0U;
        __asm__ volatile("csrr %0, mcycle" : "=r"(now_cy));
        if ((uint32_t)(now_cy - start_cy) >= max_cycles) {
            ctx->reg->CTLR1 |= USART_CTLR1_RXNEIE;
            return ERR_TIMEOUT;
        }
    }
    __asm__ volatile("csrr %0, mcycle" : "=r"(prev_cy));

    /* 采样 0x55 的连续边沿：LSB 先发、每位翻转，相邻边沿间隔恒为 1 位宽。
       tick 抢占只会拉长个别间隔，由中值滤波（下方）剔除。 */
    while (intervals < AUTOBAUD_MAX_IV) {
        now = ((gpio->INDR >> pin) & 1U) != 0U;
        if (now != prev) {
            __asm__ volatile("csrr %0, mcycle" : "=r"(now_cy));
            iv[intervals] = now_cy - prev_cy;
            if ((min_cy == 0U) || (iv[intervals] < min_cy)) {
                min_cy = iv[intervals];
            }
            intervals++;
            prev_cy = now_cy;
            prev = now;
        }
        __asm__ volatile("csrr %0, mcycle" : "=r"(now_cy));
        if ((uint32_t)(now_cy - start_cy) >= max_cycles) {
            break;
        }
    }

    if (intervals < 4U) {
        /* 有效 0x55 至少 4 个边沿（半个字节） */
        ctx->reg->CTLR1 |= USART_CTLR1_RXNEIE;
        return (intervals == 0U) ? ERR_TIMEOUT : ERR_IO;
    }

    /* 中值滤波：0x55 相邻边沿间隔恒为 1 位宽；tick 抢占/中断只会拉长个别
       样本。取中值既剔除离群样本，又不引入最小值法的系统性偏低——最小值
       会被单次最短观测延迟（约一个轮询周期）拉低，实测 9600 测成 9722
       （偏低 1.3%）。加 ±25% 一致性校验，防止噪声主导中值。 */
    for (i = 1U; i < intervals; i++) {
        uint32_t key = iv[i];
        uint32_t j = i;

        while ((j > 0U) && (iv[j - 1U] > key)) {
            iv[j] = iv[j - 1U];
            j--;
        }
        iv[j] = key;
    }
    min_cy = iv[intervals / 2U];
    for (i = 0U; i < intervals; i++) {
        if ((iv[i] >= ((min_cy * 3U) / 4U)) && (iv[i] <= ((min_cy * 5U) / 4U))) {
            near++;
        }
    }
    if (near < (intervals / 3U)) {
        /* 间隔离散度过大：疑似噪声或非 0x55 数据 */
        ctx->reg->CTLR1 |= USART_CTLR1_RXNEIE;
        return ERR_IO;
    }

    /* BRR = USARTDIV×16 = 每位周期数：按周期数直算，自动补偿双方频率误差 */
    if (min_cy > UART_BRR_MAX) {        /* 波特率过低（200MHz 下 < 约 3052 bps），超出 BRR 表示范围 */
        ctx->reg->CTLR1 |= USART_CTLR1_RXNEIE;
        return ERR_PARAM;
    }
    if (min_cy < AUTOBAUD_MIN_CYCLES) {
        /* 波特率过高（200MHz 下 > 1M bps），轮询采样分辨率不足 */
        ctx->reg->CTLR1 |= USART_CTLR1_RXNEIE;
        return ERR_PARAM;
    }

    baud = pclk / min_cy;

    cfg.baud = baud;
    cfg.data_bits = ctx->data_bits;
    cfg.parity = ctx->parity;
    cfg.stop_bits = ctx->stop_bits;
    cfg.remap = ctx->needs_remap;
    cfg.half_duplex = ctx->half_duplex;
    err = pl_uart_setup(ctx->id, &cfg);
    if (err != ERR_OK) {
        /* setup 校验失败发生在写寄存器之前：恢复 RXNE 中断 */
        ctx->reg->CTLR1 |= USART_CTLR1_RXNEIE;
        return err;
    }

    (void)pl_uart_rx_flush(h);
    if (baud_out != NULL) {
        *baud_out = baud;
    }

    return ERR_OK;
}

err_t pl_uart_stop(pl_uart_handle_t h)
{
    uart_ctx_t *ctx = ctx_from_handle(h);

    if (ctx == NULL) {
        return ERR_PARAM;
    }

    ctx->reg->CTLR1 &= (uint16_t)~(USART_CTLR1_TXEIE | USART_CTLR1_TCIE | USART_CTLR1_RXNEIE |
                                   USART_CTLR1_TE | USART_CTLR1_RE | USART_CTLR1_UE);
    ctx->tx_active = false;
    ctx->tx_head = 0U;
    ctx->tx_tail = 0U;
    ctx->initialized = false;

    return ERR_OK;
}

/* 共用中断服务：实例指针由各向量处理器传入（docs/02 §4.1） */
static void uart_isr(uart_ctx_t *ctx)
{
    uint16_t stat = 0U;
    uint8_t byte = 0U;

    if ((!ctx->initialized) || (ctx->reg == NULL)) {
        return;
    }

    stat = ctx->reg->STATR;

    if ((stat & USART_STATR_RXNE) != 0U) {
        byte = (uint8_t)(ctx->reg->DATAR & UART_DATA_MASK);
        if (rx_count(ctx) < (BOARD_UART_RX_RING - 1U)) {
            ctx->rx_buf[ctx->rx_head] = byte;
            ctx->rx_head = (uint16_t)((ctx->rx_head + 1U) & UART_RX_MASK);
            if (ctx->rx_notify != NULL) {
                ctx->rx_notify(ctx->rx_ctx);
            }
        }
        else {
            ctx->overrun++;
        }
    }

    if (((stat & USART_STATR_TXE) != 0U) && ((ctx->reg->CTLR1 & USART_CTLR1_TXEIE) != 0U)) {
        if (tx_count(ctx) != 0U) {
            ctx->reg->DATAR = (uint16_t)ctx->tx_buf[ctx->tx_tail];
            ctx->tx_tail = (uint16_t)((ctx->tx_tail + 1U) & UART_TX_MASK);
        }
        if (tx_count(ctx) == 0U) {
            ctx->reg->CTLR1 &= (uint16_t)~USART_CTLR1_TXEIE;
            ctx->reg->CTLR1 |= USART_CTLR1_TCIE;
        }
    }

    if (((stat & USART_STATR_TC) != 0U) && ((ctx->reg->CTLR1 & USART_CTLR1_TCIE) != 0U)) {
        ctx->reg->STATR = (uint16_t)~USART_STATR_TC;
        ctx->reg->CTLR1 &= (uint16_t)~USART_CTLR1_TCIE;
        ctx->tx_active = false;
        if (ctx->dir_cb != NULL) {
            ctx->dir_cb(false);     /* 末字节移位完成：释放总线（DE 拉低） */
        }
    }
}

extern "C" void USART1_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));
extern "C" void USART1_IRQHandler(void)
{
    uart_isr(&s_uart[PL_UART1]);
}

extern "C" void USART3_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));
extern "C" void USART3_IRQHandler(void)
{
    uart_isr(&s_uart[PL_UART3]);
}

extern "C" void USART7_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));
extern "C" void USART7_IRQHandler(void)
{
    uart_isr(&s_uart[PL_UART7]);
}

extern "C" void USART8_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));
extern "C" void USART8_IRQHandler(void)
{
    uart_isr(&s_uart[PL_UART8]);
}

hw_pl_initcall(pl_uart_init);
