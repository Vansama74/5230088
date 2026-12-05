/**
 * @file    hal_clock.cpp
 * @brief   hal::Clock 门面实现：频率/周期查询与事件转发（不写时钟寄存器）
 *
 * 频率缓存归 hal::ClockTree；HSE 状态/事件/回调归 hal::HseMonitor。
 */

#include "hal_clock.hpp"

#include "hal_clock_tree.hpp"

namespace hal
{

std::uint32_t Clock::hclk_hz()
{
    return ClockTree::instance().hclk_hz();
}

std::uint32_t Clock::pclk_hz(std::uint8_t bus)
{
    return ClockTree::instance().pclk_hz(bus);
}

std::uint32_t Clock::cycles()
{
    std::uint32_t cycles = 0U;

    __asm__ volatile("csrr %0, mcycle" : "=r"(cycles));
    return cycles;
}

std::uint32_t Clock::events_take()
{
    return HseMonitor::instance().events_take();
}

err_t Clock::register_change_cb(ClockChangeCb cb)
{
    return HseMonitor::instance().register_change_cb(cb);
}

bool Clock::hse_lost()
{
    return HseMonitor::instance().hse_lost();
}

std::uint32_t Clock::css_events()
{
    return HseMonitor::instance().css_events();
}

bool Clock::css_enabled()
{
    return ClockTree::instance().css_enabled();
}

} // namespace hal
