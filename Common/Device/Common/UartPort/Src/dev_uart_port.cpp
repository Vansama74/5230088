/**
 * @file    dev_uart_port.cpp
 * @brief   dev::UartPort 实现：3 业务通道复用 hal::Usart；契约见 dev_uart_port.hpp
 *
 * M9-b：docs/②架构契约/②接口契约.md §3.8 逻辑串口纸面契约类化。
 * 事件路由（#6）：SIG_UART_RX 复用（EvtUartRx 载荷，uart_id 0..2）；测试件删除后
 * 由各通道消费方订阅，当前无业务消费方则 Diag 计数丢弃。
 */

#include "dev_uart_port.hpp"

#include "dev_param.hpp"
#include "hal_usart.hpp"
#include "initcall.h"

namespace dev
{

UartPort &UartPort::instance()
{
    static UartPort inst;
    return inst;
}

void UartPort::init()
{
    dev_param_t p = {};
    std::uint32_t baud[3] = {9600U, 9600U, 9600U};

    if (dev::Param::instance().load(p) == ERR_OK)
    {
        baud[0] = p.baud[0];
        baud[1] = p.baud[1];
        baud[2] = p.baud[2];
    }

    const hal::UsartCfg cfg3{baud[0], hal::DataBits::Bits8, hal::Parity::None, hal::StopBits::One, false, false};
    const hal::UsartCfg cfg7{baud[1], hal::DataBits::Bits8, hal::Parity::None, hal::StopBits::One, true, false};
    const hal::UsartCfg cfg8{baud[2], hal::DataBits::Bits8, hal::Parity::None, hal::StopBits::One, false, true};

    (void)hal::Usart<3U>::instance().setup(cfg3);
    (void)hal::Usart<7U>::instance().setup(cfg7);
    (void)hal::Usart<8U>::instance().setup(cfg8);

    inited_ = true;
}

err_t UartPort::write(std::uint8_t port, const void *buf, std::uint32_t len)
{
    if (!inited_ || (port > 2U))
    {
        return ERR_PARAM;
    }

    switch (port)
    {
    case 0U:
        return hal::Usart<3U>::instance().write(buf, len);
    case 1U:
        return hal::Usart<7U>::instance().write(buf, len);
    default:
        return hal::Usart<8U>::instance().write(buf, len);
    }
}

err_t UartPort::read(std::uint8_t port, void *buf, std::uint32_t len, std::uint32_t &out_len)
{
    if (!inited_ || (port > 2U))
    {
        return ERR_PARAM;
    }

    switch (port)
    {
    case 0U:
        return hal::Usart<3U>::instance().read(buf, len, out_len);
    case 1U:
        return hal::Usart<7U>::instance().read(buf, len, out_len);
    default:
        return hal::Usart<8U>::instance().read(buf, len, out_len);
    }
}

err_t UartPort::set_rx_notify(std::uint8_t port, void (*cb)(void *ctx), void *ctx)
{
    if (!inited_ || (port > 2U))
    {
        return ERR_PARAM;
    }

    switch (port)
    {
    case 0U:
        return hal::Usart<3U>::instance().set_rx_notify(cb, ctx);
    case 1U:
        return hal::Usart<7U>::instance().set_rx_notify(cb, ctx);
    default:
        return hal::Usart<8U>::instance().set_rx_notify(cb, ctx);
    }
}

} // namespace dev

static void dev_uart_port_initcall(void)
{
    dev::UartPort::instance().init();
}

hw_dev_initcall(dev_uart_port_initcall);
