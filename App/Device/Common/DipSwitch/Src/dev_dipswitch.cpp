/**
 * @file    dev_dipswitch.cpp
 * @brief   4 位拨码驱动：上拉输入初始化 + 整端口取反读取
 *
 * 契约见 dev_dipswitch.h 文件头；本文件实现契约 ①②③④。
 * 详见 docs/02_HAL_BSP接口设计.md §3.3、docs/00_主控板硬件详情.md §8
 */

#include "dev_dipswitch.h"

#include "board_pins.h"
#include "initcall.h"
#include "pl_gpio.h"

/* PE2..PE5 连续覆盖 SWITCH4..SWITCH1；段掩码由 BASE/COUNT 推导，改脚只改 board_pins.h */
#define DIPSWITCH_PORT_MASK ((uint16_t)(((1UL << BOARD_DIP_COUNT) - 1UL) << BOARD_DIP_PIN_BASE))

void dev_dipswitch_init(void)
{
    uint8_t i;

    /* R45–R48 已外部 10k 上拉；内部上拉并联仅作兜底，不改变电平判读 */
    for (i = 0U; i < BOARD_DIP_COUNT; i++) {
        (void)pl_gpio_config((pl_port_t)BOARD_DIP_PORT, (uint8_t)(BOARD_DIP_PIN_BASE + i),
                             PL_GPIO_IN_PULL, PL_PULL_UP);
    }
}

uint8_t dev_dipswitch_get_mode(void)
{
    uint16_t port = pl_gpio_read_port((pl_port_t)BOARD_DIP_PORT);

    /* 开关 ON 端接 GND，取反后 ON=1；位 1 在 PE5 即 bit3，与 mode 位序一致，无需重排 */
    return (uint8_t)((~port & DIPSWITCH_PORT_MASK) >> BOARD_DIP_PIN_BASE);
}

hw_dev_initcall(dev_dipswitch_init);
