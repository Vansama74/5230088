/**
 * @file    boot_main.c
 * @brief   boot 目标入口：最小外设初始化、构建标识日志、决策与跳转桩
 *
 * 决策树、安装与回滚本轮不实现；契约见 Bootloader/Inc/boot.h。
 * 详见 docs/02_HAL_BSP接口设计.md §1.0、docs/05_Flash分区与Bootloader.md §6
 */

#include "boot.h"

#include "board_config.h"
#include "crc_utils.h"
#include "fw_version.h"
#include "initcall.h"
#include "pl_gpio.h"
#include "pl_log.h"
#include "pl_sys.h"
#include "pl_tick.h"

int main(void)
{
    pl_sys_init();
    pl_gpio_init();
    initcall_run(__hw_initcall_start, __hw_initcall_end);

    pl_log(PL_LOG_INFO, "boot", "%s %s v%s", PRODUCT_CODE, BUILD_TARGET_NAME, FW_VERSION);
    if (crc_utils_selftest() != ERR_OK) {
        pl_log(PL_LOG_ERR, "crc", "selftest failed");
    }

    /* TODO(next): boot_decide() → 安装/回滚 → boot_jump_to_app(APP_BASE) */
    for (;;) {
        pl_delay_ms(1000U);
    }
}

void boot_jump_to_app(uint32_t entry)
{
    pl_log(PL_LOG_WARN, "boot", "jump stub 0x%x", entry);

    /* TODO(next): 按 docs/05 §6.4 关中断、停外设、设 sp、fence.i 后 pl_sys_jump(entry) */
    for (;;) {
    }
}
