/**
 * @file    hal_usart.cpp
 * @brief   hal::Usart<N> 实现与四路中断入口；pl_uart.cpp 为 C 兼容垫片
 *
 * 契约见 hal_usart.hpp；实现语义与迁移前 pl_uart 完全一致（含自适应波特率
 * 的 RX 活动门控、mcycle 测量与中值滤波）。
 * 详见 docs/②架构契约/②接口契约.md（附录卷 II） §3.1、docs/②架构契约/②接口契约.md §4.1
 */

#include "hal_usart.hpp"

#include <cstddef>

#include "ch32v4x7.h"
#include "ch32v4x7_rcc.h"
#include "hal_clock.hpp"
#include "hal_gpio.hpp"
#include "hal_irq.hpp"
#include "hal_tick.hpp"
#include "initcall.h"

#if ((BOARD_UART_TX_RING & (BOARD_UART_TX_RING - 1U)) != 0U) || (BOARD_UART_TX_RING > 32768U)
#error "BOARD_UART_TX_RING must be a power of two, <= 32768"
#endif
#if ((BOARD_UART_RX_RING & (BOARD_UART_RX_RING - 1U)) != 0U) || (BOARD_UART_RX_RING > 32768U)
#error "BOARD_UART_RX_RING must be a power of two, <= 32768"
#endif

namespace hal
{
namespace detail
{

/* ---- chip access ----：外设基址与中断号映射（公开头前向声明的实现，M9-c） */
void *usart_reg(std::uint8_t n)
{
    return (n == 1U) ? static_cast<void *>(USART1)
                     : ((n == 3U) ? static_cast<void *>(USART3)
                                  : ((n == 7U) ? static_cast<void *>(USART7) : static_cast<void *>(USART8)));
}

std::uint16_t usart_irq(std::uint8_t n)
{
    return (n == 1U) ? static_cast<std::uint16_t>(USART1_IRQn)
                     : ((n == 3U) ? static_cast<std::uint16_t>(USART3_IRQn)
                                  : ((n == 7U) ? static_cast<std::uint16_t>(USART7_IRQn)
                                               : static_cast<std::uint16_t>(USART8_IRQn)));
}

} // namespace detail

namespace
{
constexpr std::uint32_t k_tx_mask = BOARD_UART_TX_RING - 1U;
constexpr std::uint32_t k_rx_mask = BOARD_UART_RX_RING - 1U;
constexpr std::uint32_t k_brr_max = 0xFFFFU;
constexpr std::uint32_t k_autobaud_max_iv = 64U;
constexpr std::uint32_t k_autobaud_min_cycles = 200U;

/* 非阻塞自适应波特率：USART1 RX=PA10 走 EXTI10 双沿，ISR 记录 mcycle 间隔。 */
volatile bool s_ab_active = false;
volatile bool s_ab_first = true;
volatile std::uint32_t s_ab_count = 0U;
volatile std::uint32_t s_ab_last_cy = 0U;
volatile std::uint32_t s_ab_iv[k_autobaud_max_iv];
std::uint32_t s_ab_start_cy = 0U;
std::uint32_t s_ab_timeout_cy = 0U;
std::uint32_t s_ab_pclk = 0U;

inline std::uint32_t read_mcycle()
{
    std::uint32_t v = 0U;

    __asm__ volatile("csrr %0, mcycle" : "=r"(v));
    return v;
}

void ab_exti_enable()
{
    RCC->PB2PCENR |= RCC_PB2Periph_AFIO;
    AFIO->EXTICR[2] = (AFIO->EXTICR[2] & ~AFIO_EXTICR3_EXTI10) | AFIO_EXTICR3_EXTI10_PA;
    EXTI->INTFR = EXTI_INTENR_MR10;
    EXTI->RTENR |= EXTI_RTENR_TR10;
    EXTI->FTENR |= EXTI_FTENR_TR10;
    EXTI->INTENR |= EXTI_INTENR_MR10;
    (void)hal::Irq::set_priority(static_cast<std::uint16_t>(EXTI15_10_IRQn), hal::IrqPrio::UartRx);
    (void)hal::Irq::enable_irq(static_cast<std::uint16_t>(EXTI15_10_IRQn));
}

void ab_exti_disable()
{
    EXTI->INTENR &= ~EXTI_INTENR_MR10;
    EXTI->RTENR &= ~EXTI_RTENR_TR10;
    EXTI->FTENR &= ~EXTI_FTENR_TR10;
    EXTI->INTFR = EXTI_INTENR_MR10;
    (void)hal::Irq::disable_irq(static_cast<std::uint16_t>(EXTI15_10_IRQn));
}

/* GPIO 端口表：测量循环直接读 INDR，避免 -O0 下函数调用开销 */
GPIO_TypeDef *const k_gpio_port[5] = {GPIOA, GPIOB, GPIOC, GPIOD, GPIOE};

std::uint32_t calc_brr(std::uint32_t pclk, std::uint32_t baud)
{
    std::uint64_t divider = (static_cast<std::uint64_t>(25U) * pclk) / (static_cast<std::uint64_t>(4U) * baud);
    std::uint32_t brr = static_cast<std::uint32_t>(divider / 100U) << 4;
    std::uint32_t frac = static_cast<std::uint32_t>(divider - (static_cast<std::uint64_t>(100U) * (brr >> 4)));

    frac = ((frac * 16U) + 50U) / 100U;
    if (frac > 0x0FU)
    {
        brr += 1U << 4;
    }
    else
    {
        brr |= frac & 0x0FU;
    }

    return brr;
}

void usart1_initcall(void)
{
    Usart<1>::instance().init();
}

} // namespace

std::uint16_t UsartBase::tx_count() const
{
    return static_cast<std::uint16_t>((tx_head_ - tx_tail_) & k_tx_mask);
}

std::uint16_t UsartBase::rx_count() const
{
    return static_cast<std::uint16_t>((rx_head_ - rx_tail_) & k_rx_mask);
}

void UsartBase::clk_enable()
{
    if (bus_ == 0U)
    {
        if (reg_ == USART3)
        {
            RCC->PB1PCENR |= RCC_PB1Periph_USART3;
        }
        else if (reg_ == USART7)
        {
            RCC->PB1PCENR |= RCC_PB1Periph_USART7;
        }
        else if (reg_ == USART8)
        {
            RCC->PB1PCENR |= RCC_PB1Periph_USART8;
        }
    }
    else
    {
        RCC->PB2PCENR |= RCC_PB2Periph_USART1;
    }
}

void UsartBase::apply_remap()
{
    if (!needs_remap_)
    {
        return;
    }
    RCC->PB2PCENR |= RCC_PB2Periph_AFIO;
    AFIO->PCFR2 = (AFIO->PCFR2 & ~AFIO_PCFR2_USART7_REMAP) | AFIO_PCFR2_USART7_REMAP_0;
}

void UsartBase::init()
{
    UsartCfg cfg{};

    cfg.baud = BOARD_UART_BAUD;
    cfg.data_bits = 8U;
    cfg.parity = Parity::None;
    cfg.stop_bits = 1U;
    cfg.remap = needs_remap_;
    cfg.half_duplex = false;

    /* 初始化失败不阻塞启动；USART1 是唯一日志口，后续 API 返回 ERR_STATE */
    (void)setup(cfg);
}

err_t UsartBase::setup(const UsartCfg &cfg)
{
    std::uint32_t pclk = 0U;
    std::uint32_t brr = 0U;
    std::uint32_t actual = 0U;
    std::uint32_t diff = 0U;
    std::uint16_t ctlr1 = 0U;

    if ((cfg.baud == 0U) || (cfg.data_bits != 8U) || (cfg.stop_bits < 1U) || (cfg.stop_bits > 2U))
    {
        return ERR_PARAM;
    }
    if (cfg.remap != needs_remap_)
    {
        return ERR_PARAM; /* USART7 必须 true，其余必须 false */
    }
    if (cfg.half_duplex && (id_ != 8U))
    {
        return ERR_PARAM; /* 仅 USART8 支持半双工 */
    }
    if (cfg.half_duplex && (dir_cb_ == nullptr))
    {
        return ERR_STATE; /* 半双工必须先注册 DE 回调 */
    }

    pclk = Clock::pclk_hz(bus_);
    if (pclk == 0U)
    {
        return ERR_STATE;
    }

    brr = calc_brr(pclk, cfg.baud);
    if ((brr == 0U) || (brr > k_brr_max))
    {
        return ERR_PARAM;
    }

    actual = pclk / brr;
    diff = (actual > cfg.baud) ? (actual - cfg.baud) : (cfg.baud - actual);
    if ((diff * 100U) > (cfg.baud * 2U))
    {
        return ERR_PARAM;
    }

    if (initialized_)
    {
        if ((baud_ == cfg.baud) && (stop_bits_ == cfg.stop_bits) && (parity_ == cfg.parity) &&
            (half_duplex_ == cfg.half_duplex) && (brr_pclk_ == pclk))
        {
            return ERR_OK;
        }
        if ((tx_count() != 0U) || tx_active_)
        {
            return ERR_BUSY;
        }
    }
    else
    {
        clk_enable();
        apply_remap();
        (void)gpio_detail::config(tx_port_, tx_pin_, GpioMode::AfPP, GpioPull::None);
        (void)gpio_detail::config(rx_port_, rx_pin_, GpioMode::InFloat, GpioPull::None);
        (void)Irq::set_priority(irq_, IrqPrio::UartRx);
        (void)Irq::enable_irq(irq_);
    }

    ctlr1 = static_cast<std::uint16_t>(USART_CTLR1_UE | USART_CTLR1_TE | USART_CTLR1_RE | USART_CTLR1_RXNEIE);
    if (cfg.parity != Parity::None)
    {
        ctlr1 |= static_cast<std::uint16_t>(USART_CTLR1_PCE);
        if (cfg.parity == Parity::Odd)
        {
            ctlr1 |= static_cast<std::uint16_t>(USART_CTLR1_PS);
        }
    }

    static_cast<USART_TypeDef *>(reg_)->CTLR1 = 0U;
    static_cast<USART_TypeDef *>(reg_)->CTLR2 =
        static_cast<std::uint16_t>((cfg.stop_bits == 2U) ? USART_CTLR2_STOP_1 : 0U);
    static_cast<USART_TypeDef *>(reg_)->BRR = static_cast<std::uint16_t>(brr);
    static_cast<USART_TypeDef *>(reg_)->CTLR1 = ctlr1;
    baud_ = cfg.baud;
    data_bits_ = cfg.data_bits;
    stop_bits_ = cfg.stop_bits;
    parity_ = cfg.parity;
    half_duplex_ = cfg.half_duplex;
    brr_pclk_ = pclk;
    initialized_ = true;

    return ERR_OK;
}

err_t UsartBase::set_dir_cb(DirFn cb)
{
    dir_cb_ = cb;
    return ERR_OK;
}

err_t UsartBase::set_rx_notify(RxNotify cb, void *ctx)
{
    rx_notify_ = cb;
    rx_ctx_ = ctx;
    return ERR_OK;
}

err_t UsartBase::write(const void *buf, std::uint32_t len)
{
    const auto *src = static_cast<const std::uint8_t *>(buf);
    std::uint32_t free_bytes = 0U;
    std::uint32_t i = 0U;
    std::uint32_t irq_state = 0U;

    if ((!initialized_) || ((buf == nullptr) && (len != 0U)))
    {
        return ERR_PARAM;
    }
    if (len == 0U)
    {
        return ERR_OK;
    }

    irq_state = Irq::save();
    free_bytes = (BOARD_UART_TX_RING - 1U) - tx_count();
    if (len > free_bytes)
    {
        Irq::restore(irq_state);
        return ERR_BUSY;
    }

    for (i = 0U; i < len; i++)
    {
        tx_buf_[tx_head_] = src[i];
        tx_head_ = static_cast<std::uint16_t>((tx_head_ + 1U) & k_tx_mask);
    }

    if (!tx_active_)
    {
        tx_active_ = true;
        if (dir_cb_ != nullptr)
        {
            dir_cb_(true); /* DE 先置高再写首字节 */
        }
        static_cast<USART_TypeDef *>(reg_)->DATAR = tx_buf_[tx_tail_];
        tx_tail_ = static_cast<std::uint16_t>((tx_tail_ + 1U) & k_tx_mask);
        static_cast<USART_TypeDef *>(reg_)->CTLR1 |= USART_CTLR1_TXEIE;
    }
    Irq::restore(irq_state);

    return ERR_OK;
}

err_t UsartBase::write_wait(const void *buf, std::uint32_t len, std::uint32_t timeout_ms)
{
    std::uint32_t start = Tick::ms();
    err_t ret = ERR_BUSY;

    for (;;)
    {
        ret = write(buf, len);
        if (ret != ERR_BUSY)
        {
            return ret;
        }
        if (static_cast<std::int32_t>(Tick::ms() - start) >= static_cast<std::int32_t>(timeout_ms))
        {
            return ERR_TIMEOUT;
        }
    }
}

std::uint32_t UsartBase::tx_free() const
{
    std::uint32_t irq_state = 0U;
    std::uint32_t free_bytes = 0U;

    irq_state = Irq::save();
    free_bytes = (BOARD_UART_TX_RING - 1U) - tx_count();
    Irq::restore(irq_state);

    return free_bytes;
}

err_t UsartBase::flush(std::uint32_t timeout_ms)
{
    std::uint32_t start = Tick::ms();

    if (!initialized_)
    {
        return ERR_PARAM;
    }

    while ((tx_count() != 0U) || tx_active_)
    {
        if (static_cast<std::int32_t>(Tick::ms() - start) >= static_cast<std::int32_t>(timeout_ms))
        {
            return ERR_TIMEOUT;
        }
    }

    return ERR_OK;
}

std::int32_t UsartBase::read(void *buf, std::uint32_t len)
{
    auto *dst = static_cast<std::uint8_t *>(buf);
    std::uint32_t i = 0U;
    std::uint32_t irq_state = 0U;
    std::uint16_t available = 0U;

    if ((!initialized_) || ((buf == nullptr) && (len != 0U)))
    {
        return ERR_PARAM;
    }

    irq_state = Irq::save();
    available = rx_count();
    if (static_cast<std::uint32_t>(available) < len)
    {
        len = available;
    }
    for (i = 0U; i < len; i++)
    {
        dst[i] = rx_buf_[rx_tail_];
        rx_tail_ = static_cast<std::uint16_t>((rx_tail_ + 1U) & k_rx_mask);
    }
    Irq::restore(irq_state);

    return static_cast<std::int32_t>(len);
}

std::uint32_t UsartBase::rx_available() const
{
    std::uint32_t irq_state = 0U;
    std::uint32_t count = 0U;

    if (!initialized_)
    {
        return 0U;
    }

    irq_state = Irq::save();
    count = rx_count();
    Irq::restore(irq_state);

    return count;
}

err_t UsartBase::rx_flush()
{
    std::uint32_t irq_state = 0U;

    if (!initialized_)
    {
        return ERR_PARAM;
    }

    irq_state = Irq::save();
    rx_tail_ = rx_head_;
    overrun_ = 0U;
    Irq::restore(irq_state);

    return ERR_OK;
}

std::uint32_t UsartBase::overruns() const
{
    return initialized_ ? overrun_ : 0U;
}

err_t UsartBase::set_baud(std::uint32_t baud)
{
    UsartCfg cfg{};

    if ((!initialized_) || (baud == 0U))
    {
        return ERR_PARAM;
    }
    if ((tx_count() != 0U) || tx_active_)
    {
        return ERR_BUSY;
    }

    cfg.baud = baud;
    cfg.data_bits = data_bits_;
    cfg.parity = parity_;
    cfg.stop_bits = stop_bits_;
    cfg.remap = needs_remap_;
    cfg.half_duplex = half_duplex_;

    return setup(cfg);
}

std::uint32_t UsartBase::baud() const
{
    return initialized_ ? baud_ : 0U;
}

err_t UsartBase::autobaud(std::uint32_t *baud_out, std::uint32_t timeout_ms)
{
    std::uint32_t iv[k_autobaud_max_iv];
    std::uint32_t pclk = 0U;
    std::uint32_t max_cycles = 0U;
    std::uint32_t start_cy = 0U;
    std::uint32_t prev_cy = 0U;
    std::uint32_t now_cy = 0U;
    std::uint32_t min_cy = 0U;
    std::uint32_t near_count = 0U;
    std::uint32_t intervals = 0U;
    std::uint32_t i = 0U;
    bool prev = false;
    bool now = false;
    std::uint32_t baud_now = 0U;
    UsartCfg cfg{};
    err_t err = ERR_OK;
    GPIO_TypeDef *gpio = nullptr;

    if (!initialized_)
    {
        return ERR_PARAM;
    }
    if ((tx_count() != 0U) || tx_active_)
    {
        return ERR_BUSY;
    }
    if (timeout_ms == 0U)
    {
        return ERR_PARAM;
    }
    if (rx_port_ >= 5U)
    {
        return ERR_PARAM;
    }
    gpio = k_gpio_port[rx_port_];
    pclk = Clock::hclk_hz();
    if (pclk == 0U)
    {
        return ERR_STATE;
    }
    max_cycles = static_cast<std::uint32_t>((static_cast<std::uint64_t>(pclk) * timeout_ms) / 1000U);

    static_cast<USART_TypeDef *>(reg_)->CTLR1 &= static_cast<std::uint16_t>(~USART_CTLR1_RXNEIE);

    __asm__ volatile("csrr %0, mcycle" : "=r"(start_cy));
    prev = ((gpio->INDR >> rx_pin_) & 1U) != 0U;
    while (prev)
    {
        prev = ((gpio->INDR >> rx_pin_) & 1U) != 0U;
        __asm__ volatile("csrr %0, mcycle" : "=r"(now_cy));
        if ((now_cy - start_cy) >= max_cycles)
        {
            static_cast<USART_TypeDef *>(reg_)->CTLR1 |= USART_CTLR1_RXNEIE;
            return ERR_TIMEOUT;
        }
    }
    __asm__ volatile("csrr %0, mcycle" : "=r"(prev_cy));

    while (intervals < k_autobaud_max_iv)
    {
        now = ((gpio->INDR >> rx_pin_) & 1U) != 0U;
        if (now != prev)
        {
            __asm__ volatile("csrr %0, mcycle" : "=r"(now_cy));
            iv[intervals] = now_cy - prev_cy;
            if ((min_cy == 0U) || (iv[intervals] < min_cy))
            {
                min_cy = iv[intervals];
            }
            intervals++;
            prev_cy = now_cy;
            prev = now;
        }
        __asm__ volatile("csrr %0, mcycle" : "=r"(now_cy));
        if ((now_cy - start_cy) >= max_cycles)
        {
            break;
        }
    }

    if (intervals < 4U)
    {
        static_cast<USART_TypeDef *>(reg_)->CTLR1 |= USART_CTLR1_RXNEIE;
        return (intervals == 0U) ? ERR_TIMEOUT : ERR_IO;
    }

    /* 中值滤波：0x55 相邻边沿间隔恒为 1 位宽；tick 抢占只拉长个别样本 */
    for (i = 1U; i < intervals; i++)
    {
        std::uint32_t key = iv[i];
        std::uint32_t j = i;

        while ((j > 0U) && (iv[j - 1U] > key))
        {
            iv[j] = iv[j - 1U];
            j--;
        }
        iv[j] = key;
    }
    min_cy = iv[intervals / 2U];
    for (i = 0U; i < intervals; i++)
    {
        if ((iv[i] >= ((min_cy * 3U) / 4U)) && (iv[i] <= ((min_cy * 5U) / 4U)))
        {
            near_count++;
        }
    }
    if (near_count < (intervals / 3U))
    {
        static_cast<USART_TypeDef *>(reg_)->CTLR1 |= USART_CTLR1_RXNEIE;
        return ERR_IO;
    }

    if (min_cy > k_brr_max)
    {
        static_cast<USART_TypeDef *>(reg_)->CTLR1 |= USART_CTLR1_RXNEIE;
        return ERR_PARAM;
    }
    if (min_cy < k_autobaud_min_cycles)
    {
        static_cast<USART_TypeDef *>(reg_)->CTLR1 |= USART_CTLR1_RXNEIE;
        return ERR_PARAM;
    }

    baud_now = pclk / min_cy;

    cfg.baud = baud_now;
    cfg.data_bits = data_bits_;
    cfg.parity = parity_;
    cfg.stop_bits = stop_bits_;
    cfg.remap = needs_remap_;
    cfg.half_duplex = half_duplex_;
    err = setup(cfg);
    if (err != ERR_OK)
    {
        static_cast<USART_TypeDef *>(reg_)->CTLR1 |= USART_CTLR1_RXNEIE;
        return err;
    }

    (void)rx_flush();
    if (baud_out != nullptr)
    {
        *baud_out = baud_now;
    }

    return ERR_OK;
}

err_t UsartBase::autobaud_begin(std::uint32_t timeout_ms)
{
    if (!initialized_)
    {
        return ERR_PARAM;
    }
    if (id_ != 1U)
    {
        return ERR_UNSUPPORTED;
    }
    if ((tx_count() != 0U) || tx_active_)
    {
        return ERR_BUSY;
    }
    if (timeout_ms == 0U)
    {
        return ERR_PARAM;
    }
    if (s_ab_active)
    {
        autobaud_abort();
    }

    s_ab_pclk = Clock::hclk_hz();
    if (s_ab_pclk == 0U)
    {
        return ERR_STATE;
    }
    s_ab_timeout_cy = static_cast<std::uint32_t>((static_cast<std::uint64_t>(s_ab_pclk) * timeout_ms) / 1000U);
    s_ab_start_cy = read_mcycle();
    s_ab_last_cy = 0U;
    s_ab_count = 0U;
    s_ab_first = true;

    static_cast<USART_TypeDef *>(reg_)->CTLR1 &= static_cast<std::uint16_t>(~USART_CTLR1_RXNEIE);
    (void)rx_flush();

    s_ab_active = true;
    ab_exti_enable();
    return ERR_OK;
}

err_t UsartBase::autobaud_poll(std::uint32_t *baud_out)
{
    std::uint32_t iv[k_autobaud_max_iv];
    std::uint32_t n = 0U;
    std::uint32_t i = 0U;
    std::uint32_t min_cy = 0U;
    std::uint32_t near_count = 0U;
    std::uint32_t baud_now = 0U;
    UsartCfg cfg{};
    err_t err = ERR_OK;

    if (!s_ab_active)
    {
        return ERR_STATE;
    }

    const std::uint32_t now = read_mcycle();

    if ((now - s_ab_start_cy) >= s_ab_timeout_cy)
    {
        autobaud_abort();
        return ERR_TIMEOUT;
    }

    n = s_ab_count;
    if (n < 4U)
    {
        return ERR_BUSY;
    }
    /* 64 个边沿或静默 2ms 即视为一次完整 0x55 串 */
    if ((n < k_autobaud_max_iv) && ((now - s_ab_last_cy) < (s_ab_pclk / 500U)))
    {
        return ERR_BUSY;
    }

    for (i = 0U; i < n; i++)
    {
        iv[i] = s_ab_iv[i];
    }
    for (i = 1U; i < n; i++)
    {
        const std::uint32_t key = iv[i];
        std::uint32_t j = i;

        while ((j > 0U) && (iv[j - 1U] > key))
        {
            iv[j] = iv[j - 1U];
            j--;
        }
        iv[j] = key;
    }

    min_cy = iv[n / 2U];
    for (i = 0U; i < n; i++)
    {
        if ((iv[i] >= ((min_cy * 3U) / 4U)) && (iv[i] <= ((min_cy * 5U) / 4U)))
        {
            near_count++;
        }
    }
    if (near_count < (n / 3U))
    {
        autobaud_abort();
        return ERR_IO;
    }
    if ((min_cy > k_brr_max) || (min_cy < k_autobaud_min_cycles))
    {
        autobaud_abort();
        return ERR_PARAM;
    }

    baud_now = s_ab_pclk / min_cy;
    cfg.baud = baud_now;
    cfg.data_bits = data_bits_;
    cfg.parity = parity_;
    cfg.stop_bits = stop_bits_;
    cfg.remap = needs_remap_;
    cfg.half_duplex = half_duplex_;

    err = setup(cfg);
    if (err != ERR_OK)
    {
        autobaud_abort();
        return err;
    }

    (void)rx_flush();
    if (baud_out != nullptr)
    {
        *baud_out = baud_now;
    }

    ab_exti_disable();
    s_ab_active = false;
    static_cast<USART_TypeDef *>(reg_)->CTLR1 |= USART_CTLR1_RXNEIE;
    return ERR_OK;
}

void UsartBase::autobaud_abort()
{
    if (s_ab_active)
    {
        ab_exti_disable();
        s_ab_active = false;
    }
    if (initialized_)
    {
        static_cast<USART_TypeDef *>(reg_)->CTLR1 |= USART_CTLR1_RXNEIE;
    }
}

err_t UsartBase::stop()
{
    if (!initialized_)
    {
        return ERR_PARAM;
    }

    static_cast<USART_TypeDef *>(reg_)->CTLR1 &= static_cast<std::uint16_t>(~(
        USART_CTLR1_TXEIE | USART_CTLR1_TCIE | USART_CTLR1_RXNEIE | USART_CTLR1_TE | USART_CTLR1_RE | USART_CTLR1_UE));
    tx_active_ = false;
    tx_head_ = 0U;
    tx_tail_ = 0U;
    initialized_ = false;

    return ERR_OK;
}

void UsartBase::isr()
{
    std::uint16_t stat = 0U;
    std::uint8_t byte = 0U;

    if (!initialized_ || (reg_ == nullptr))
    {
        return;
    }

    stat = static_cast<USART_TypeDef *>(reg_)->STATR;

    if ((stat & USART_STATR_RXNE) != 0U)
    {
        byte = static_cast<std::uint8_t>(static_cast<USART_TypeDef *>(reg_)->DATAR & 0xFFU);
        if (rx_count() < (BOARD_UART_RX_RING - 1U))
        {
            rx_buf_[rx_head_] = byte;
            rx_head_ = static_cast<std::uint16_t>((rx_head_ + 1U) & k_rx_mask);
            if (rx_notify_ != nullptr)
            {
                rx_notify_(rx_ctx_);
            }
        }
        else
        {
            overrun_++;
        }
    }

    if (((stat & USART_STATR_TXE) != 0U) && ((static_cast<USART_TypeDef *>(reg_)->CTLR1 & USART_CTLR1_TXEIE) != 0U))
    {
        if (tx_count() != 0U)
        {
            static_cast<USART_TypeDef *>(reg_)->DATAR = tx_buf_[tx_tail_];
            tx_tail_ = static_cast<std::uint16_t>((tx_tail_ + 1U) & k_tx_mask);
        }
        if (tx_count() == 0U)
        {
            static_cast<USART_TypeDef *>(reg_)->CTLR1 &= static_cast<std::uint16_t>(~USART_CTLR1_TXEIE);
            static_cast<USART_TypeDef *>(reg_)->CTLR1 |= USART_CTLR1_TCIE;
        }
    }

    if (((stat & USART_STATR_TC) != 0U) && ((static_cast<USART_TypeDef *>(reg_)->CTLR1 & USART_CTLR1_TCIE) != 0U))
    {
        static_cast<USART_TypeDef *>(reg_)->STATR = static_cast<std::uint16_t>(~USART_STATR_TC);
        static_cast<USART_TypeDef *>(reg_)->CTLR1 &= static_cast<std::uint16_t>(~USART_CTLR1_TCIE);
        tx_active_ = false;
        if (dir_cb_ != nullptr)
        {
            dir_cb_(false);
        }
    }
}

hw_pl_initcall(usart1_initcall);

/* EXTI10 双沿：只记录 mcycle 间隔，不做业务。
   注意：除清 EXTI_INTFR 外必须清 PFIC 挂起位（NVIC_ClearPendingIRQ）——
   WCH 手册要求 ISR 内同时清除两者，否则挂起残留会导致 ISR 重复进入
   （实测：高频软件中断环境下 EXTI 出现 0.6µs 间隔的幻影重入风暴）。 */
void exti10_isr()
{
    NVIC_ClearPendingIRQ(EXTI15_10_IRQn);

    if ((EXTI->INTFR & EXTI_INTENR_MR10) != 0U)
    {
        EXTI->INTFR = EXTI_INTENR_MR10;
        if (s_ab_active)
        {
            const std::uint32_t cy = read_mcycle();

            if (s_ab_first)
            {
                s_ab_first = false;
                s_ab_last_cy = cy;
            }
            else if (s_ab_count < k_autobaud_max_iv)
            {
                s_ab_iv[s_ab_count] = cy - s_ab_last_cy;
                s_ab_count = s_ab_count + 1U;
                s_ab_last_cy = cy;
            }
        }
    }
}

} // namespace hal

/* 四路中断向量（startup C 的向量表引用）：C 链接入口，转发到对应实例 */
extern "C" void USART1_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));
extern "C" void USART3_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));
extern "C" void USART7_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));
extern "C" void USART8_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));
extern "C" void EXTI15_10_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));

extern "C" void USART1_IRQHandler(void)
{
    hal::Usart<1>::instance().isr();
}

extern "C" void USART3_IRQHandler(void)
{
    hal::Usart<3>::instance().isr();
}

extern "C" void USART7_IRQHandler(void)
{
    hal::Usart<7>::instance().isr();
}

extern "C" void USART8_IRQHandler(void)
{
    hal::Usart<8>::instance().isr();
}

extern "C" void EXTI15_10_IRQHandler(void)
{
    hal::exti10_isr();
}
