/**
 * @file    rec_main.cpp
 * @brief   Recovery 目标入口（M4'+M9-a）：StartupBase 派生 + dev::Eth/svc::Net/iap
 *
 * 骨架顺序见 startup_base.hpp（docs/②架构契约/①架构与总规划.md §4.15.2）；
 * do_bringup = 网口 bring-up + 参数装载 + iap 初始化；do_role = IWDG + 主循环
 * { Net poll、Eth 链路轮询、iap poll、LED、喂狗 }（M9-d 类化 rec::MainLoop）。
 * 60s 等待语义（docs/②架构契约/③Flash分区与Bootloader.md §7.2）：RECOVERY_REQ/DOWNLOADING
 * 等待 0x04；FAILED/IDLE 且 App 有效 → 60s 后复位回 App。
 */

#include "rec_iap.h"
#include "rec_main_loop.h"

#include "board_config.h"
#include "board_pins.h"
#include "dev_bootmeta.hpp"
#include "dev_param.hpp"
#include "eth_dev.hpp"
#include "flash_map.h"
#include "hal_clock_tree.hpp"
#include "hal_crc.hpp"
#include "hal_fault.hpp"
#include "hal_gpio.hpp"
#include "hal_iwdg.hpp"
#include "hal_led_blinker.hpp"
#include "hal_log.hpp"
#include "hal_tick.hpp"
#include "startup_base.hpp"
#include "svc_net.hpp"

using namespace rec;

namespace
{

constexpr std::uint32_t k_loop_ms = 1U;
constexpr std::uint32_t k_run_revert_ms = 500U; /* 数据停 500ms 后 RUN 回常亮 */
constexpr std::uint32_t k_wait_04_ms = 60000U;  /* docs/②架构契约/③Flash分区与Bootloader.md §7.2 等待 0x04 */

/* STAT 灯引擎（Blink 500ms：一秒两闪）；RUN 灯保持直接 GPIO（数据同步闪烁
   为业务语义，M9-d MainLoop 类化时收编） */
hal::LedBlinker s_stat_led;

void led_off()
{
    s_stat_led.init(static_cast<std::uint8_t>(BOARD_LED_STAT_PORT), static_cast<std::uint8_t>(BOARD_LED_STAT_PIN),
                    hal::LedBlinker::Mode::Off);
    hal::gpio_detail::write(BOARD_LED_RUN_PORT, BOARD_LED_RUN_PIN, false);
    (void)hal::gpio_detail::config(BOARD_LED_RUN_PORT, BOARD_LED_RUN_PIN, hal::GpioMode::OutPP, hal::GpioPull::None);
}

void apply_params()
{
    dev_param_t p = {};
    (void)dev::Param::instance().load(p);

    std::uint8_t ip[4] = {0U, 0U, 0U, 0U};
    std::uint8_t mask[4] = {0U, 0U, 0U, 0U};
    std::uint8_t gw[4] = {0U, 0U, 0U, 0U};
    if (svc::Net::instance().get_ip(ip, mask, gw) == ERR_OK)
    {
        const bool same = (ip[0] == p.ip[0]) && (ip[1] == p.ip[1]) && (ip[2] == p.ip[2]) && (ip[3] == p.ip[3]) &&
                          (mask[0] == p.mask[0]) && (mask[1] == p.mask[1]) && (mask[2] == p.mask[2]) &&
                          (mask[3] == p.mask[3]) && (gw[0] == p.gw[0]) && (gw[1] == p.gw[1]) && (gw[2] == p.gw[2]) &&
                          (gw[3] == p.gw[3]);
        if (!same)
        {
            (void)svc::Net::instance().set_ip(p.ip, p.mask, p.gw);
        }
    }
}

class RecoveryStartup final : public common::StartupBase
{
  private:
    void do_bringup() override
    {
        /* 网口：类化消费面（dev::Eth + svc::Net）；MAC 由 hw initcall 派生 */
        const err_t err = dev::Eth::instance().start();
        if (err != ERR_OK)
        {
            hal::Log::write(hal::Log::Level::Err, "eth", "bring-up failed %d", (int)err);
        }
        else
        {
            /* netif 创建由 L6 启动编排执行（§4.1 约束⑧：dev::Eth 不感知 svc::Net） */
            if (svc::Net::instance().up() != ERR_OK)
            {
                hal::Log::write(hal::Log::Level::Err, "net", "up failed after bring-up");
            }
            std::uint8_t ip[4] = {0U, 0U, 0U, 0U};
            std::uint8_t mask[4] = {0U, 0U, 0U, 0U};
            std::uint8_t gw[4] = {0U, 0U, 0U, 0U};
            if (svc::Net::instance().get_ip(ip, mask, gw) == ERR_OK)
            {
                hal::Log::write(hal::Log::Level::Info, "net", "ip %u.%u.%u.%u mask %u.%u.%u.%u gw %u.%u.%u.%u", ip[0],
                                ip[1], ip[2], ip[3], mask[0], mask[1], mask[2], mask[3], gw[0], gw[1], gw[2], gw[3]);
            }
        }
        apply_params();

        rec_iap_init();
    }

    void do_role() override
    {
        led_off(); /* 两灯 GPIO 初始化（原 main 内联时序，M9-a 移此） */
        hal::Iwdg::start();
        s_stat_led.set_mode(hal::LedBlinker::Mode::Blink500ms);

        MainLoop::instance().run(); /* 永不返回（M9-d 类化） */
    }
};

RecoveryStartup s_startup;

} // namespace

/* HardFault 兜底（补齐，原落 weak Default_Handler 死循环 → IWDG
   复位风暴、现场不可查——App 十项修复同类缺陷）：现场由 hal::Fault 落
   .noinit，软复位重走启动链。 */
extern "C" void HardFault_Handler(void) __attribute__((interrupt("WCH-Interrupt-fast")));

extern "C" void HardFault_Handler(void)
{
    hal::Fault::record_hardfault();
    hal::ClockTree::instance().reset();
}

int main(void)
{
    s_startup.run();

    /* run() 永不返回；防御性占位 */
    for (;;)
    {
    }
}
