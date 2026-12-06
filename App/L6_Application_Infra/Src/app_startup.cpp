/**
 * @file    app_startup.cpp
 * @brief   app::Startup 实现：StartupBase 派生 + LED 两灯 + HardFault 兜底
 *
 * M9-a：编排收敛至 common::StartupBase 骨架；dev::Led 上收
 * hal::LedBlinker（docs/②架构契约/①架构与总规划.md §4.3）。
 * M13 ① 类壳收归：两灯引擎收归私有静态成员。
 * ISR 锁存豁免清单：无文件级状态（tick_1ms 的 ISR 语义由 hal::LedBlinker 承担）。
 * HardFault 兜底：App 启动早期 trap 时（mtvec 已指向 App 表）会进这里。
 * 原 weak Default_Handler 是死循环 → IWDG 5s 复位风暴，现场无处可查
 * （板上实证：tick 停在 836ms、反复重启）。改为记录现场后软复位，
 * 现场由 hal::Fault 落 .noinit（软件复位不清、不在 .bss 清零范围）。
 */

#include "app_startup.h"

#include <stddef.h>

#include "app_qp.h"
#include "board_config.h"
#include "board_pins.h"
#include "eth_dev.hpp"
#include "hal_clock_tree.hpp"
#include "hal_fault.hpp"
#include "hal_iwdg.hpp"
#include "hal_led_blinker.hpp"
#include "hal_log.hpp"
#include "initcall.h"
#include "qp_port.hpp"
#include "svc_net.hpp"

namespace app
{

volatile bool Startup::s_ao_ready = false;

/* 两灯引擎实例（RUN=呼吸 3s、STAT=常亮）；LedAO 消费面直调（M9-a） */
hal::LedBlinker Startup::s_stat_led;
hal::LedBlinker Startup::s_run_led;

hal::LedBlinker &Startup::stat_led()
{
    return s_stat_led;
}

hal::LedBlinker &Startup::run_led()
{
    return s_run_led;
}

Startup &Startup::instance()
{
    static Startup inst;
    return inst;
}

bool Startup::ao_ready()
{
    return s_ao_ready;
}

void Startup::mark_ao_ready()
{
    s_ao_ready = true;
}

void Startup::do_bringup()
{
    std::uint8_t mac[6] = {0U, 0U, 0U, 0U, 0U, 0U};

    if (dev::Eth::instance().get_mac(mac) == ERR_OK)
    {
        hal::Log::write(hal::Log::Level::Info, "eth", "mac %02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2],
                        mac[3], mac[4], mac[5]);
    }

    hal::Iwdg::feed();
    const err_t err = dev::Eth::instance().start();
    if (err != ERR_OK)
    {
        /* 启动 bring-up 失败（ERR_TIMEOUT：3s 未插线）：网口重建由 NetAO
           的 1s 链路轮询按 5s 间隔自动重试 */
        hal::Log::write(hal::Log::Level::Err, "eth", "bring-up failed %d", (int)err);
        return;
    }

    /* netif 创建由 L6 启动编排执行（§4.1 约束⑧：dev::Eth 不感知 svc::Net） */
    if (svc::Net::instance().up() != ERR_OK)
    {
        hal::Log::write(hal::Log::Level::Err, "net", "up failed after bring-up");
        return;
    }

    std::uint8_t ip[4] = {0U, 0U, 0U, 0U};
    std::uint8_t mask[4] = {0U, 0U, 0U, 0U};
    std::uint8_t gw[4] = {0U, 0U, 0U, 0U};
    if (svc::Net::instance().get_ip(ip, mask, gw) == ERR_OK)
    {
        hal::Log::write(hal::Log::Level::Info, "net", "ip %u.%u.%u.%u mask %u.%u.%u.%u gw %u.%u.%u.%u", ip[0], ip[1],
                        ip[2], ip[3], mask[0], mask[1], mask[2], mask[3], gw[0], gw[1], gw[2], gw[3]);
    }
}

void Startup::do_role()
{
    app_qp_init(); /* QP/QK 内核与事件框架就绪 */
    hal::Iwdg::feed();

    /* LED 两灯初始化（原 dev_led_init 的 hw initcall 时序，M9-a 移此） */
    s_stat_led.init(static_cast<std::uint8_t>(BOARD_LED_STAT_PORT), static_cast<std::uint8_t>(BOARD_LED_STAT_PIN),
                    hal::LedBlinker::Mode::Off);
    s_run_led.init(static_cast<std::uint8_t>(BOARD_LED_RUN_PORT), static_cast<std::uint8_t>(BOARD_LED_RUN_PIN),
                   hal::LedBlinker::Mode::Off);

    /* sw 段 initcall：AO 启动编排（app_ao_start.cpp：Led→Supervisor→Net→
       Test→Diag，DiagAO 最后启动 IWDG） */
    initcall_run(__sw_initcall_start, __sw_initcall_end);

    /* QK 内核启动：QK_INIT 已在 QF::init 完成（软件中断配置）；run 进入
       idle 循环，永不返回 */
    QP::QF::run();
}

} // namespace app

/* HardFault 兜底（ISR 向量覆盖 startup 的 weak 定义）：
   现场落 hal::Fault（.noinit），随后软复位重走启动链 */
extern "C" void HardFault_Handler(void) __attribute__((interrupt("WCH-Interrupt-fast")));

extern "C" void HardFault_Handler(void)
{
    hal::Fault::record_hardfault();
    hal::ClockTree::instance().reset();
}
