/**
 * @file    hal_gpio.cpp
 * @brief   Gpio<Port, Pin> 实现：寄存器级引脚配置与读写；契约见 hal_gpio.hpp
 *
 * 本文件是 GPIO 操作的唯一实现；pl_gpio.cpp 在迁移期作为 C 兼容垫片转发到此。
 * 详见 docs/②架构契约/②接口契约.md（附录卷 II） §3.2
 */

#include "hal_gpio.hpp"

#include <cstddef>

#include "ch32v4x7.h"
#include "ch32v4x7_rcc.h"
#include "hal_irq.hpp"

namespace hal
{
namespace gpio_detail
{

namespace
{

constexpr std::uint8_t k_pin_max = 16U;
constexpr std::uint32_t k_nibble_mask = 0x0FU;

struct PinRef
{
    std::uint8_t port;
    std::uint8_t pin;
};

/* 11 个悬空脚（docs/①硬件/①主控板硬件详情.md §4、docs/②架构契约/②接口契约.md §3.1 约束 5）：端口编号 0=A..4=E */
constexpr PinRef k_reserved[] = {
    {2U, 13U}, {2U, 14U}, {2U, 15U}, {1U, 0U}, {1U, 1U}, {3U, 8U}, {0U, 11U}, {0U, 12U}, {4U, 10U}, {4U, 11U}, {1U, 7U},
};

GPIO_TypeDef *const k_gpio[5] = {GPIOA, GPIOB, GPIOC, GPIOD, GPIOE};

bool is_reserved(std::uint8_t port, std::uint8_t pin)
{
    for (const auto &r : k_reserved)
    {
        if ((r.port == port) && (r.pin == pin))
        {
            return true;
        }
    }
    return false;
}

std::uint32_t mode_to_nibble(GpioMode mode)
{
    switch (mode)
    {
    case GpioMode::InFloat:
        return 0x4U;
    case GpioMode::InPull:
        return 0x8U;
    case GpioMode::OutPP:
        return 0x3U;
    case GpioMode::OutOD:
        return 0x7U;
    case GpioMode::AfPP:
        return 0xBU;
    case GpioMode::AfOD:
        return 0xFU;
    case GpioMode::Analog:
        return 0x0U;
    default:
        return 0x4U;
    }
}

bool is_output(GpioMode mode)
{
    return (mode == GpioMode::OutPP) || (mode == GpioMode::OutOD) || (mode == GpioMode::AfPP) ||
           (mode == GpioMode::AfOD);
}

} // namespace

void init_ports()
{
    /* 只开时钟，不改写 CFGLR/CFGHR：复位默认即输入浮空，且保留 PA13/PA14 的 SWD 功能 */
    RCC->PB2PCENR |= RCC_PB2Periph_GPIOA | RCC_PB2Periph_GPIOB | RCC_PB2Periph_GPIOC | RCC_PB2Periph_GPIOD |
                     RCC_PB2Periph_GPIOE | RCC_PB2Periph_AFIO;
}

err_t config(std::uint8_t port, std::uint8_t pin, GpioMode mode, GpioPull pull)
{
    GPIO_TypeDef *gpio = nullptr;
    volatile std::uint32_t *cfgr = nullptr;
    std::uint32_t shift = 0U;
    std::uint32_t reg = 0U;
    std::uint32_t irq_state = 0U;

    if ((port >= 5U) || (pin >= k_pin_max))
    {
        return ERR_PARAM;
    }
    if (is_output(mode) && is_reserved(port, pin))
    {
        return ERR_PARAM;
    }
    if ((mode == GpioMode::InPull) && (pull == GpioPull::None))
    {
        return ERR_PARAM;
    }

    gpio = k_gpio[port];
    shift = (static_cast<std::uint32_t>(pin) % 8U) * 4U;
    cfgr = (pin < 8U) ? &gpio->CFGLR : &gpio->CFGHR;

    if (mode == GpioMode::InPull)
    {
        if (pull == GpioPull::Up)
        {
            gpio->BSHR = 1U << pin;
        }
        else
        {
            gpio->BCR = 1U << pin;
        }
    }

    irq_state = hal::Irq::save();
    reg = *cfgr;
    reg &= ~(k_nibble_mask << shift);
    reg |= mode_to_nibble(mode) << shift;
    *cfgr = reg;
    hal::Irq::restore(irq_state);

    return ERR_OK;
}

void write(std::uint8_t port, std::uint8_t pin, bool high)
{
    if ((port >= 5U) || (pin >= k_pin_max))
    {
        return;
    }

    if (high)
    {
        k_gpio[port]->BSHR = 1U << pin;
    }
    else
    {
        k_gpio[port]->BCR = 1U << pin;
    }
}

bool read(std::uint8_t port, std::uint8_t pin)
{
    if ((port >= 5U) || (pin >= k_pin_max))
    {
        return false;
    }

    return (k_gpio[port]->INDR & (1U << pin)) != 0U;
}

void toggle(std::uint8_t port, std::uint8_t pin)
{
    std::uint32_t level = 0U;

    if ((port >= 5U) || (pin >= k_pin_max))
    {
        return;
    }

    level = k_gpio[port]->OUTDR & (1U << pin);
    if (level != 0U)
    {
        k_gpio[port]->BCR = 1U << pin;
    }
    else
    {
        k_gpio[port]->BSHR = 1U << pin;
    }
}

std::uint16_t read_port(std::uint8_t port)
{
    if (port >= 5U)
    {
        return 0U;
    }

    return static_cast<std::uint16_t>(k_gpio[port]->INDR & 0xFFFFU);
}

void write_mask(std::uint8_t port, std::uint16_t value, std::uint16_t mask)
{
    std::uint32_t set_bits = 0U;
    std::uint32_t reset_bits = 0U;

    if (port >= 5U)
    {
        return;
    }

    set_bits = static_cast<std::uint32_t>(value) & static_cast<std::uint32_t>(mask);
    reset_bits = static_cast<std::uint32_t>(static_cast<std::uint16_t>(~value)) & static_cast<std::uint32_t>(mask);
    k_gpio[port]->BSHR = set_bits | (reset_bits << 16);
}

} // namespace gpio_detail
} // namespace hal
