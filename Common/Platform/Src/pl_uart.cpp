/**
 * @file    pl_uart.cpp
 * @brief   C 兼容垫片：转发到 hal::Usart<N>；迁移完成后删除
 *
 * 句柄 = hal::UsartBase*（Usart<N> 的基类子对象），调用方无需感知。
 * 新代码一律使用 hal::Usart<N>::instance()（docs/②架构契约/②接口契约.md（附录卷 II） §3.1）。
 */

#include "pl_uart.h"

#include "hal_usart.hpp"

namespace {

hal::UsartBase *to_base(pl_uart_handle_t h)
{
    return static_cast<hal::UsartBase *>(h);
}

hal::UsartCfg to_cfg(const pl_uart_cfg_t &c)
{
    hal::UsartCfg r{};

    r.baud = c.baud;
    r.data_bits = c.data_bits;
    r.parity = static_cast<hal::Parity>(static_cast<std::uint8_t>(c.parity));
    r.stop_bits = c.stop_bits;
    r.remap = c.remap;
    r.half_duplex = c.half_duplex;

    return r;
}

} // namespace

pl_uart_handle_t pl_uart_get(pl_uart_id_t id)
{
    switch (id) {
        case PL_UART1:
            return static_cast<pl_uart_handle_t>(&hal::Usart<1>::instance());
        case PL_UART3:
            return static_cast<pl_uart_handle_t>(&hal::Usart<3>::instance());
        case PL_UART7:
            return static_cast<pl_uart_handle_t>(&hal::Usart<7>::instance());
        case PL_UART8:
            return static_cast<pl_uart_handle_t>(&hal::Usart<8>::instance());
        default:
            return nullptr;
    }
}

void pl_uart_init(void)
{
    /* 初始化已由 hal_usart.cpp 的 hw_pl initcall 注册；本函数供日志层显式调用 */
    hal::Usart<1>::instance().init();
}

err_t pl_uart_setup(pl_uart_id_t id, const pl_uart_cfg_t *cfg)
{
    if (cfg == nullptr) {
        return ERR_PARAM;
    }
    pl_uart_handle_t h = pl_uart_get(id);
    if (h == nullptr) {
        return ERR_UNSUPPORTED;
    }

    return to_base(h)->setup(to_cfg(*cfg));
}

err_t pl_uart_set_dir_cb(pl_uart_handle_t h, pl_uart_dir_fn_t cb)
{
    hal::UsartBase *u = to_base(h);

    return (u == nullptr) ? ERR_PARAM : u->set_dir_cb(cb);
}

err_t pl_uart_set_rx_notify(pl_uart_handle_t h, pl_uart_rx_notify_t cb, void *ctx)
{
    hal::UsartBase *u = to_base(h);

    return (u == nullptr) ? ERR_PARAM : u->set_rx_notify(cb, ctx);
}

err_t pl_uart_write(pl_uart_handle_t h, const void *buf, uint32_t len)
{
    hal::UsartBase *u = to_base(h);

    return (u == nullptr) ? ERR_PARAM : u->write(buf, len);
}

err_t pl_uart_write_wait(pl_uart_handle_t h, const void *buf, uint32_t len, uint32_t timeout_ms)
{
    hal::UsartBase *u = to_base(h);

    return (u == nullptr) ? ERR_PARAM : u->write_wait(buf, len, timeout_ms);
}

uint32_t pl_uart_tx_free(pl_uart_handle_t h)
{
    hal::UsartBase *u = to_base(h);

    return (u == nullptr) ? 0U : u->tx_free();
}

err_t pl_uart_flush(pl_uart_handle_t h, uint32_t timeout_ms)
{
    hal::UsartBase *u = to_base(h);

    return (u == nullptr) ? ERR_PARAM : u->flush(timeout_ms);
}

int32_t pl_uart_read(pl_uart_handle_t h, void *buf, uint32_t len)
{
    hal::UsartBase *u = to_base(h);

    if (u == nullptr) {
        return ERR_PARAM;
    }

    return u->read(buf, len);
}

uint32_t pl_uart_rx_available(pl_uart_handle_t h)
{
    hal::UsartBase *u = to_base(h);

    return (u == nullptr) ? 0U : u->rx_available();
}

err_t pl_uart_rx_flush(pl_uart_handle_t h)
{
    hal::UsartBase *u = to_base(h);

    return (u == nullptr) ? ERR_PARAM : u->rx_flush();
}

uint32_t pl_uart_overruns(pl_uart_handle_t h)
{
    hal::UsartBase *u = to_base(h);

    return (u == nullptr) ? 0U : u->overruns();
}

err_t pl_uart_set_baud(pl_uart_handle_t h, uint32_t baud)
{
    hal::UsartBase *u = to_base(h);

    return (u == nullptr) ? ERR_PARAM : u->set_baud(baud);
}

uint32_t pl_uart_get_baud(pl_uart_handle_t h)
{
    hal::UsartBase *u = to_base(h);

    return (u == nullptr) ? 0U : u->baud();
}

err_t pl_uart_autobaud(pl_uart_handle_t h, uint32_t *baud_out, uint32_t timeout_ms)
{
    hal::UsartBase *u = to_base(h);

    return (u == nullptr) ? ERR_PARAM : u->autobaud(baud_out, timeout_ms);
}

err_t pl_uart_autobaud_begin(pl_uart_handle_t h, uint32_t timeout_ms)
{
    hal::UsartBase *u = to_base(h);

    return (u == nullptr) ? ERR_PARAM : u->autobaud_begin(timeout_ms);
}

err_t pl_uart_autobaud_poll(pl_uart_handle_t h, uint32_t *baud_out)
{
    hal::UsartBase *u = to_base(h);

    return (u == nullptr) ? ERR_PARAM : u->autobaud_poll(baud_out);
}

void pl_uart_autobaud_abort(pl_uart_handle_t h)
{
    hal::UsartBase *u = to_base(h);

    if (u != nullptr) {
        u->autobaud_abort();
    }
}

err_t pl_uart_stop(pl_uart_handle_t h)
{
    hal::UsartBase *u = to_base(h);

    return (u == nullptr) ? ERR_PARAM : u->stop();
}
