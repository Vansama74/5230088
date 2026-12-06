/**
 * @file    app_startup.h
 * @brief   App 启动编排类：common::StartupBase 派生（Template Method，M9-a）
 *
 * 骨架顺序见 startup_base.hpp（docs/②架构契约/①架构与总规划.md §4.15.2）：
 *  do_bringup = 网口 bring-up；do_role = QP/QK 初始化 + LED 初始化 +
 *  sw initcall（AO 启动）→ QF::run（永不返回）。
 * M13 ① 类壳收归：两灯引擎收归私有静态成员；ISR 锁存豁免清单见
 * app_startup.cpp 文件头。
 */

#pragma once

#include "hal_led_blinker.hpp"
#include "startup_base.hpp"

namespace app
{

/** @brief 启动编排：main 只调 instance().run()。 */
class Startup final : public common::StartupBase
{
  public:
    static Startup &instance();

    /** @brief Q_onError 门控：AO 全部启动后为 true（原 app_ao_ready 全局）。 */
    static bool ao_ready();

    /** @brief AO 启动编排（sw initcall）完成后置位门控。 */
    static void mark_ao_ready();

    /** @brief STAT 灯引擎（LedAO 消费面，M9-a）。 */
    static hal::LedBlinker &stat_led();

    /** @brief RUN 灯引擎（LedAO 消费面，M9-a）。 */
    static hal::LedBlinker &run_led();

  private:
    Startup() = default;

    void do_bringup() override;
    void do_role() override;

    static volatile bool s_ao_ready;

    static hal::LedBlinker s_stat_led; /**< STAT 灯引擎（LedAO 消费面） */
    static hal::LedBlinker s_run_led;  /**< RUN 灯引擎（LedAO 消费面） */
};

} // namespace app
