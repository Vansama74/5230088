/**
 * @file    boot_main.cpp
 * @brief   Bootloader 目标入口（M5'）：最小初始化后交 BootController（决策/安装/跳转）
 *
 * 启动链（docs/05 §6.1）：pl_sys_init → pl_gpio_init → hw initcall（pl_flash/
 * pl_crc/pl_rtc_bkp/pl_iwdg/pl_uart/pl_log）→ IWDG → 横幅/CRC 自检 →
 * BootController::run()（永不返回）。
 * 详见 docs/05_Flash分区与Bootloader.md §6
 */

#include "boot.h"

#include "board_config.h"
#include "board_pins.h"
#include "crc_utils.h"
#include "fw_version.h"
#include "initcall.h"
#include "pl_gpio.h"
#include "pl_iwdg.h"
#include "pl_log.h"
#include "pl_sys.h"
#include "pl_tick.h"

namespace {

void led_off()
{
    pl_gpio_write((pl_port_t)BOARD_LED_STAT_PORT, (uint8_t)BOARD_LED_STAT_PIN, false);
    (void)pl_gpio_config((pl_port_t)BOARD_LED_STAT_PORT, (uint8_t)BOARD_LED_STAT_PIN,
                         PL_GPIO_OUT_PP, PL_PULL_NONE);
    pl_gpio_write((pl_port_t)BOARD_LED_RUN_PORT, (uint8_t)BOARD_LED_RUN_PIN, false);
    (void)pl_gpio_config((pl_port_t)BOARD_LED_RUN_PORT, (uint8_t)BOARD_LED_RUN_PIN,
                         PL_GPIO_OUT_PP, PL_PULL_NONE);
}

} // namespace

int main(void)
{
    pl_sys_init();
    pl_gpio_init();
    initcall_run(__hw_initcall_start, __hw_initcall_end);

    led_off();

    pl_log(PL_LOG_INFO, "boot", "%s %s v%s", PRODUCT_CODE, BUILD_TARGET_NAME, FW_VERSION);

    if (crc_utils_selftest() != ERR_OK) {
        pl_log(PL_LOG_ERR, "crc", "selftest failed");
    }

    /* boot 无网口、无长阻塞：initcall 后立即启动 IWDG（docs/05 §6.1） */
    pl_iwdg_start();

    boot::Controller::instance().run();

    /* run() 永不返回；防御性占位 */
    for (;;) {
        pl_iwdg_feed();
        pl_delay_ms(1U);
    }
}
