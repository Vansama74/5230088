/**
 * @file    hal_usart.hpp
 * @brief   串口对象：hal::Usart<N> 模板（N = 1/3/7/8），每实例私有收发环与状态
 *
 * 契约（改错静默致现场故障）：① 发送非阻塞、整段入环或拒绝，不部分入队；
 * ② 回调在 ISR 上下文，只允许写 GPIO/投事件；③ 本层不调用日志；
 * ④ USART7 必须 remap、USART8 半双工必须先注册 dir_cb；
 * ⑤ 自适应波特率提供非阻塞 begin/poll/abort（EXTI 边沿测量），AO RTC 内只轮询；
 *    旧阻塞版 autobaud 仅保留给非 AO 调用方。
 * 详见 docs/②架构契约/②接口契约.md（附录卷 II） §3.1、docs/②架构契约/②接口契约.md §4.1
 */

#pragma once

#include <cstdint>

#include "board_config.h"
#include "board_pins.h"
#include "ch32v4x7.h"
#include "err_code.h"

namespace hal {

/** @brief 校验方式。 */
enum class Parity : std::uint8_t { None = 0, Even, Odd };

/** @brief 单路串口配置。 */
struct UsartCfg {
    std::uint32_t baud;
    std::uint8_t data_bits;   /**< 固定 8 */
    Parity parity;
    std::uint8_t stop_bits;   /**< 1 或 2 */
    bool remap;               /**< USART7 必须 true，其余 false */
    bool half_duplex;         /**< 仅 USART8 true */
};

using DirFn = void (*)(bool tx);        /**< ISR 上下文，只写 GPIO */
using RxNotify = void (*)(void *ctx);   /**< ISR 上下文，只投事件 */

/** @brief 串口基类：四路实例共用的全部状态与行为。 */
class UsartBase {
public:
    constexpr UsartBase(USART_TypeDef *reg, std::uint8_t id, std::uint8_t bus,
                        std::uint16_t irq, std::uint8_t tx_port, std::uint8_t tx_pin,
                        std::uint8_t rx_port, std::uint8_t rx_pin, bool needs_remap)
        : reg_(reg), id_(id), bus_(bus), irq_(irq), tx_port_(tx_port), tx_pin_(tx_pin),
          rx_port_(rx_port), rx_pin_(rx_pin), needs_remap_(needs_remap)
    {
    }

    /** @brief 按 Config 默认参数初始化（仅 USART1：115200 8N1）；幂等。 */
    void init();

    /** @brief 重配本实例；参数/状态校验见契约。 */
    err_t setup(const UsartCfg &cfg);

    err_t set_dir_cb(DirFn cb);
    err_t set_rx_notify(RxNotify cb, void *ctx);
    err_t write(const void *buf, std::uint32_t len);
    err_t write_wait(const void *buf, std::uint32_t len, std::uint32_t timeout_ms);
    std::uint32_t tx_free() const;
    err_t flush(std::uint32_t timeout_ms);
    std::int32_t read(void *buf, std::uint32_t len);
    std::uint32_t rx_available() const;
    err_t rx_flush();
    std::uint32_t overruns() const;
    err_t set_baud(std::uint32_t baud);
    std::uint32_t baud() const;
    err_t autobaud(std::uint32_t *baud_out, std::uint32_t timeout_ms);

    /** @brief 非阻塞自适应波特率：启动 EXTI 边沿测量（仅 USART1）。 */
    err_t autobaud_begin(std::uint32_t timeout_ms);

    /** @brief 非阻塞自适应波特率：轮询结果；ERR_BUSY=测量中。 */
    err_t autobaud_poll(std::uint32_t *baud_out);

    /** @brief 取消测量并恢复 RXNE 中断。 */
    void autobaud_abort();

    err_t stop();

    /** @brief 中断入口（由 C 链接 ISR 转发）。 */
    void isr();

    std::uint8_t id() const { return id_; }

private:
    std::uint16_t tx_count() const;
    std::uint16_t rx_count() const;
    void clk_enable();
    void apply_remap();

    USART_TypeDef *reg_;
    std::uint8_t id_;
    std::uint8_t bus_;          /**< 0=APB1，1=APB2 */
    std::uint16_t irq_;
    std::uint8_t tx_port_;
    std::uint8_t tx_pin_;
    std::uint8_t rx_port_;
    std::uint8_t rx_pin_;
    bool needs_remap_;
    std::uint32_t baud_{0U};
    std::uint32_t brr_pclk_{0U};
    std::uint8_t data_bits_{8U};
    std::uint8_t stop_bits_{1U};
    Parity parity_{Parity::None};
    bool half_duplex_{false};
    volatile std::uint16_t tx_head_{0U};
    volatile std::uint16_t tx_tail_{0U};
    volatile std::uint16_t rx_head_{0U};
    volatile std::uint16_t rx_tail_{0U};
    volatile bool tx_active_{false};
    volatile std::uint32_t overrun_{0U};
    DirFn dir_cb_{nullptr};
    RxNotify rx_notify_{nullptr};
    void *rx_ctx_{nullptr};
    bool initialized_{false};
    std::uint8_t tx_buf_[BOARD_UART_TX_RING]{};
    std::uint8_t rx_buf_[BOARD_UART_RX_RING]{};
};

namespace detail {

/* 外设基址宏含指针转换（非常量表达式），不能用 constexpr（clangd
   -Winvalid-constexpr）；运行期调用开销可忽略。 */
inline USART_TypeDef *usart_reg(std::uint8_t n)
{
    return (n == 1U) ? USART1 : ((n == 3U) ? USART3 : ((n == 7U) ? USART7 : USART8));
}

constexpr std::uint8_t usart_bus(std::uint8_t n)
{
    return (n == 1U) ? 1U : 0U;
}

constexpr std::uint16_t usart_irq(std::uint8_t n)
{
    return (n == 1U) ? static_cast<std::uint16_t>(USART1_IRQn)
                     : ((n == 3U) ? static_cast<std::uint16_t>(USART3_IRQn)
                                  : ((n == 7U) ? static_cast<std::uint16_t>(USART7_IRQn)
                                               : static_cast<std::uint16_t>(USART8_IRQn)));
}

} // namespace detail

/**
 * @brief 编译期串口实例：N ∈ {1,3,7,8}；单例、静态存储、零运行时构造副作用。
 */
template <std::uint8_t N>
class Usart final : public UsartBase {
    static_assert((N == 1U) || (N == 3U) || (N == 7U) || (N == 8U), "invalid Usart instance");

public:
    static Usart &instance()
    {
        static Usart s_instance;
        return s_instance;
    }

private:
    constexpr Usart()
        : UsartBase(detail::usart_reg(N), N, detail::usart_bus(N), detail::usart_irq(N),
                    (N == 1U) ? static_cast<std::uint8_t>(BOARD_USART1_TX_PORT)
                              : ((N == 3U) ? static_cast<std::uint8_t>(BOARD_USART3_TX_PORT)
                                           : ((N == 7U) ? static_cast<std::uint8_t>(BOARD_USART7_TX_PORT)
                                                        : static_cast<std::uint8_t>(BOARD_USART8_TX_PORT))),
                    (N == 1U) ? BOARD_USART1_TX_PIN
                              : ((N == 3U) ? BOARD_USART3_TX_PIN
                                           : ((N == 7U) ? BOARD_USART7_TX_PIN : BOARD_USART8_TX_PIN)),
                    (N == 1U) ? static_cast<std::uint8_t>(BOARD_USART1_RX_PORT)
                              : ((N == 3U) ? static_cast<std::uint8_t>(BOARD_USART3_RX_PORT)
                                           : ((N == 7U) ? static_cast<std::uint8_t>(BOARD_USART7_RX_PORT)
                                                        : static_cast<std::uint8_t>(BOARD_USART8_RX_PORT))),
                    (N == 1U) ? BOARD_USART1_RX_PIN
                              : ((N == 3U) ? BOARD_USART3_RX_PIN
                                           : ((N == 7U) ? BOARD_USART7_RX_PIN : BOARD_USART8_RX_PIN)),
                    (N == 7U))
    {
    }
};

} // namespace hal
