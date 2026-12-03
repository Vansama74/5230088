/**
 * @file    rec_main.c
 * @brief   recovery 目标入口：最小外设初始化、构建标识日志、网口轮询 + 升级服务主循环
 *
 * 网口闭环与 app 目标同栈（docs/02 §6）：
 *   pl_sys/gpio → initcall(hw)（dev_eth_init 在 hw_dev 级注册，确定 MAC 并调
 *   pl_eth_setup）→ dev_eth_start()（pl_eth_start + pl_net_up）→
 *   主循环 { rec_iap_poll、pl_net_poll、dev_eth_poll_link、延时 }。
 * 分区指示灯（docs/02 §3.2）：recovery 阶段 LED_STAT 2s 周期闪烁、
 * LED_RUN 熄灭；闪烁由主循环存活驱动，不阻塞。
 * IAP 帧协议（UDP 10011 / USART1 收帧与写 Staging）尚未实现；契约见
 * Recovery/Inc/rec_iap.h。详见 docs/02_HAL_BSP接口设计.md §1.0、
 * docs/05_Flash分区与Bootloader.md §7
 */

#include "rec_iap.h"

#include "board_config.h"
#include "board_pins.h"
#include "crc_utils.h"
#include "dev_eth.h"
#include "fw_version.h"
#include "initcall.h"
#include "pl_gpio.h"
#include "pl_log.h"
#include "pl_net.h"
#include "pl_sys.h"
#include "pl_tick.h"

#define MAIN_LOOP_PERIOD_MS            (1U)
#define LED_STAT_RECOVERY_PERIOD_MS    (2000U)                          /**< recovery 阶段 LED_STAT 闪烁周期 */
#define LED_STAT_RECOVERY_TOGGLE_MS    (LED_STAT_RECOVERY_PERIOD_MS / 2U) /**< 翻转间隔 = 周期/2（亮灭各半） */

int main(void)
{
    uint8_t ip[4] = {0};
    uint8_t mask[4] = {0};
    uint8_t gw[4] = {0};
    uint8_t mac[6] = {0};
    err_t err = ERR_OK;
    uint32_t led_next_toggle_ms = 0U;

    pl_sys_init();
    pl_gpio_init();
    initcall_run(__hw_initcall_start, __hw_initcall_end);

    /* 分区指示灯：recovery 阶段 LED_STAT 2s 周期闪烁、LED_RUN 熄灭（docs/02 §3.2）。
       先写目标电平再切输出模式，避免毛刺（见 pl_gpio.h 契约①）。 */
    pl_gpio_write((pl_port_t)BOARD_LED_STAT_PORT, (uint8_t)BOARD_LED_STAT_PIN, false);
    (void)pl_gpio_config((pl_port_t)BOARD_LED_STAT_PORT, (uint8_t)BOARD_LED_STAT_PIN,
                         PL_GPIO_OUT_PP, PL_PULL_NONE);
    pl_gpio_write((pl_port_t)BOARD_LED_RUN_PORT, (uint8_t)BOARD_LED_RUN_PIN, false);
    (void)pl_gpio_config((pl_port_t)BOARD_LED_RUN_PORT, (uint8_t)BOARD_LED_RUN_PIN,
                         PL_GPIO_OUT_PP, PL_PULL_NONE);

    pl_log(PL_LOG_INFO, "rec", "%s %s v%s", PRODUCT_CODE, BUILD_TARGET_NAME, FW_VERSION);
    if (crc_utils_selftest() != ERR_OK) {
        pl_log(PL_LOG_ERR, "crc", "selftest failed");
    }

    /* 网口：MAC 由 hw_dev initcall 的 dev_eth_init 派生，此处启动收发与 netif */
    if (dev_eth_get_mac(mac) == ERR_OK) {
        pl_log(PL_LOG_INFO, "eth", "mac %02x:%02x:%02x:%02x:%02x:%02x",
               mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    }

    err = dev_eth_start();
    if (err != ERR_OK) {
        pl_log(PL_LOG_ERR, "eth", "bring-up failed %d", (int)err);
    }
    else if (pl_net_get_ip(ip, mask, gw) == ERR_OK) {
        pl_log(PL_LOG_INFO, "net", "ip %u.%u.%u.%u mask %u.%u.%u.%u gw %u.%u.%u.%u",
               ip[0], ip[1], ip[2], ip[3], mask[0], mask[1], mask[2], mask[3],
               gw[0], gw[1], gw[2], gw[3]);
    }

    /* TODO(next): 60s 等待 0x04 超时、600s 会话总时长见 docs/05 §7.2 */
    led_next_toggle_ms = pl_tick_ms() + LED_STAT_RECOVERY_TOGGLE_MS;
    for (;;) {
        /* LED_STAT 非阻塞闪烁：主循环存活驱动，有符号差值判超时（pl_tick 契约①） */
        if ((int32_t)(pl_tick_ms() - led_next_toggle_ms) >= 0) {
            led_next_toggle_ms += LED_STAT_RECOVERY_TOGGLE_MS;
            pl_gpio_toggle((pl_port_t)BOARD_LED_STAT_PORT, (uint8_t)BOARD_LED_STAT_PIN);
        }

        rec_iap_poll();
        pl_net_poll();
        dev_eth_poll_link();
        pl_delay_ms(MAIN_LOOP_PERIOD_MS);
    }
}

void rec_iap_poll(void)
{
    /* TODO(next): 从 UDP 10011 / USART1 取帧，按 docs/06 §3.3 探测，写 Staging */
}
