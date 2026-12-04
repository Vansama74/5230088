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
#include "hal_gpio.hpp"
#include "hal_iwdg.hpp"
#include "hal_log.hpp"
#include "pl_sys.h"
#include "hal_tick.hpp"

namespace {

constexpr std::uint32_t k_stat_toggle_ms = 1000U; /* 2s 周期，占空比 0.5 */
std::uint32_t s_led_next_ms = 0U;
bool s_led_started = false;

void led_off()
{
    hal::gpio_detail::write(BOARD_LED_STAT_PORT, BOARD_LED_STAT_PIN, false);
    (void)hal::gpio_detail::config(BOARD_LED_STAT_PORT, BOARD_LED_STAT_PIN,
                                  hal::GpioMode::OutPP, hal::GpioPull::None);
    hal::gpio_detail::write(BOARD_LED_RUN_PORT, BOARD_LED_RUN_PIN, false);
    (void)hal::gpio_detail::config(BOARD_LED_RUN_PORT, BOARD_LED_RUN_PIN,
                                  hal::GpioMode::OutPP, hal::GpioPull::None);
}

} // namespace

/* HardFault 兜底：跳转 App 的窗口期（App 尚未写 mtvec）意外异常会落入 Boot
   向量表；先把现场落到固定 RAM（0x20022000，App .bss 之上、栈水位之下，
   启动不清），软复位重走决策流程。格式与 App 侧一致。 */
extern "C" void HardFault_Handler(void) __attribute__((interrupt("WCH-Interrupt-fast")));

extern "C" void HardFault_Handler(void)
{
    volatile std::uint32_t *rec = (volatile std::uint32_t *)0x20022000U;

    rec[0] = 0xDEADF00DU;
    __asm__ volatile("csrr %0, mepc" : "=r"(rec[1]));
    __asm__ volatile("csrr %0, mcause" : "=r"(rec[2]));
    __asm__ volatile("csrr %0, mtval" : "=r"(rec[3]));
    rec[4] = rec[4] + 1U;
    pl_sys_reset();
}

/* Bootloader 阶段 LED 服务：STAT 2s 一闪、RUN 常灭。长任务（安装/回滚）中调用。 */
extern "C" void boot_led_service(void)
{
    const std::uint32_t now = hal::Tick::ms();

    if (!s_led_started) {
        s_led_started = true;
        s_led_next_ms = now + k_stat_toggle_ms;
        hal::gpio_detail::write(BOARD_LED_STAT_PORT, BOARD_LED_STAT_PIN, true);
        return;
    }
    if ((std::int32_t)(now - s_led_next_ms) >= 0) {
        s_led_next_ms += k_stat_toggle_ms;
        hal::gpio_detail::toggle(BOARD_LED_STAT_PORT, BOARD_LED_STAT_PIN);
    }
}

int main(void)
{
    pl_sys_init();
    hal::Tick::init(); /* 时基先于 initcall 内任何延时依赖（2026-12-04 实证） */
    hal::gpio_detail::init_ports(); /* gpio 完成 */
    initcall_run(__hw_initcall_start, __hw_initcall_end); /* initcall 完成 */
    led_off();
    boot_led_service(); /* STAT 亮起，RUN 保持常灭 */

    hal::Log::write(hal::Log::Level::Info, "boot", "%s %s v%s", PRODUCT_CODE, BUILD_TARGET_NAME, FW_VERSION);

    if (crc_utils_selftest() != ERR_OK) {
        hal::Log::write(hal::Log::Level::Err, "crc", "selftest failed");
    }

    /* boot 无网口、无长阻塞：initcall 后立即启动 IWDG（docs/05 §6.1） */
    hal::Iwdg::start();

    boot::Controller::instance().run();

    /* run() 永不返回；防御性占位 */
    for (;;) {
        hal::Iwdg::feed();
        hal::Tick::delay_ms(1U);
    }
}
