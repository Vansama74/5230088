/**
 * @file    startup_base.cpp
 * @brief   common::StartupBase 实现：三工程启动骨架；契约见 startup_base.hpp
 *
 * M9-a：App/Boot/Recovery 内联编排收敛为 Template Method 骨架
 * （docs/②架构契约/①架构与总规划.md §4.15.2）；M8 启动链修复（时基先行/首启
 * 喂狗/Fault 上报等）从此只有一份。
 */

#include "startup_base.hpp"

#include "board_config.h"
#include "fw_version.h"
#include "hal_clock.hpp"
#include "hal_crc.hpp"
#include "hal_fault.hpp"
#include "hal_gpio.hpp"
#include "hal_hse_monitor.hpp"
#include "hal_iwdg.hpp"
#include "hal_log.hpp"
#include "hal_tick.hpp"
#include "initcall.h"

namespace
{

void banner()
{
    hal::Log::write(hal::Log::Level::Info, BUILD_TARGET_NAME, "%s %s v%s", PRODUCT_CODE, BUILD_TARGET_NAME, FW_VERSION);
    hal::Log::write(hal::Log::Level::Info, "clk", "sysclk %lu Hz pclk %lu css %s", (unsigned long)hal::Clock::hclk_hz(),
                    (unsigned long)hal::Clock::pclk_hz(hal::Bus::Apb1), hal::Clock::css_enabled() ? "on" : "off");
}

void crc_selftest()
{
    if (!hal::Crc::selftest())
    {
        hal::Log::write(hal::Log::Level::Err, "crc", "selftest failed");
    }
}

} // namespace

namespace common
{

void StartupBase::run()
{
    /* 时钟树先于一切依赖 PCLK 的初始化；形态由派生类覆写（Boot 为 HSI-only）。
       HSE 监测状态机紧随其后注册 TIM6 1ms 停振检测（时基启动前挂槽）。 */
    hal::ClockTree::instance().init(clock_config());
    hal::HseMonitor::instance().init();
    /* 时基先于一切延时依赖初始化：hw initcall 里有模块在 hal_tick 之前
       调 pl_delay_ms（板上实证死等点）。 */
    hal::Tick::init();
    /* 首启喂狗：Boot 跳转前 IWDG 已在运行（无法停止），慢安装（>20s）后
       首启会被 5s 超时咬死（板上实证）；Boot/Recovery 自身启动
       时 IWDG 未运行，feed 无害。 */
    hal::Iwdg::feed();
    hal::gpio_detail::init_ports();
    initcall_run(__hw_initcall_start, __hw_initcall_end);

    banner();
    hal::Fault::report_on_boot(); /* 上次 trap/断言现场（.noinit 跨复位保留） */
    crc_selftest();

    do_bringup();
    do_role(); /* 永不返回 */
}

} // namespace common
