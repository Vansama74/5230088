/**
 * @file    pl_uart.c
 * @brief   USART1 中断发送 + 中断接收；契约见 pl_uart.h
 *
 * 本文件实现契约 ①②③；接收路径先用 RXNE 中断入环，DMA circular 见 docs/02 §4.1
 * 的后续阶段。详见 docs/02_HAL_BSP接口设计.md §4.1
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

typedef struct {
    USART_TypeDef *reg;             /**< 寄存器基址，非 NULL 表示实例存在 */
    uint32_t pclk_bus;              /**< 0=APB1，1=APB2 */
    uint32_t baud;                  /**< 当前波特率 */
    uint32_t brr_pclk;              /**< 计算 BRR 时的 PCLK；运行时时钟回退后用于强制重算 */
    uint8_t data_bits;              /**< 固定 8 */
    uint8_t stop_bits;              /**< 1 或 2 */
    pl_uart_parity_t parity;        /**< 校验方式 */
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

static uart_ctx_t s_uart1 = {
    .reg = USART1,
    .pclk_bus = 1U,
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

    if ((ctx == NULL) || (!ctx->initialized) || (ctx->reg == NULL)) {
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

pl_uart_handle_t pl_uart_get(pl_uart_id_t id)
{
    if (id == PL_UART1) {
        return (pl_uart_handle_t)&s_uart1;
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

    if (cfg == NULL) {
        return ERR_PARAM;
    }
    if (id != PL_UART1) {
        return ERR_UNSUPPORTED;
    }
    if ((cfg->baud == 0U) || (cfg->data_bits != 8U) || (cfg->stop_bits < 1U) ||
        (cfg->stop_bits > 2U) || cfg->remap || cfg->half_duplex) {
        return ERR_PARAM;
    }
    if (cfg->parity != PL_UART_PARITY_NONE) {
        return ERR_UNSUPPORTED;
    }

    ctx = &s_uart1;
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
            (ctx->parity == cfg->parity) && (ctx->brr_pclk == pclk)) {
            return ERR_OK;
        }
        if ((tx_count(ctx) != 0U) || ctx->tx_active) {
            return ERR_BUSY;
        }
    }
    else {
        (void)pl_gpio_config_af((pl_port_t)BOARD_USART1_TX_PORT, BOARD_USART1_TX_PIN, 0U);
        (void)pl_gpio_config((pl_port_t)BOARD_USART1_RX_PORT, BOARD_USART1_RX_PIN,
                            PL_GPIO_IN_FLOAT, PL_PULL_NONE);
        RCC->PB2PCENR |= RCC_PB2Periph_USART1;
        (void)pl_irq_set_priority((uint16_t)USART1_IRQn, PL_IRQ_PRIO_UART_RX);
        (void)pl_irq_enable_irq((uint16_t)USART1_IRQn);
    }

    ctx->reg->CTLR1 = 0U;
    ctx->reg->CTLR2 = (uint16_t)((cfg->stop_bits == 2U) ? USART_CTLR2_STOP_1 : 0U);
    ctx->reg->BRR = (uint16_t)brr;
    ctx->reg->CTLR1 = (uint16_t)(USART_CTLR1_UE | USART_CTLR1_TE | USART_CTLR1_RE |
                                 USART_CTLR1_RXNEIE);
    ctx->baud = cfg->baud;
    ctx->data_bits = cfg->data_bits;
    ctx->stop_bits = cfg->stop_bits;
    ctx->parity = cfg->parity;
    ctx->brr_pclk = pclk;
    ctx->initialized = true;

    return ERR_OK;
}

void pl_uart_init(void)
{
    pl_uart_cfg_t cfg = {0};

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

    if (ctx == NULL) {
        return ERR_PARAM;
    }

    ctx->dir_cb = cb;
    return ERR_OK;
}

err_t pl_uart_set_rx_notify(pl_uart_handle_t h, pl_uart_rx_notify_t cb, void *ctx_in)
{
    uart_ctx_t *ctx = (uart_ctx_t *)h;

    if (ctx == NULL) {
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
            ctx->dir_cb(true);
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

err_t pl_uart_set_baud(pl_uart_handle_t h, uint32_t baud)
{
    uart_ctx_t *ctx = ctx_from_handle(h);
    pl_uart_cfg_t cfg = {0};
    uint32_t brr = 0U;

    if ((ctx == NULL) || (baud == 0U)) {
        return ERR_PARAM;
    }
    if ((tx_count(ctx) != 0U) || ctx->tx_active) {
        return ERR_BUSY;
    }

    brr = calc_brr(pl_sys_pclk_hz((uint8_t)ctx->pclk_bus), baud);
    if ((brr == 0U) || (brr > UART_BRR_MAX)) {
        return ERR_PARAM;
    }

    cfg.baud = baud;
    cfg.data_bits = ctx->data_bits;
    cfg.parity = ctx->parity;
    cfg.stop_bits = ctx->stop_bits;

    return pl_uart_setup(PL_UART1, &cfg);
}

uint32_t pl_uart_get_baud(pl_uart_handle_t h)
{
    uart_ctx_t *ctx = ctx_from_handle(h);

    return (ctx == NULL) ? 0U : ctx->baud;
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

void USART1_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));

void USART1_IRQHandler(void)
{
    uart_ctx_t *ctx = &s_uart1;
    uint16_t stat = ctx->reg->STATR;
    uint8_t byte = 0U;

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
            ctx->dir_cb(false);
        }
    }
}

hw_pl_initcall(pl_uart_init);
