/**
 * @file    dev_uart_port.hpp
 * @brief   3 业务串口通道（USART3/7/8，docs/②架构契约/①架构与总规划.md §4.9）
 *
 * 契约：① 波特率来自 PARAM baud[3]（默认 9600）；② 底层复用 hal::Usart<N>
 * （RX 走既有中断+环，无 DMA）；③ set_rx_notify 回调在 ISR 内执行，只投事件。
 */

#pragma once

#include <cstdint>

#include "err_code.h"

namespace dev
{

/** @brief 业务串口通道（port 0..2 = USART3/7/8）。 */
class UartPort final
{
  public:
    static UartPort &instance();

    /** @brief hw_dev：读 PARAM baud[3] 配置 hal::Usart<3/7/8>。 */
    void init();

    /** @brief 写（非阻塞语义由 hal::Usart 保证）。 */
    err_t write(std::uint8_t port, const void *buf, std::uint32_t len);

    /** @brief 读（读入字节数经 out_len 返回）。 */
    err_t read(std::uint8_t port, void *buf, std::uint32_t len, std::uint32_t &out_len);

    /** @brief 注册 RX 通知（ISR：只投事件）。 */
    err_t set_rx_notify(std::uint8_t port, void (*cb)(void *ctx), void *ctx);

  private:
    UartPort() = default;

    bool inited_ = false;
};

} // namespace dev
