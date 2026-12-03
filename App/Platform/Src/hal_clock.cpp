/**
 * @file    hal_clock.cpp
 * @brief   hal::Clock 门面实现：委托 pl_sys 的时钟状态机（时钟写入仍在 pl_sys）
 */

#include "hal_clock.hpp"

#include "pl_sys.h"

namespace hal {

std::uint32_t Clock::hclk_hz()
{
    return pl_sys_clk_hz();
}

std::uint32_t Clock::pclk_hz(std::uint8_t bus)
{
    return pl_sys_pclk_hz(bus);
}

std::uint32_t Clock::cycles()
{
    return pl_sys_cycles();
}

std::uint32_t Clock::events_take()
{
    return pl_sys_clk_events_take();
}

err_t Clock::register_change_cb(ClockChangeCb cb)
{
    return pl_sys_clk_change_register(cb);
}

bool Clock::hse_lost()
{
    return pl_sys_hse_lost();
}

std::uint32_t Clock::css_events()
{
    return pl_sys_css_events();
}

} // namespace hal
