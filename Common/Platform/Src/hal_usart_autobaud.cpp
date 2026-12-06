/**
 * @file    hal_usart_autobaud.cpp
 * @brief   hal::UsartBase 自适应波特率成员实现（阻塞版 + EXTI 非阻塞版）
 *
 * 自 hal_usart.cpp 拆分（M13 ⑦ §9 长度上限）：autobaud/autobaud_begin/
 * autobaud_poll/autobaud_abort/autobaud_isr 及测量辅助（EXTI 配置、mcycle
 * 读数、GPIO 端口表）全部在本 TU；主路径与四路中断见 hal_usart.cpp。
 * ISR 锁存豁免清单：ab_active_/ab_first_/ab_count_/ab_last_cy_/ab_iv_ 由
 * EXTI10 双沿 ISR 写入，保持 volatile 锁存位；其余 ab_* 仅任务上下文。
 */

#include "hal_usart.hpp"

#include <cstdint>

#include "ch32v4x7.h"
#include "ch32v4x7_rcc.h"
#include "hal_clock.hpp"
#include "hal_irq.hpp"
#include "hal_usart_internal.h"

namespace hal
{
namespace
{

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
    (void)Irq::set_priority(static_cast<std::uint16_t>(EXTI15_10_IRQn), IrqPrio::UartRx);
    (void)Irq::enable_irq(static_cast<std::uint16_t>(EXTI15_10_IRQn));
}

void ab_exti_disable()
{
    EXTI->INTENR &= ~EXTI_INTENR_MR10;
    EXTI->RTENR &= ~EXTI_RTENR_TR10;
    EXTI->FTENR &= ~EXTI_FTENR_TR10;
    EXTI->INTFR = EXTI_INTENR_MR10;
    (void)Irq::disable_irq(static_cast<std::uint16_t>(EXTI15_10_IRQn));
}

/* GPIO 端口表：测量循环直接读 INDR，避免 -O0 下函数调用开销 */
GPIO_TypeDef *const k_gpio_port[5] = {GPIOA, GPIOB, GPIOC, GPIOD, GPIOE};

} // namespace

err_t UsartBase::autobaud(std::uint32_t &baud_out, std::uint32_t timeout_ms)
{
    std::uint32_t iv[k_ab_max_iv];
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

    while (intervals < k_ab_max_iv)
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

    if (min_cy > usart_detail::k_brr_max)
    {
        static_cast<USART_TypeDef *>(reg_)->CTLR1 |= USART_CTLR1_RXNEIE;
        return ERR_PARAM;
    }
    if (min_cy < usart_detail::k_autobaud_min_cycles)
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
    baud_out = baud_now;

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
    if (ab_active_)
    {
        autobaud_abort();
    }

    ab_pclk_ = Clock::hclk_hz();
    if (ab_pclk_ == 0U)
    {
        return ERR_STATE;
    }
    ab_timeout_cy_ = static_cast<std::uint32_t>((static_cast<std::uint64_t>(ab_pclk_) * timeout_ms) / 1000U);
    ab_start_cy_ = read_mcycle();
    ab_last_cy_ = 0U;
    ab_count_ = 0U;
    ab_first_ = true;

    static_cast<USART_TypeDef *>(reg_)->CTLR1 &= static_cast<std::uint16_t>(~USART_CTLR1_RXNEIE);
    (void)rx_flush();

    ab_active_ = true;
    ab_exti_enable();
    return ERR_OK;
}

err_t UsartBase::autobaud_poll(std::uint32_t &baud_out)
{
    std::uint32_t iv[k_ab_max_iv];
    std::uint32_t n = 0U;
    std::uint32_t i = 0U;
    std::uint32_t min_cy = 0U;
    std::uint32_t near_count = 0U;
    std::uint32_t baud_now = 0U;
    UsartCfg cfg{};
    err_t err = ERR_OK;

    if (!ab_active_)
    {
        return ERR_STATE;
    }

    const std::uint32_t now = read_mcycle();

    if ((now - ab_start_cy_) >= ab_timeout_cy_)
    {
        autobaud_abort();
        return ERR_TIMEOUT;
    }

    n = ab_count_;
    if (n < 4U)
    {
        return ERR_BUSY;
    }
    /* 64 个边沿或静默 2ms 即视为一次完整 0x55 串 */
    if ((n < k_ab_max_iv) && ((now - ab_last_cy_) < (ab_pclk_ / 500U)))
    {
        return ERR_BUSY;
    }

    for (i = 0U; i < n; i++)
    {
        iv[i] = ab_iv_[i];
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
    if ((min_cy > usart_detail::k_brr_max) || (min_cy < usart_detail::k_autobaud_min_cycles))
    {
        autobaud_abort();
        return ERR_PARAM;
    }

    baud_now = ab_pclk_ / min_cy;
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
    baud_out = baud_now;

    ab_exti_disable();
    ab_active_ = false;
    static_cast<USART_TypeDef *>(reg_)->CTLR1 |= USART_CTLR1_RXNEIE;
    return ERR_OK;
}

void UsartBase::autobaud_abort()
{
    if (ab_active_)
    {
        ab_exti_disable();
        ab_active_ = false;
    }
    if (initialized_)
    {
        static_cast<USART_TypeDef *>(reg_)->CTLR1 |= USART_CTLR1_RXNEIE;
    }
}

/* EXTI10 双沿：只记录 mcycle 间隔，不做业务。
   注意：除清 EXTI_INTFR 外必须清 PFIC 挂起位（NVIC_ClearPendingIRQ）——
   WCH 手册要求 ISR 内同时清除两者，否则挂起残留会导致 ISR 重复进入
   （实测：高频软件中断环境下 EXTI 出现 0.6µs 间隔的幻影重入风暴）。 */
void UsartBase::autobaud_isr()
{
    NVIC_ClearPendingIRQ(EXTI15_10_IRQn);

    if ((EXTI->INTFR & EXTI_INTENR_MR10) != 0U)
    {
        EXTI->INTFR = EXTI_INTENR_MR10;
        if (ab_active_)
        {
            const std::uint32_t cy = read_mcycle();

            if (ab_first_)
            {
                ab_first_ = false;
                ab_last_cy_ = cy;
            }
            else if (ab_count_ < k_ab_max_iv)
            {
                ab_iv_[ab_count_] = cy - ab_last_cy_;
                ab_count_ = ab_count_ + 1U;
                ab_last_cy_ = cy;
            }
        }
    }
}

} // namespace hal

/* EXTI10 中断向量（startup C 的向量表引用）：C 链接入口，转发到 Usart<1> */
extern "C" void EXTI15_10_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));

extern "C" void EXTI15_10_IRQHandler(void)
{
    hal::Usart<1>::instance().autobaud_isr();
}
