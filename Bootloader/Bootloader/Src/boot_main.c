/**
 * @file    boot_main.c
 * @brief   boot 目标入口：最小外设初始化、构建标识日志、决策与跳转桩
 *
 * 决策树、安装与回滚本轮不实现；契约见 Bootloader/Inc/boot.h。
 * 分区指示灯（docs/02 §3.2）：boot 阶段 LED_STAT 500ms 周期闪烁、
 * LED_RUN 熄灭；闪烁由主循环存活驱动，不阻塞。
 * 详见 docs/02_HAL_BSP接口设计.md §1.0、docs/05_Flash分区与Bootloader.md §6
 */

#include "boot.h"

#include "board_config.h"
#include "board_pins.h"
#include "crc_utils.h"
#include "fw_version.h"
#include "initcall.h"
#include "pl_gpio.h"
#include "pl_log.h"
#include "pl_sys.h"
#include "pl_tick.h"

#define LED_STAT_BOOT_PERIOD_MS  (500U)                             /**< boot 阶段 LED_STAT 闪烁周期 */
#define LED_STAT_BOOT_TOGGLE_MS  (LED_STAT_BOOT_PERIOD_MS / 2U)     /**< 翻转间隔 = 周期/2（亮灭各半） */

int main(void)
{
    uint32_t led_next_toggle_ms = 0U;

    pl_sys_init();
    pl_gpio_init();
    initcall_run(__hw_initcall_start, __hw_initcall_end);

    /* 分区指示灯：boot 阶段 LED_STAT 500ms 周期闪烁、LED_RUN 熄灭（docs/02 §3.2）。
       先写目标电平再切输出模式，避免毛刺（见 pl_gpio.h 契约①）。 */
    pl_gpio_write((pl_port_t)BOARD_LED_STAT_PORT, (uint8_t)BOARD_LED_STAT_PIN, false);
    (void)pl_gpio_config((pl_port_t)BOARD_LED_STAT_PORT, (uint8_t)BOARD_LED_STAT_PIN,
                         PL_GPIO_OUT_PP, PL_PULL_NONE);
    pl_gpio_write((pl_port_t)BOARD_LED_RUN_PORT, (uint8_t)BOARD_LED_RUN_PIN, false);
    (void)pl_gpio_config((pl_port_t)BOARD_LED_RUN_PORT, (uint8_t)BOARD_LED_RUN_PIN,
                         PL_GPIO_OUT_PP, PL_PULL_NONE);

    pl_log(PL_LOG_INFO, "boot", "%s %s v%s", PRODUCT_CODE, BUILD_TARGET_NAME, FW_VERSION);
    if (crc_utils_selftest() != ERR_OK) {
        pl_log(PL_LOG_ERR, "crc", "selftest failed");
    }

    /* TODO(next): boot_decide() → 安装/回滚 → boot_jump_to_app(APP_BASE) */
    led_next_toggle_ms = pl_tick_ms() + LED_STAT_BOOT_TOGGLE_MS;
    for (;;) {
        /* LED_STAT 非阻塞闪烁：主循环存活驱动，有符号差值判超时（pl_tick 契约①） */
        if ((int32_t)(pl_tick_ms() - led_next_toggle_ms) >= 0) {
            led_next_toggle_ms += LED_STAT_BOOT_TOGGLE_MS;
            pl_gpio_toggle((pl_port_t)BOARD_LED_STAT_PORT, (uint8_t)BOARD_LED_STAT_PIN);
        }
        pl_delay_ms(1U);
    }
}

void boot_jump_to_app(uint32_t entry)
{
    pl_log(PL_LOG_WARN, "boot", "jump stub 0x%x", entry);

    /* TODO(next): 按 docs/05 §6.4 关中断、停外设、设 sp、fence.i 后 pl_sys_jump(entry) */
    for (;;) {
    }
}
