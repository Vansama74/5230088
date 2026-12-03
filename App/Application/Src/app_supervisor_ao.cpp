/**
 * @file    app_supervisor_ao.cpp
 * @brief   Supervisor 实现（M3-2/M3-4）；契约见 app_supervisor_ao.h
 *
 * 10ms 节拍：时钟服务 + 拨码采样（100ms）+ 心跳（1s）；拨码变化统一路由
 * 到 LedAO（SIG_LED_SET）与 TestAO（SIG_MODE_SET + SIG_TEST_START/STOP）；
 * 链路/健康故障由 NetAO 事件驱动 LED；时钟恢复经 SIG_REBUILD_DUE 转
 * SIG_NET_REBUILD，不在 Supervisor 内直接重建。
 */

#include "app_supervisor_ao.h"

#include "ao_events.hpp"
#include "app_diag_ao.h"
#include "app_led_ao.h"
#include "app_net_ao.h"
#include "app_test_ao.h"
#include "board_config.h"
#include "dev_dipswitch.h"
#include "dev_led.h"
#include "pl_log.h"
#include "pl_net.h"
#include "pl_sys.h"
#include "pl_tick.h"
#include "pl_uart.h"

namespace app {

/* 编译期模式覆盖：0xFF=读拨码（默认）；0..15=强制该模式，仅用于上板测试。 */
#ifndef APP_SUP_MODE_OVERRIDE
#define APP_SUP_MODE_OVERRIDE (0xFFU)
#endif

/* 时钟事件自检：1=启动 3s 后注入一次 HSE_RECOVERED，验证非阻塞重同步与重建。 */
#ifndef APP_SUP_CLK_TEST
#define APP_SUP_CLK_TEST (0U)
#endif

namespace {
constexpr std::uint32_t k_tick_ms = 10U;
constexpr std::uint32_t k_dip_ticks = 10U;  /* 10 × 10ms = 100ms */
constexpr std::uint32_t k_hb_ticks = 100U;  /* 1s */
constexpr std::uint8_t k_mode_uart_test = 3U;
constexpr std::uint32_t k_uart_resync_wait_ms = 20U;

QP::QEvtPtr l_queue[16U];

#if (APP_SUP_CLK_TEST != 0U)
std::uint32_t s_clk_test_start_ms = 0U;
bool s_clk_test_done = false;
#endif

std::uint8_t read_dip_mode()
{
#if (APP_SUP_MODE_OVERRIDE) <= (0xFU)
    return static_cast<std::uint8_t>(APP_SUP_MODE_OVERRIDE);
#else
    return dev::DipSwitch::instance().mode();
#endif
}

void publish_heartbeat()
{
    auto *hb = ao::new_evt<ao_evt::EvtHeartbeat>(ao_evt::SIG_HEARTBEAT);
    if (hb == nullptr) {
        return;
    }

    hb->src = static_cast<std::uint8_t>(ao_evt::AoId::Supervisor);
    hb->stack_free_words = 0U; /* QK 单栈：水位由 Diag 统一观测 */
    (void)ao::post(ao_evt::AoId::Supervisor, ao_evt::AoId::Diag, DiagAO::instance(), hb);
}

/** @brief 按当前 mode/链路/故障刷新两灯；Supervisor 是 LED 的唯一决策者。 */
void publish_led(std::uint8_t mode, bool link_up, bool fault)
{
    auto *ev = ao::new_evt<ao_evt::EvtLed>(ao_evt::SIG_LED_SET);
    if (ev == nullptr) {
        return;
    }

    dev::LedMode stat = dev::LedMode::Solid;

    if (!link_up) {
        stat = dev::LedMode::Blink2s;
    }
    else if (fault || (mode == k_mode_uart_test)) {
        stat = dev::LedMode::Blink500ms;
    }

    ev->stat_mode = static_cast<std::uint8_t>(stat);
    ev->run_mode = static_cast<std::uint8_t>(dev::LedMode::Heartbeat1s);
    (void)ao::post(ao_evt::AoId::Supervisor, ao_evt::AoId::Led, LedAO::instance(), ev);
}

void publish_mode_to_test(std::uint8_t mode)
{
    auto *ev = ao::new_evt<ao_evt::EvtMode>(ao_evt::SIG_MODE_SET);
    if (ev == nullptr) {
        return;
    }

    ev->mode = mode;
    (void)ao::post(ao_evt::AoId::Supervisor, ao_evt::AoId::Test, TestAO::instance(), ev);
}

void publish_test_route(std::uint8_t mode)
{
    if (mode <= 6U) {
        auto *ev = ao::new_evt<ao_evt::EvtTest>(ao_evt::SIG_TEST_START);
        if (ev == nullptr) {
            return;
        }

        ev->mode = mode;
        ev->uart_id = 0U;
        ev->baud = 0U;
        if (mode == 0U) {
            ev->kind = static_cast<std::uint8_t>(ao_evt::TestKind::NetTcp);
        }
        else if (mode == 1U) {
            ev->kind = static_cast<std::uint8_t>(ao_evt::TestKind::NetUdp);
        }
        else {
            ev->kind = static_cast<std::uint8_t>(ao_evt::TestKind::Uart);
        }
        (void)ao::post(ao_evt::AoId::Supervisor, ao_evt::AoId::Test, TestAO::instance(), ev);
    }
    else {
        auto *ev = ao::new_evt<QP::QEvt>(ao_evt::SIG_TEST_STOP);
        if (ev != nullptr) {
            (void)ao::post(ao_evt::AoId::Supervisor, ao_evt::AoId::Test, TestAO::instance(), ev);
        }
    }
}

void route_mode(std::uint8_t mode, bool link_up, bool fault)
{
    publish_led(mode, link_up, fault);
    publish_mode_to_test(mode);
    publish_test_route(mode);
}

} // namespace

Supervisor::Supervisor()
    : AoBase(Q_STATE_CAST(&Supervisor::initial), ao_evt::AoId::Supervisor),
      tick_(this, ao_evt::SIG_TIMEOUT, 0U)
{
}

Supervisor &Supervisor::instance()
{
    static Supervisor s_instance;

    return s_instance;
}

void Supervisor::start_ao()
{
    /* QK：单栈内核，栈参数必须为空 */
    instance().start(static_cast<QP::QPrioSpec>(3U), l_queue, 16U, nullptr, 0U);
    ao::stats::set_queue_len(ao_evt::AoId::Supervisor, 16U);
}

void Supervisor::uart_resync_step()
{
    if (!uart_resync_active_) {
        return;
    }

    pl_uart_handle_t uart = pl_uart_get(PL_UART1);
    const err_t err = pl_uart_set_baud(uart, BOARD_UART_BAUD);
    const bool timeout = (static_cast<std::int32_t>(pl_tick_ms() - uart_resync_deadline_ms_) >= 0);

    if ((err == ERR_OK) || (err != ERR_BUSY) || timeout) {
        if (err != ERR_OK) {
            (void)pl_uart_stop(uart);
            pl_uart_init();
        }
        uart_resync_active_ = false;
        process_clock_events();
    }
}

void Supervisor::process_clock_events()
{
    const std::uint32_t events = pending_clk_events_;
    const bool recovered = (events & PL_SYS_EV_HSE_RECOVERED) != 0U;

    pending_clk_events_ = 0U;

    if ((events & PL_SYS_EV_CSS_TRIGGERED) != 0U) {
        pl_log(PL_LOG_ERR, "clk", "css triggered #%lu", (unsigned long)pl_sys_css_events());
    }
    if ((events & PL_SYS_EV_HSE_LOST) != 0U) {
        pl_log(PL_LOG_ERR, "clk", "hse lost, adopt %lu Hz", (unsigned long)pl_sys_clk_hz());
    }
    if (recovered) {
        pl_log(PL_LOG_INFO, "clk", "hse recovered, sysclk %lu Hz",
               (unsigned long)pl_sys_clk_hz());
        auto *ev = ao::new_evt<QP::QEvt>(ao_evt::SIG_REBUILD_DUE);
        if (ev != nullptr) {
            (void)ao::post(ao_evt::AoId::Supervisor, ao_evt::AoId::Supervisor, *this, ev);
        }
    }
}

Q_STATE_DEF(Supervisor, initial)
{
    (void)e;

    mode_ = 0xFFU;
    dip_ticks_ = 0U;
    hb_ticks_ = 0U;
    link_up_ = pl_net_link_up();
    fault_ = false;
#if (APP_SUP_CLK_TEST != 0U)
    s_clk_test_start_ms = pl_tick_ms();
    s_clk_test_done = false;
#endif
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

            /* 时钟服务：ISR 只检测；串口重同步非阻塞推进，超时才强制重建 */
            pl_sys_clk_service();
            events = pl_sys_clk_events_take();
            if (events != 0U) {
                pending_clk_events_ |= events;
                if (!uart_resync_active_) {
                    uart_resync_active_ = true;
                    uart_resync_deadline_ms_ = pl_tick_ms() + k_uart_resync_wait_ms;
                }
            }
#if (APP_SUP_CLK_TEST != 0U)
            if ((!s_clk_test_done) && ((pl_tick_ms() - s_clk_test_start_ms) >= 3000U)) {
                s_clk_test_done = true;
                pending_clk_events_ |= PL_SYS_EV_HSE_RECOVERED;
                if (!uart_resync_active_) {
                    uart_resync_active_ = true;
                    uart_resync_deadline_ms_ = pl_tick_ms() + k_uart_resync_wait_ms;
                }
            }
#endif
            if (uart_resync_active_) {
                uart_resync_step();
            }

            /* 拨码采样（100ms）：变化只投 DIP_CHANGED，路由在处理器内统一做 */
            if (++dip_ticks_ >= k_dip_ticks) {
                dip_ticks_ = 0U;
                const std::uint8_t mode = read_dip_mode();
                if (mode != mode_) {
                    mode_ = mode;
                    auto *ev = ao::new_evt<ao_evt::EvtDip>(ao_evt::SIG_DIP_CHANGED);
                    if (ev != nullptr) {
                        ev->mode = mode;
                        (void)ao::post(ao_evt::AoId::Supervisor, ao_evt::AoId::Supervisor,
                                       *this, ev);
                    }
                }
            }

            /* 心跳（1s） */
            if (++hb_ticks_ >= k_hb_ticks) {
                hb_ticks_ = 0U;
                publish_heartbeat();
            }
            return Q_RET_HANDLED;
        }
        case ao_evt::SIG_DIP_CHANGED: {
            auto const *ev = Q_EVT_CAST(ao_evt::EvtDip);

            route_mode(ev->mode, link_up_, fault_);
            return Q_RET_HANDLED;
        }
        case ao_evt::SIG_LINK_UP: {
            link_up_ = true;
            fault_ = false;
            publish_led(mode_, link_up_, fault_);
            return Q_RET_HANDLED;
        }
        case ao_evt::SIG_LINK_DOWN: {
            link_up_ = false;
            publish_led(mode_, link_up_, fault_);
            return Q_RET_HANDLED;
        }
        case ao_evt::SIG_HEALTH_FAULT: {
            auto const *ev = Q_EVT_CAST(ao_evt::EvtHealth);

            fault_ = true;
            pl_log(PL_LOG_WARN, "sup", "health fault %u #%lu", (unsigned)ev->fault,
                   (unsigned long)ev->count);
            publish_led(mode_, link_up_, fault_);
            return Q_RET_HANDLED;
        }
        case ao_evt::SIG_REBUILD_DUE: {
            auto *ev = ao::new_evt<QP::QEvt>(ao_evt::SIG_NET_REBUILD);
            if (ev != nullptr) {
                (void)ao::post(ao_evt::AoId::Supervisor, ao_evt::AoId::Net, NetAO::instance(), ev);
            }
            return Q_RET_HANDLED;
        }
        default:
            break;
    }

    return super(Q_STATE_CAST(&QP::QAsm::top));
}

} // namespace app
