/**
 * @file    pl_gpio.h
 * @brief   引脚模式/上下拉配置、单脚与整端口读写
 *
 * 契约（改错静默致现场故障）：① 输出必须先写目标电平再切输出模式，避免毛刺；
 * ② 悬空脚不得配置为输出（清单见 board_pins.h）；
 * ③ PA13/PA14 是 SWD，不做 GPIO 重配；
 * ④ 整端口写一次总线完成，跨端口不保证原子。
 * 详见 docs/02_HAL_BSP接口设计.md §3.1、docs/00_主控板硬件详情.md §4
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stdint.h>

#include "err_code.h"

typedef enum {
    PL_PORT_A = 0,      /**< GPIOA */
    PL_PORT_B,          /**< GPIOB */
    PL_PORT_C,          /**< GPIOC */
    PL_PORT_D,          /**< GPIOD */
    PL_PORT_E,          /**< GPIOE */
    PL_PORT_MAX
} pl_port_t;

typedef enum {
    PL_GPIO_IN_FLOAT = 0,   /**< 输入浮空 */
    PL_GPIO_IN_PULL,        /**< 输入上/下拉，由 pull 选择 */
    PL_GPIO_OUT_PP,         /**< 推挽输出，50MHz */
    PL_GPIO_OUT_OD,         /**< 开漏输出，50MHz */
    PL_GPIO_AF_PP,          /**< 复用推挽输出，50MHz */
    PL_GPIO_AF_OD,          /**< 复用开漏输出，50MHz */
    PL_GPIO_ANALOG          /**< 模拟输入 */
} pl_gpio_mode_t;

typedef enum {
    PL_PULL_NONE = 0,   /**< 无上下拉 */
    PL_PULL_UP,         /**< 上拉 */
    PL_PULL_DOWN        /**< 下拉 */
} pl_gpio_pull_t;

/** @brief 使能 GPIO 时钟；不改写 CFGLR/CFGHR，保留 SWD 与悬空脚复位默认。 */
void pl_gpio_init(void);

/**
 * @brief  配置一个引脚；输出模式应先调用 pl_gpio_write() 建立电平。
 * @param  port  端口，PL_PORT_A..PL_PORT_E。
 * @param  pin   引脚号 0..15。
 * @param  mode  模式。
 * @param  pull  上下拉，仅输入模式生效。
 * @return ERR_OK；越界或保留脚配成输出返回 ERR_PARAM。
 */
err_t pl_gpio_config(pl_port_t port, uint8_t pin, pl_gpio_mode_t mode, pl_gpio_pull_t pull);

/**
 * @brief  把引脚配置为复用推挽输出。
 * @param  port  端口。
 * @param  pin   引脚号 0..15。
 * @param  af    复用编号；CH32V4x7 的复用功能由引脚固定，本参数仅登记。
 * @return ERR_OK / ERR_PARAM。
 */
err_t pl_gpio_config_af(pl_port_t port, uint8_t pin, uint8_t af);

/** @brief 写单脚电平；端口/引脚越界时不动作。 */
void pl_gpio_write(pl_port_t port, uint8_t pin, bool high);

/** @brief 读单脚电平；越界返回 false。 */
bool pl_gpio_read(pl_port_t port, uint8_t pin);

/**
 * @brief  一次总线写更新整端口。
 * @param  port   端口。
 * @param  value  目标电平，bit0 = 引脚 0。
 * @param  mask   参与更新的位，1 = 更新。
 */
void pl_gpio_write_mask(pl_port_t port, uint16_t value, uint16_t mask);

/** @brief 读整端口输入；越界返回 0。 */
uint16_t pl_gpio_read_port(pl_port_t port);

/** @brief 翻转单脚；越界不动作。 */
void pl_gpio_toggle(pl_port_t port, uint8_t pin);

#ifdef __cplusplus
}
#endif
