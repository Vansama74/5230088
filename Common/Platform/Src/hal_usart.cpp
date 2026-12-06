/**
 * @file    hal_usart.cpp
 * @brief   hal::Usart<N> 主路径实现与四路 USART 中断入口；pl_uart.cpp 为 C 兼容垫片
 *
 * 契约见 hal_usart.hpp；实现语义与迁移前 pl_uart 完全一致。自适应波特率
 * 成员（autobaud/EXTI 测量）已拆至 hal_usart_autobaud.cpp（§9 长度上限）。
 * M13 ① 类壳收归：状态收归 UsartBase 实例成员（两 TU 经成员函数访问）。
 * ISR 锁存豁免清单：ab_active_/ab_first_/ab_count_/ab_last_cy_/ab_iv_ 由 EXTI10
 * 双沿 ISR 写入，保持 volatile 锁存位；其余 ab_* 仅任务上下文。详见 docs/②架构契约/②接口契约.md §1.5
 */

#include "hal_usart.hpp"

#include <cstddef>

#include "ch32v4x7.h"
#include "ch32v4x7_rcc.h"
#include "hal_clock.hpp"
#include "hal_gpio.hpp"
#include "hal_irq.hpp"
#include "hal_tick.hpp"
#include "hal_usart_internal.h"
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
    cfg.data_bits = DataBits::Bits8;
    cfg.parity = Parity::None;
    cfg.stop_bits = StopBits::One;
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

    if ((cfg.baud == 0U) || (cfg.data_bits != DataBits::Bits8) ||
        ((cfg.stop_bits != StopBits::One) && (cfg.stop_bits != StopBits::Two)))
    {
        return ERR_PARAM;
    }
    if (cfg.remap != needs_remap_)
    {
        return ERR_PARAM; /* USART7 必须 true，其余必须 false */
    }
    /* 跨实例约束（契约⑧）：USART8 必须半双工且已注册 dir_cb，其余实例禁止半双工 */
    if (id_ == 8U)
    {
        if ((!cfg.half_duplex) || (dir_cb_ == nullptr))
        {
            return ERR_PARAM;
        }
    }
    else if (cfg.half_duplex)
    {
        return ERR_PARAM;
    }

    pclk = Clock::pclk_hz((bus_ == 0U) ? Bus::Apb1 : Bus::Apb2);
    if (pclk == 0U)
    {
        return ERR_STATE;
    }

    brr = calc_brr(pclk, cfg.baud);
    if ((brr == 0U) || (brr > usart_detail::k_brr_max))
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
        static_cast<std::uint16_t>((cfg.stop_bits == StopBits::Two) ? USART_CTLR2_STOP_1 : 0U);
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

err_t UsartBase::read(void *buf, std::uint32_t len, std::uint32_t &out_len)
{
    auto *dst = static_cast<std::uint8_t *>(buf);
    std::uint32_t i = 0U;
    std::uint32_t irq_state = 0U;
    std::uint16_t available = 0U;

    out_len = 0U;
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

    out_len = len;
    return ERR_OK;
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

} // namespace hal

/* 四路中断向量（startup C 的向量表引用）：C 链接入口，转发到对应实例 */
extern "C" void USART1_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));
extern "C" void USART3_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));
extern "C" void USART7_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));
extern "C" void USART8_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));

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
