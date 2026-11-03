/**
 * @file    pl_gpio.c
 * @brief   引脚配置与读写；契约见 pl_gpio.h
 *
 * 详见 docs/02_HAL_BSP接口设计.md §3.1
 */

#include "pl_gpio.h"

#include <stddef.h>

#include "ch32v4x7.h"
#include "ch32v4x7_rcc.h"
#include "initcall.h"
#include "pl_irq_internal.h"

#define GPIO_PIN_MAX        (16U)
#define GPIO_NIBBLE_MASK    (0x0FU)
#define GPIO_PORT_MASK      (0xFFFFU)

typedef struct {
    uint8_t port;   /**< pl_port_t */
    uint8_t pin;    /**< 0..15 */
} gpio_pin_ref_t;

/* 12 个悬空脚；见 docs/00_主控板硬件详情.md §4 与 docs/02 §3.1 约束 5 */
static const gpio_pin_ref_t s_reserved_pins[] = {
    {PL_PORT_C, 13U}, {PL_PORT_C, 14U}, {PL_PORT_C, 15U},
    {PL_PORT_B, 0U},  {PL_PORT_B, 1U},  {PL_PORT_D, 8U},
    {PL_PORT_A, 11U}, {PL_PORT_A, 12U}, {PL_PORT_E, 10U},
    {PL_PORT_E, 11U}, {PL_PORT_B, 7U},  {PL_PORT_E, 1U},
};

static GPIO_TypeDef *const s_gpio[PL_PORT_MAX] = {GPIOA, GPIOB, GPIOC, GPIOD, GPIOE};

static bool is_reserved(uint8_t port, uint8_t pin)
{
    uint32_t i = 0U;

    for (i = 0U; i < (sizeof(s_reserved_pins) / sizeof(s_reserved_pins[0])); i++) {
        if ((s_reserved_pins[i].port == port) && (s_reserved_pins[i].pin == pin)) {
            return true;
        }
    }

    return false;
}

static uint32_t mode_to_nibble(pl_gpio_mode_t mode)
{
    switch (mode) {
        case PL_GPIO_IN_FLOAT:
            return 0x4U;
        case PL_GPIO_IN_PULL:
            return 0x8U;
        case PL_GPIO_OUT_PP:
            return 0x3U;
        case PL_GPIO_OUT_OD:
            return 0x7U;
        case PL_GPIO_AF_PP:
            return 0xBU;
        case PL_GPIO_AF_OD:
            return 0xFU;
        case PL_GPIO_ANALOG:
            return 0x0U;
        default:
            return 0x4U;
    }
}

void pl_gpio_init(void)
{
    /* 只开时钟，不改写 CFGLR/CFGHR：复位默认即输入浮空，且保留 PA13/PA14 的 SWD 功能 */
    RCC->PB2PCENR |= RCC_PB2Periph_GPIOA | RCC_PB2Periph_GPIOB | RCC_PB2Periph_GPIOC |
                     RCC_PB2Periph_GPIOD | RCC_PB2Periph_GPIOE | RCC_PB2Periph_AFIO;
}

err_t pl_gpio_config(pl_port_t port, uint8_t pin, pl_gpio_mode_t mode, pl_gpio_pull_t pull)
{
    GPIO_TypeDef *gpio = NULL;
    volatile uint32_t *cfgr = NULL;
    uint32_t shift = 0U;
    uint32_t reg = 0U;
    uint32_t irq_state = 0U;

    if (((uint32_t)port >= (uint32_t)PL_PORT_MAX) || (pin >= GPIO_PIN_MAX)) {
        return ERR_PARAM;
    }
    if (((mode == PL_GPIO_OUT_PP) || (mode == PL_GPIO_OUT_OD) || (mode == PL_GPIO_AF_PP) ||
         (mode == PL_GPIO_AF_OD)) &&
        is_reserved((uint8_t)port, pin)) {
        return ERR_PARAM;
    }
    if ((mode == PL_GPIO_IN_PULL) && (pull == PL_PULL_NONE)) {
        return ERR_PARAM;
    }

    gpio = s_gpio[port];
    shift = ((uint32_t)pin % 8U) * 4U;
    cfgr = (pin < 8U) ? &gpio->CFGLR : &gpio->CFGHR;

    if (mode == PL_GPIO_IN_PULL) {
        if (pull == PL_PULL_UP) {
            gpio->BSHR = 1U << pin;
        }
        else {
            gpio->BCR = 1U << pin;
        }
    }

    irq_state = pl_irq_save();
    reg = *cfgr;
    reg &= ~(GPIO_NIBBLE_MASK << shift);
    reg |= mode_to_nibble(mode) << shift;
    *cfgr = reg;
    pl_irq_restore(irq_state);

    return ERR_OK;
}

err_t pl_gpio_config_af(pl_port_t port, uint8_t pin, uint8_t af)
{
    (void)af;   /* CH32V4x7 的复用编号由引脚固定，参数仅登记 */

    return pl_gpio_config(port, pin, PL_GPIO_AF_PP, PL_PULL_NONE);
}

void pl_gpio_write(pl_port_t port, uint8_t pin, bool high)
{
    if (((uint32_t)port >= (uint32_t)PL_PORT_MAX) || (pin >= GPIO_PIN_MAX)) {
        return;
    }

    if (high) {
        s_gpio[port]->BSHR = 1U << pin;
    }
    else {
        s_gpio[port]->BCR = 1U << pin;
    }
}

bool pl_gpio_read(pl_port_t port, uint8_t pin)
{
    if (((uint32_t)port >= (uint32_t)PL_PORT_MAX) || (pin >= GPIO_PIN_MAX)) {
        return false;
    }

    return (s_gpio[port]->INDR & (1U << pin)) != 0U;
}

void pl_gpio_write_mask(pl_port_t port, uint16_t value, uint16_t mask)
{
    uint32_t set_bits = 0U;
    uint32_t reset_bits = 0U;

    if ((uint32_t)port >= (uint32_t)PL_PORT_MAX) {
        return;
    }

    set_bits = (uint32_t)value & (uint32_t)mask;
    reset_bits = (uint32_t)(uint16_t)(~value) & (uint32_t)mask;
    /* BSHR 低 16 位置位、高 16 位复位，一次总线写完成 */
    s_gpio[port]->BSHR = set_bits | (reset_bits << 16);
}

uint16_t pl_gpio_read_port(pl_port_t port)
{
    if ((uint32_t)port >= (uint32_t)PL_PORT_MAX) {
        return 0U;
    }

    return (uint16_t)(s_gpio[port]->INDR & GPIO_PORT_MASK);
}

void pl_gpio_toggle(pl_port_t port, uint8_t pin)
{
    uint32_t level = 0U;

    if (((uint32_t)port >= (uint32_t)PL_PORT_MAX) || (pin >= GPIO_PIN_MAX)) {
        return;
    }

    level = s_gpio[port]->OUTDR & (1U << pin);
    if (level != 0U) {
        s_gpio[port]->BCR = 1U << pin;
    }
    else {
        s_gpio[port]->BSHR = 1U << pin;
    }
}

hw_pre_initcall(pl_gpio_init);
