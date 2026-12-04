/**
 * @file    rec_main.cpp
 * @brief   Recovery 目标入口：类化主循环（M4'）——dev::Eth + svc::Net + iap 会话
 *
 * 启动链：pl_sys/gpio → hw initcall（dev_eth_init 注册 MAC 并 pl_eth_setup）
 * → 参数装载（dev::Param → 运行期 IP）→ dev::Eth::start（≤3s 等链路）→
 * rec_iap_init（UDP 10011）→ IWDG → 主循环 { svc::Net poll、Eth 链路轮询、
 * iap 会话 poll、LED 闪烁、喂狗 }。
 * 60s 等待语义（docs/②架构契约/③Flash分区与Bootloader.md §7.2）：RECOVERY_REQ/DOWNLOADING 等待 0x04；
 * FAILED/IDLE 且 App 有效 → 60s 后复位回 App。
 * 详见 docs/②架构契约/③Flash分区与Bootloader.md §7
 */

#include "rec_iap.h"

#include "board_config.h"
#include "board_pins.h"
#include "dev_bootmeta.hpp"
#include "dev_param.hpp"
#include "eth_dev.hpp"
#include "flash_map.h"
#include "fw_version.h"
#include "initcall.h"
#include "pl_gpio.h"
#include "hal_crc.hpp"
#include "hal_fault.hpp"
#include "hal_iwdg.hpp"
#include "hal_log.hpp"
#include "pl_sys.h"
#include "hal_tick.hpp"
#include "svc_net.hpp"

using namespace rec;

namespace {

constexpr std::uint32_t k_loop_ms = 1U;
constexpr std::uint32_t k_led_toggle_ms = 250U;       /* STAT 500ms 周期：一秒两闪，占空比 0.5 */
constexpr std::uint32_t k_run_revert_ms = 500U;       /* 数据停 500ms 后 RUN 回常亮 */
constexpr std::uint32_t k_wait_04_ms = 60000U;        /* docs/②架构契约/③Flash分区与Bootloader.md §7.2 等待 0x04 */
constexpr std::uint16_t k_err_timeout = 0x0108U;      /* E_TIMEOUT（docs/②架构契约/④远程升级协议.md §9.2） */

void led_off()
{
    pl_gpio_write((pl_port_t)BOARD_LED_STAT_PORT, (uint8_t)BOARD_LED_STAT_PIN, false);
    (void)pl_gpio_config((pl_port_t)BOARD_LED_STAT_PORT, (uint8_t)BOARD_LED_STAT_PIN,
                         PL_GPIO_OUT_PP, PL_PULL_NONE);
    pl_gpio_write((pl_port_t)BOARD_LED_RUN_PORT, (uint8_t)BOARD_LED_RUN_PIN, false);
    (void)pl_gpio_config((pl_port_t)BOARD_LED_RUN_PORT, (uint8_t)BOARD_LED_RUN_PIN,
                         PL_GPIO_OUT_PP, PL_PULL_NONE);
}

void apply_params()
{
    dev_param_t p = {};
    (void)dev::Param::instance().load(p);

    std::uint8_t ip[4] = {0U, 0U, 0U, 0U};
    std::uint8_t mask[4] = {0U, 0U, 0U, 0U};
    std::uint8_t gw[4] = {0U, 0U, 0U, 0U};
    if (svc::Net::instance().get_ip(ip, mask, gw) == ERR_OK) {
        const bool same = (ip[0] == p.ip[0]) && (ip[1] == p.ip[1]) && (ip[2] == p.ip[2]) &&
                          (ip[3] == p.ip[3]) && (mask[0] == p.mask[0]) && (mask[1] == p.mask[1]) &&
                          (mask[2] == p.mask[2]) && (mask[3] == p.mask[3]) &&
                          (gw[0] == p.gw[0]) && (gw[1] == p.gw[1]) && (gw[2] == p.gw[2]) &&
                          (gw[3] == p.gw[3]);
        if (!same) {
            (void)svc::Net::instance().set_ip(p.ip, p.mask, p.gw);
        }
    }
}

} // namespace

/* HardFault 兜底（2026-12-04 补齐，原落 weak Default_Handler 死循环 → IWDG
   复位风暴、现场不可查——App 十项修复同类缺陷，docs/②架构契约/①架构与总规划.md §1 #2）：
   现场由 hal::Fault 落 .noinit，软复位重走启动链。 */
extern "C" void HardFault_Handler(void) __attribute__((interrupt("WCH-Interrupt-fast")));

extern "C" void HardFault_Handler(void)
{
    hal::Fault::record_hardfault();
    pl_sys_reset();
}

int main(void)
{
    pl_sys_init();
    hal::Tick::init(); /* 时基先于 initcall 内任何延时依赖（2026-12-04 实证） */
    pl_gpio_init();
    initcall_run(__hw_initcall_start, __hw_initcall_end);

    led_off();
    /* Recovery 阶段：STAT 500ms 周期闪烁（主循环驱动）；RUN 常亮，收数据时同步闪烁 */
    pl_gpio_write((pl_port_t)BOARD_LED_RUN_PORT, (uint8_t)BOARD_LED_RUN_PIN, true);

    hal::Log::write(hal::Log::Level::Info, "rec", "%s %s v%s", PRODUCT_CODE, BUILD_TARGET_NAME, FW_VERSION);
    hal::Fault::report_on_boot(); /* 上次 trap 现场（.noinit 跨复位保留） */

    if (!hal::Crc::selftest()) {
        hal::Log::write(hal::Log::Level::Err, "crc", "selftest failed");
    }

    /* 网口：类化消费面（dev::Eth + svc::Net）；MAC 由 hw initcall 派生 */
    const err_t err = dev::Eth::instance().start();
    if (err != ERR_OK) {
        hal::Log::write(hal::Log::Level::Err, "eth", "bring-up failed %d", (int)err);
    }
    else {
        std::uint8_t ip[4] = {0U, 0U, 0U, 0U};
        std::uint8_t mask[4] = {0U, 0U, 0U, 0U};
        std::uint8_t gw[4] = {0U, 0U, 0U, 0U};
        if (svc::Net::instance().get_ip(ip, mask, gw) == ERR_OK) {
            hal::Log::write(hal::Log::Level::Info, "net", "ip %u.%u.%u.%u mask %u.%u.%u.%u gw %u.%u.%u.%u",
                   ip[0], ip[1], ip[2], ip[3], mask[0], mask[1], mask[2], mask[3],
                   gw[0], gw[1], gw[2], gw[3]);
        }
    }
    apply_params();

    rec_iap_init();
    hal::Iwdg::start();

    /* 60s 等待语义（docs/②架构契约/③Flash分区与Bootloader.md §7.2） */
    dev_bootmeta_t meta = {};
    (void)dev::BootMeta::instance().read(meta);
    const bool wait_for_04 = (meta.update_sta == BOOT_STATE_RECOVERY_REQ) ||
                             (meta.update_sta == BOOT_STATE_DOWNLOADING);
    const bool app_valid = (meta.app_size != 0U) && (meta.app_size <= APP_SIZE);
    std::uint32_t deadline_ms = hal::Tick::ms() + k_wait_04_ms;

    std::uint32_t led_next_ms = hal::Tick::ms() + k_led_toggle_ms;
    std::uint32_t run_last_ms = 0U;
    std::uint32_t run_rx_seen = 0U;
    bool run_blink = false;
    bool run_on = true;
    for (;;) {
        svc::Net::instance().poll(0U);
        dev::Eth::instance().poll_link();
        rec_iap_poll();
        hal::Iwdg::feed();

        /* STAT：500ms 周期（一秒两闪） */
        if ((int32_t)(hal::Tick::ms() - led_next_ms) >= 0) {
            led_next_ms += k_led_toggle_ms;
            pl_gpio_toggle((pl_port_t)BOARD_LED_STAT_PORT, (uint8_t)BOARD_LED_STAT_PIN);
        }

        /* RUN：常亮；每收到一个有效 0x05 数据帧翻转一次（与数据同步）；
           数据停止 500ms 后回常亮 */
        {
            const std::uint32_t now = hal::Tick::ms();
            const std::uint32_t rx = rec_iap_rx_frames();

            if (rx != run_rx_seen) {
                run_rx_seen = rx;
                run_blink = true;
                run_on = !run_on;
                run_last_ms = now;
                pl_gpio_write((pl_port_t)BOARD_LED_RUN_PORT, (uint8_t)BOARD_LED_RUN_PIN, run_on);
            }
            else if (run_blink && ((int32_t)(now - run_last_ms) >= (int32_t)k_run_revert_ms)) {
                run_blink = false;
                run_on = true;
                pl_gpio_write((pl_port_t)BOARD_LED_RUN_PORT, (uint8_t)BOARD_LED_RUN_PIN, true);
            }
        }

        /* 等待 0x04：会话建立后不再计时；超时落 FAILED 并按 App 有效性复位 */
        if (!rec_iap_downloading() && ((int32_t)(hal::Tick::ms() - deadline_ms) >= 0)) {
            if (wait_for_04) {
                meta.update_sta = BOOT_STATE_FAILED;
                meta.last_error = k_err_timeout;
                (void)dev::BootMeta::instance().write(meta);
                hal::Log::write(hal::Log::Level::Warn, "rec", "wait 0x04 timeout, reset");
                pl_sys_reset();
            }
            else if (app_valid) {
                hal::Log::write(hal::Log::Level::Info, "rec", "idle 60s, back to app");
                pl_sys_reset();
            }
            deadline_ms = hal::Tick::ms() + k_wait_04_ms; /* 留在 Recovery：重新计时 */
        }

        hal::Tick::delay_ms(k_loop_ms);
    }
}
