/**
 * @file    pl_tick.cpp
 * @brief   C 兼容垫片：转发到 hal::Tick；迁移完成后删除
 *
 * TIM6 中断入口已移至 hal_tick.cpp（hal::Tick::on_tick_isr）。
 */

#include "pl_tick.h"

#include "hal_tick.hpp"

void pl_tick_init(void)
{
    hal::Tick::init();
}

uint32_t pl_tick_ms(void)
{
    return hal::Tick::ms();
}

uint64_t pl_tick_ms64(void)
{
    return hal::Tick::ms64();
}

uint32_t pl_tick_us(void)
{
    return hal::Tick::us();
}

void pl_delay_us(uint32_t us)
{
    hal::Tick::delay_us(us);
}

void pl_delay_ms(uint32_t ms)
{
    hal::Tick::delay_ms(ms);
}

void pl_tick_set_delay_delegate(pl_tick_delay_fn_t fn)
{
    hal::Tick::set_delay_delegate(fn);
}

err_t pl_tick_register_1ms(pl_tick_cb_t cb)
{
    return hal::Tick::register_1ms(cb);
}

err_t pl_tick_register_1ms_aux(pl_tick_cb_t cb)
{
    return hal::Tick::register_1ms_aux(cb);
}

void pl_tick_reconfig(void)
{
    hal::Tick::reconfig();
}
