/**
 * @file    app_led_ao.cpp
 * @brief   LedAO 实现与启动（M3-1）；契约见 app_led_ao.h
 *
 * 首个 QP 活动对象：静态实例 + 静态队列/栈；100ms QTimeEvt 驱动翻转；
 * 启动后投递一条 SIG_LED_SET（小事件池）验证 池→队列→分派→回收 全链路。
 */

#include "app_led_ao.h"

#include "ao_events.hpp"
#include "dev_led.h"
#include "initcall.h"

namespace app {

namespace {
constexpr std::uint32_t k_tick_ms = 100U;
}

LedAO::LedAO()
    : QP::QActive(Q_STATE_CAST(&LedAO::initial)), tick_(this, ao_evt::SIG_TIMEOUT, 0U)
{
}

LedAO &LedAO::instance()
{
    /* 函数内静态：首次调用必须在 QF::init 之后（当前由 sw initcall 保证） */
    static LedAO s_instance;

    return s_instance;
}

Q_STATE_DEF(LedAO, initial)
{
    (void)e;

    dev::Led::stat().set(dev::LedMode::Solid);
    dev::Led::run().set(dev::LedMode::Heartbeat1s);
    tick_.armX(k_tick_ms, k_tick_ms);

    return tran(Q_STATE_CAST(&LedAO::running));
}

Q_STATE_DEF(LedAO, running)
{
    switch (e->sig) {
        case Q_ENTRY_SIG:
            return Q_RET_HANDLED;
        case Q_EXIT_SIG:
            return Q_RET_HANDLED;
        case ao_evt::SIG_LED_SET: {
            auto const *ev = Q_EVT_CAST(ao_evt::EvtLed);

            dev::Led::stat().set(static_cast<dev::LedMode>(ev->stat_mode));
            dev::Led::run().set(static_cast<dev::LedMode>(ev->run_mode));
            return Q_RET_HANDLED;
        }
        case ao_evt::SIG_TIMEOUT:
            dev::Led::stat().poll();
            dev::Led::run().poll();
            return Q_RET_HANDLED;
        default:
            break;
    }

    return super(Q_STATE_CAST(&QP::QAsm::top));
}

} // namespace app

namespace {

QP::QEvtPtr l_queue[16U];
StackType_t l_stack[256U];

void led_ao_start()
{
    app::LedAO &ao = app::LedAO::instance();

    ao.start(static_cast<QP::QPrioSpec>(4U), l_queue, 16U, l_stack,
             static_cast<std::uint_fast16_t>(sizeof(l_stack)));

    /* 验证事件池链路：小池分配 → 投递 → 分派 → QP 自动回收 */
    ao_evt::EvtLed *ev = Q_NEW(ao_evt::EvtLed, ao_evt::SIG_LED_SET);
    if (ev != nullptr) {
        ev->stat_mode = static_cast<std::uint8_t>(dev::LedMode::Solid);
        ev->run_mode = static_cast<std::uint8_t>(dev::LedMode::Heartbeat1s);
        if (!ao.postx_(ev, QP::QF::NO_MARGIN, nullptr)) {
            QP::QF::gc(ev);
        }
    }
}

sw_app_initcall(led_ao_start);

} // namespace
