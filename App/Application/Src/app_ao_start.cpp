/**
 * @file    app_ao_start.cpp
 * @brief   AO 启动编排：固定顺序创建所有活动对象（M3-3/M3-4）
 *
 * 顺序即契约：LedAO（被依赖）→ Supervisor（路由/时钟）→ NetAO（lwIP 封装）
 * → TestAO（测试）→ DiagAO（最后启动 IWDG）。全部在 sw initcall 内、
 * 调度器运行后执行；QF::init 与事件池已在 main 中完成。
 */

#include "app_ao_start.h"

#include "ao_stats.hpp"
#include "app_diag_ao.h"
#include "app_led_ao.h"
#include "app_net_ao.h"
#include "app_startup.h"
#include "app_supervisor_ao.h"
#include "app_test_ao.h"
#include "initcall.h"

namespace {

void ao_boot()
{
    ao::Stats::instance().init();
    app::AoBase<app::LedAO, 16U>::start_ao(4U);
    app::AoBase<app::Supervisor, 16U>::start_ao(3U);
    app::AoBase<app::NetAO, 32U>::start_ao(5U);
    app::AoBase<app::TestAO, 16U>::start_ao(6U);
    app::AoBase<app::DiagAO, 16U>::start_ao(2U);
    app::Startup::mark_ao_ready(); /* Q_onError 门控：此后才向 DiagAO 投递断言事件 */
}

sw_app_initcall(ao_boot);

} // namespace
