/**
 * @file    hal_hse_monitor.cpp
 * @brief   hal::HseMonitor 实现：停振恢复状态观测封装；契约见 hal_hse_monitor.hpp
 *
 * M9-b（2026-12-05）：裁决 #28 观测封装形态落地（pl_sys 状态机保留，本类为
 * 观测面；完整迁移待板上验证阶段评估）。
 */

#include "hal_hse_monitor.hpp"

#include "initcall.h"
#include "pl_sys.h"

namespace hal {

HseMonitor &HseMonitor::instance()
{
    static HseMonitor inst;
    return inst;
}

void HseMonitor::init()
{
    state_ = pl_sys_hse_lost() ? State::Lost : State::Stable;
    inited_ = true;
}

HseMonitor::State HseMonitor::state() const
{
    return state_;
}

std::uint32_t HseMonitor::lost_count() const
{
    return lost_count_;
}

void HseMonitor::service()
{
    if (!inited_) {
        return;
    }

    pl_sys_clk_service();

    const State now = pl_sys_hse_lost() ? State::Lost : State::Stable;

    if ((state_ == State::Stable) && (now == State::Lost)) {
        lost_count_++; /* Stable→Lost 沿：累计停振次数（观测） */
    }
    state_ = now;
}

} // namespace hal

static void hal_hse_monitor_initcall(void)
{
    hal::HseMonitor::instance().init();
}

hw_pl_initcall(hal_hse_monitor_initcall);
