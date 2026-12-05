/**
 * @file    boot_main.cpp
 * @brief   Bootloader 目标入口（M5'+M9-a）：StartupBase 派生 + STAT 灯引擎
 *
 * 骨架顺序见 startup_base.hpp（docs/②架构契约/①架构与总规划.md §4.15.2）；
 * Boot 无网口无 bring-up，do_role = LED 初始化 + IWDG + BootController::run。
 * 详见 docs/②架构契约/③Flash分区与Bootloader.md §6
 */

#include "boot.h"

#include "board_config.h"
#include "board_pins.h"
#include "hal_clock_tree.hpp"
#include "hal_fault.hpp"
#include "hal_iwdg.hpp"
#include "hal_led_blinker.hpp"
#include "hal_tick.hpp"
#include "startup_base.hpp"

namespace
{

/* STAT 灯引擎（Blink 2s：Boot 阶段语义）；boot_led_service 长任务中驱动 */
hal::LedBlinker s_stat_led;

class BootStartup final : public common::StartupBase
{
  private:
    /* Boot 为 HSI-only（HSE 间歇停振下建 HSE-PLL 会在停振瞬间挂死） */
    hal::ClockTree::Config clock_config() override
    {
        return hal::ClockTree::Config::HsiOnly;
    }

    void do_bringup() override
    {
        /* boot 无网口、无 bring-up */
    }

    void do_role() override
    {
        s_stat_led.init(static_cast<std::uint8_t>(BOARD_LED_STAT_PORT), static_cast<std::uint8_t>(BOARD_LED_STAT_PIN),
                        hal::LedBlinker::Mode::Blink2s);

        /* boot 无网口、无长阻塞：initcall 后立即启动 IWDG（docs/②架构契约/③Flash分区与Bootloader.md §6.1） */
        hal::Iwdg::start();

        boot::Controller::instance().run(); /* 永不返回 */
    }
};

BootStartup s_startup;

} // namespace

/* Bootloader 阶段 LED 服务：STAT 2s 闪烁。长任务（安装/回滚）中调用。 */
extern "C" void boot_led_service(void)
{
    s_stat_led.poll();
}

/* HardFault 兜底：跳转 App 的窗口期（App 尚未写 mtvec）意外异常会落入 Boot
   向量表；现场由 hal::Fault 落固定 RAM 0x20022000（App .bss 之上、栈水位
   之下，启动不清——Boot 分支存储 ABI，docs/②架构契约/①架构与总规划.md §3.2），
   软复位重走决策流程。 */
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
        hal::Iwdg::feed();
        hal::Tick::delay_ms(1U);
    }
}
