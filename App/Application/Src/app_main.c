/**
 * @file    app_main.c
 * @brief   app 目标入口：最小外设初始化、构建标识日志、网口最小闭环主循环
 *
 * 网口闭环（docs/02 §1.0 阶段 4/5 的裸机等价）：pl_sys/gpio → initcall(hw) →
 * dev_eth_start() → 主循环 { 时钟服务与事件处理、pl_net_poll、dev_eth_poll_link、
 * LED_RUN 心跳（每 500 次循环约 500ms 翻转 PE1）、延时 }。
 * FreeRTOS、自检与 OTA 客户端本轮不实现；本文件是 Application 层的第一个编译单元。
 * 详见 docs/02_HAL_BSP接口设计.md §1.0、docs/01_架构总览.md §4
 */

#include <stddef.h>

#include "board_config.h"
#include "board_pins.h"
#include "crc_utils.h"
#include "dev_eth.h"
#include "fw_version.h"
#include "initcall.h"
#include "pl_crc.h"
#include "pl_gpio.h"
#include "pl_log.h"
#include "pl_net.h"
#include "pl_sys.h"
#include "pl_tick.h"
#include "pl_uart.h"

#define MAIN_LOOP_PERIOD_MS (1U)
#define UART_RESYNC_WAIT_MS (20U)
#define ETH_REBUILD_PERIOD_MS (5000U)

/* CRC 固定测试向量（docs/02 §2.2、§10.2）；任一不符说明 CRC 实现被破坏 */
#define CRC_VECTOR_WORD_BE_1   (0xDF8A8A2BU)   /**< 1 word 0x12345678，words_be 口径 */
#define CRC_VECTOR_FRAME_BE    (0x7FABA863U)   /**< 0x06 请求帧头 16B，words_be 口径 */
#define CRC_VECTOR_DIGITS      (0x0376E6E7U)   /**< "123456789"，字节流口径 */
#define CRC_VECTOR_EMPTY       (0xFFFFFFFFU)   /**< 空输入返回初值 */

static bool s_eth_rebuild_pending = false;
static uint32_t s_eth_rebuild_due_ms = 0U;

/* 网口重建：成功即清待办；失败置待办并由主循环每 5s 重试（非阻塞，不占死循环）。 */
static void app_eth_rebuild(void)
{
    if (dev_eth_restart() == ERR_OK) {
        s_eth_rebuild_pending = false;
        return;
    }

    s_eth_rebuild_pending = true;
    s_eth_rebuild_due_ms = pl_tick_ms() + ETH_REBUILD_PERIOD_MS;
    pl_log(PL_LOG_ERR, "net", "eth rebuild failed, retry in %u ms",
           (unsigned)ETH_REBUILD_PERIOD_MS);
}

/* CRC 自检：两种口径各用固定向量交叉验证（docs/02 §2.2、§10.2）。 */
static bool app_crc_selftest(void)
{
    static const uint32_t s_one_word[1] = {0x12345678U};
    static const uint32_t s_frame_words[4] = {0x5A5A5A5AU, 0x00000000U, 0x00004B06U, 0x00000000U};
    static const uint8_t s_digits[9] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};

    if (crc32_words_be(s_one_word, 1U) != CRC_VECTOR_WORD_BE_1) {
        return false;
    }
    if (crc32_words_be(s_frame_words, 4U) != CRC_VECTOR_FRAME_BE) {
        return false;
    }
    if (crc32_words_be(NULL, 0U) != CRC_VECTOR_EMPTY) {
        return false;
    }
    if (pl_crc32(s_digits, 9U) != CRC_VECTOR_DIGITS) {
        return false;
    }
    if (pl_crc32(NULL, 0U) != CRC_VECTOR_EMPTY) {
        return false;
    }

    return true;
}

/* 时钟变化后按新 PCLK 重算 USART1 BRR。发送忙时最多等 20ms（一帧日志量级），
   仍在忙说明上一帧被时钟切换打断，直接重建 USART 丢弃残余字节——否则波特率
   会一直停在旧 PCLK 上，后续日志全部乱码。 */
static void app_uart_resync(void)
{
    pl_uart_handle_t uart = pl_uart_get(PL_UART1);
    uint32_t start = pl_tick_ms();

    while (pl_uart_set_baud(uart, BOARD_UART_BAUD) == ERR_BUSY) {
        if ((int32_t)(pl_tick_ms() - start) >= (int32_t)UART_RESYNC_WAIT_MS) {
            (void)pl_uart_stop(uart);
            pl_uart_init();
            return;
        }
        pl_delay_ms(1U);
    }
}

/* 时钟事件处理：先修波特率再打日志（顺序不能反），恢复事件还要重建网口。
   失效期间 pl_sys 已把频率按硬件实际状态解码并重配 TIM6，这里只面向用户态。 */
static void app_clk_event(uint32_t events)
{
    bool recovered = (events & PL_SYS_EV_HSE_RECOVERED) != 0U;

    app_uart_resync();

    if ((events & PL_SYS_EV_HSE_LOST) != 0U) {
        pl_log(PL_LOG_ERR, "clk", "hse lost, adopt %lu Hz pclk %lu",
               (unsigned long)pl_sys_clk_hz(), (unsigned long)pl_sys_pclk_hz(0U));
    }
    if (recovered) {
        pl_log(PL_LOG_INFO, "clk", "hse recovered, sysclk %lu Hz",
               (unsigned long)pl_sys_clk_hz());
    }
    else if (((events & PL_SYS_EV_CLK_CHANGED) != 0U) &&
             ((events & PL_SYS_EV_HSE_LOST) == 0U)) {
        pl_log(PL_LOG_WARN, "clk", "clock changed, sysclk %lu Hz",
               (unsigned long)pl_sys_clk_hz());
    }

    if (recovered) {
        /* ETHPLL 在 HSE 失效期间失锁、PHY 无时钟：必须重建 MAC/PHY 才能恢复上网口 */
        app_eth_rebuild();
    }
}

int main(void)
{
    uint8_t ip[4] = {0};
    uint8_t mask[4] = {0};
    uint8_t gw[4] = {0};
    uint8_t mac[6] = {0};
    err_t err = ERR_OK;

    pl_sys_init();
    pl_gpio_init();
    initcall_run(__hw_initcall_start, __hw_initcall_end);

    /* LED 心跳指示：PE1 推挽输出、初始熄灭；主循环每 500 次循环（约 500ms）
       翻转一次，得到 1Hz 闪烁，作为 app 独立运行版正在运行的直接判据。
       先写电平再切输出模式，避免毛刺（见 pl_gpio.h 契约①）。 */
    pl_gpio_write((pl_port_t)BOARD_LED_RUN_PORT, (uint8_t)BOARD_LED_RUN_PIN, false);
    (void)pl_gpio_config((pl_port_t)BOARD_LED_RUN_PORT, (uint8_t)BOARD_LED_RUN_PIN,
                         PL_GPIO_OUT_PP, PL_PULL_NONE);

    pl_log(PL_LOG_INFO, "app", "%s %s v%s", PRODUCT_CODE, BUILD_TARGET_NAME, FW_VERSION);
    if (!app_crc_selftest()) {
        pl_log(PL_LOG_ERR, "crc", "selftest failed");
    }

    /* 网口最小闭环：MAC 由 dev_eth_init 派生，此处启动收发与 netif */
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

    /* TODO(next): osKernelInitialize() → 初始化任务 → 自检 → app_ota_init() */
    uint32_t led_ticks = 0U;
    for (;;) {
        uint32_t clk_events = 0U;

        /* ISR 日志事件出环（UART 通道）；RTT 单通道时为空操作 */
        pl_log_poll();

        /* 时钟服务：ISR 只检测，真正的自适应/重试/恢复在这里做（可能改 TIM6 时基） */
        pl_sys_clk_service();
        clk_events = pl_sys_clk_events_take();
        if (clk_events != 0U) {
            app_clk_event(clk_events);
        }

        if (s_eth_rebuild_pending &&
            ((int32_t)(pl_tick_ms() - s_eth_rebuild_due_ms) >= 0)) {
            app_eth_rebuild();
        }

        pl_net_poll();
        dev_eth_poll_link();

        led_ticks++;
        if (led_ticks >= (500U / MAIN_LOOP_PERIOD_MS)) {
            led_ticks = 0U;
            pl_gpio_toggle((pl_port_t)BOARD_LED_RUN_PORT, (uint8_t)BOARD_LED_RUN_PIN);
        }
        pl_delay_ms(MAIN_LOOP_PERIOD_MS);
    }
}
