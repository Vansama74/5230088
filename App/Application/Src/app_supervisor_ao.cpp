/**
 * @file    app_supervisor_ao.cpp
 * @brief   Supervisor 实现（M3-2/M3-4）；契约见 app_supervisor_ao.h
 *
 * 10ms 节拍：时钟服务 + 拨码采样（100ms）+ 心跳（1s）；时钟恢复投重建事件。
 */

#include "app_supervisor_ao.h"

#include "ao_events.hpp"
#include "app_diag_ao.h"
#include "app_led_ao.h"
#include "app_net_ao.h"
#include "board_config.h"
#include "dev_dipswitch.h"
#include "dev_led.h"
#include "pl_log.h"
#include "pl_sys.h"
#include "pl_tick.h"
#include "pl_uart.h"

namespace app {

namespace {
constexpr std::uint32_t k_tick_ms = 10U;
constexpr std::uint32_t k_dip_ticks = 10U;  /* 10 × 10ms = 100ms */
constexpr std::uint32_t k_hb_ticks = 100U;  /* 1s */
constexpr std::uint8_t k_mode_uart_test = 3U;
constexpr std::uint32_t k_uart_resync_wait_ms = 20U;

QP::QEvtPtr l_queue[16U];
StackType_t l_stack[384U];

/* 时钟事件后的串口重同步：按新 PCLK 重算 BRR；忙等上限 20ms 后强制重建 */
void uart_resync()
{
    pl_uart_handle_t uart = pl_uart_get(PL_UART1);
    const std::uint32_t start = pl_tick_ms();

    while (pl_uart_set_baud(uart, BOARD_UART_BAUD) == ERR_BUSY) {
        if (static_cast<std::int32_t>(pl_tick_ms() - start) >=
            static_cast<std::int32_t>(k_uart_resync_wait_ms)) {
            (void)pl_uart_stop(uart);
            pl_uart_init();
            return;
        }
        pl_delay_ms(1U);
    }
}

void handle_clock_events(std::uint32_t events)
{
    const bool recovered = (events & PL_SYS_EV_HSE_RECOVERED) != 0U;

    /* 顺序不能反：先修波特率再打日志 */
    uart_resync();

    if ((events & PL_SYS_EV_CSS_TRIGGERED) != 0U) {
        pl_log(PL_LOG_ERR, "clk", "css triggered #%lu", (unsigned long)pl_sys_css_events());
    }
    if ((events & PL_SYS_EV_HSE_LOST) != 0U) {
        pl_log(PL_LOG_ERR, "clk", "hse lost, adopt %lu Hz", (unsigned long)pl_sys_clk_hz());
    }
    if (recovered) {
        pl_log(PL_LOG_INFO, "clk", "hse recovered, sysclk %lu Hz",
               (unsigned long)pl_sys_clk_hz());
    }

    if (recovered) {
        /* ETHPLL 在 HSE 失效期间失锁：只投事件，重建在 NetAO 内执行 */
        auto *ev = Q_NEW(QP::QEvt, ao_evt::SIG_NET_REBUILD);
        if (ev != nullptr) {
            if (!NetAO::instance().postx_(ev, QP::QF::NO_MARGIN, nullptr)) {
                QP::QF::gc(ev);
            }
        }
    }
}

void publish_led_modes(std::uint8_t mode)
{
    auto *ev = Q_NEW(ao_evt::EvtLed, ao_evt::SIG_LED_SET);
    if (ev == nullptr) {
        return;
    }

    ev->stat_mode = static_cast<std::uint8_t>((mode == k_mode_uart_test) ? dev::LedMode::Blink500ms
                                                                        : dev::LedMode::Solid);
    ev->run_mode = static_cast<std::uint8_t>(dev::LedMode::Heartbeat1s);
    if (!LedAO::instance().postx_(ev, QP::QF::NO_MARGIN, nullptr)) {
        QP::QF::gc(ev);
    }
}

void publish_heartbeat()
{
    auto *hb = Q_NEW(ao_evt::EvtHeartbeat, ao_evt::SIG_HEARTBEAT);
    if (hb == nullptr) {
        return;
    }

    hb->src = static_cast<std::uint8_t>(ao_evt::AoId::Supervisor);
    if (!DiagAO::instance().postx_(hb, QP::QF::NO_MARGIN, nullptr)) {
        QP::QF::gc(hb);
    }
}

} // namespace

Supervisor::Supervisor()
    : QP::QActive(Q_STATE_CAST(&Supervisor::initial)), tick_(this, ao_evt::SIG_TIMEOUT, 0U)
{
}

Supervisor &Supervisor::instance()
{
    static Supervisor s_instance;

    return s_instance;
}

void Supervisor::start_ao()
{
    instance().start(static_cast<QP::QPrioSpec>(3U), l_queue, 16U, l_stack,
                     static_cast<std::uint_fast16_t>(sizeof(l_stack)));
}

Q_STATE_DEF(Supervisor, initial)
{
    (void)e;

    mode_ = 0xFFU;
    dip_ticks_ = 0U;
    hb_ticks_ = 0U;
    tick_.armX(k_tick_ms, k_tick_ms);

    return tran(Q_STATE_CAST(&Supervisor::running));
}

Q_STATE_DEF(Supervisor, running)
{
    switch (e->sig) {
        case Q_ENTRY_SIG:
            return Q_RET_HANDLED;
        case Q_EXIT_SIG:
            return Q_RET_HANDLED;
        case ao_evt::SIG_TIMEOUT: {
            std::uint32_t events = 0U;

            /* 时钟服务：ISR 只检测，自适应/重试/恢复在此执行 */
            pl_sys_clk_service();
            events = pl_sys_clk_events_take();
            if (events != 0U) {
                handle_clock_events(events);
            }

            /* 拨码采样（100ms） */
            if (++dip_ticks_ >= k_dip_ticks) {
                dip_ticks_ = 0U;
                const std::uint8_t mode = dev::DipSwitch::instance().mode();
                if (mode != mode_) {
                    mode_ = mode;
                    publish_led_modes(mode);
                }
            }

            /* 心跳（1s） */
            if (++hb_ticks_ >= k_hb_ticks) {
                hb_ticks_ = 0U;
                publish_heartbeat();
            }
            return Q_RET_HANDLED;
        }
        default:
            break;
    }

    return super(Q_STATE_CAST(&QP::QAsm::top));
}

} // namespace app
