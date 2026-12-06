/**
 * @file    hal_usart.hpp
 * @brief   串口对象：hal::Usart<N> 模板（N = 1/3/7/8），每实例私有收发环与状态
 *
 * 契约（改错静默致现场故障）：① 发送非阻塞、整段入环或拒绝，不部分入队；② 回调在 ISR 上下文只允许写 GPIO/投事件，本层不调用日志；
 * ③ USART7 必须 remap、USART8 半双工必须先注册 dir_cb；④ 自适应波特率非阻塞 begin/poll/abort（EXTI 边沿测量），
 * AO RTC 内只轮询（旧阻塞版仅非 AO 调用方使用）。
 * M13 ① 类壳收归：状态收归 UsartBase 实例成员；ISR 锁存豁免清单与契约详见 hal_usart.cpp 文件头
 * 与 docs/②架构契约/②接口契约.md §1.5。
 */

#pragma once

#include <cstdint>

#include "board_config.h"
#include "board_pins.h"
#include "err_code.h"

/* 芯片寄存器类型不进公开头（M9-c 去芯片化）：reg 以不透明指针持有 */

namespace hal
{

/** @brief 校验方式。 */
enum class Parity : std::uint8_t
{
    None = 0,
    Even,
    Odd
};

/** @brief 数据位宽。 */
enum class DataBits : std::uint8_t
{
    Bits8 = 8
};

/** @brief 停止位数。 */
enum class StopBits : std::uint8_t
{
    One = 1,
    Two = 2
};

/** @brief 单路串口配置。 */
struct UsartCfg
{
    std::uint32_t baud;
    DataBits data_bits; /**< 当前唯一取值 Bits8 */
    Parity parity;
    StopBits stop_bits;
    bool remap;       /**< 跨实例约束见契约⑧：USART7 必须 true，其余 false */
    bool half_duplex; /**< 跨实例约束见契约⑧：仅 USART8 true */
};

using DirFn = void (*)(bool tx);      /**< ISR 上下文，只写 GPIO */
using RxNotify = void (*)(void *ctx); /**< ISR 上下文，只投事件 */

/** @brief 串口基类：四路实例共用的全部状态与行为。 */
class UsartBase
{
  public:
    constexpr UsartBase(void *reg, std::uint8_t id, std::uint8_t bus, std::uint16_t irq, std::uint8_t tx_port,
                        std::uint8_t tx_pin, std::uint8_t rx_port, std::uint8_t rx_pin, bool needs_remap)
        : reg_(reg), id_(id), bus_(bus), irq_(irq), tx_port_(tx_port), tx_pin_(tx_pin), rx_port_(rx_port),
          rx_pin_(rx_pin), needs_remap_(needs_remap)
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
    err_t read(void *buf, std::uint32_t len, std::uint32_t &out_len); /* 读入字节数经 out_len 返回 */
    std::uint32_t rx_available() const;
    err_t rx_flush();
    std::uint32_t overruns() const;
    err_t set_baud(std::uint32_t baud);
    std::uint32_t baud() const;
    err_t autobaud(std::uint32_t &baud_out, std::uint32_t timeout_ms);

    /** @brief 非阻塞自适应波特率：启动 EXTI 边沿测量（仅 USART1）。 */
    err_t autobaud_begin(std::uint32_t timeout_ms);

    /** @brief 非阻塞自适应波特率：轮询结果；ERR_BUSY=测量中。 */
    err_t autobaud_poll(std::uint32_t &baud_out);

    /** @brief 取消测量并恢复 RXNE 中断。 */
    void autobaud_abort();

    err_t stop();

    /** @brief 中断入口（由 C 链接 ISR 转发）。 */
    void isr();

    /** @brief EXTI10 自适应波特率测量中断入口（C 链接 ISR 转发，仅 Usart<1>）。 */
    void autobaud_isr();

    std::uint8_t id() const
    {
        return id_;
    }

  private:
    std::uint16_t tx_count() const;
    std::uint16_t rx_count() const;
    void clk_enable();
    void apply_remap();

    void *reg_;
    std::uint8_t id_;
    std::uint8_t bus_; /**< 0=APB1，1=APB2 */
    std::uint16_t irq_;
    std::uint8_t tx_port_;
    std::uint8_t tx_pin_;
    std::uint8_t rx_port_;
    std::uint8_t rx_pin_;
    bool needs_remap_;
    std::uint32_t baud_{0U};
    std::uint32_t brr_pclk_{0U};
    DataBits data_bits_{DataBits::Bits8};
    StopBits stop_bits_{StopBits::One};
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

    /* 非阻塞自适应波特率（仅 USART1；EXTI10 ISR 写成员见文件头豁免清单） */
    static constexpr std::uint32_t k_ab_max_iv = 64U; /**< 最大采样边沿数（64 边沿 ≈ 完整 0x55 串） */
    volatile bool ab_active_{false};                  /**< 测量进行中 */
    volatile bool ab_first_{true};                    /**< 首边沿只记时不计间隔 */
    volatile std::uint32_t ab_count_{0U};             /**< 已采间隔数（ISR 写） */
    volatile std::uint32_t ab_last_cy_{0U};           /**< 上一跳变 mcycle（ISR 写） */
    volatile std::uint32_t ab_iv_[k_ab_max_iv]{};     /**< 边沿间隔表（ISR 写） */
    std::uint32_t ab_start_cy_{0U};                   /**< 测量起点 mcycle（begin 写） */
    std::uint32_t ab_timeout_cy_{0U};                 /**< 超时窗口（begin 写） */
    std::uint32_t ab_pclk_{0U};                       /**< 测量期 HCLK（begin 写） */
};

namespace detail
{

/* 外设基址/总线/中断号映射实现移入 hal_usart.cpp（芯片访问收敛，M9-c）；
   公开头只保留前向声明。 */
void *usart_reg(std::uint8_t n);
constexpr std::uint8_t usart_bus(std::uint8_t n)
{
    return (n == 1U) ? 1U : 0U;
}

std::uint16_t usart_irq(std::uint8_t n);

} // namespace detail

/**
 * @brief 编译期串口实例：N ∈ {1,3,7,8}；单例、静态存储、零运行时构造副作用。
 */
template <std::uint8_t N> class Usart final : public UsartBase
{
    static_assert((N == 1U) || (N == 3U) || (N == 7U) || (N == 8U), "invalid Usart instance");

  public:
    static Usart &instance()
    {
        static Usart s_instance;
        return s_instance;
    }

  private:
    constexpr Usart()
        : UsartBase(
              detail::usart_reg(N), N, detail::usart_bus(N), detail::usart_irq(N),
              (N == 1U) ? static_cast<std::uint8_t>(BOARD_USART1_TX_PORT)
                        : ((N == 3U) ? static_cast<std::uint8_t>(BOARD_USART3_TX_PORT)
                                     : ((N == 7U) ? static_cast<std::uint8_t>(BOARD_USART7_TX_PORT)
                                                  : static_cast<std::uint8_t>(BOARD_USART8_TX_PORT))),
              (N == 1U) ? BOARD_USART1_TX_PIN
                        : ((N == 3U) ? BOARD_USART3_TX_PIN : ((N == 7U) ? BOARD_USART7_TX_PIN : BOARD_USART8_TX_PIN)),
              (N == 1U) ? static_cast<std::uint8_t>(BOARD_USART1_RX_PORT)
                        : ((N == 3U) ? static_cast<std::uint8_t>(BOARD_USART3_RX_PORT)
                                     : ((N == 7U) ? static_cast<std::uint8_t>(BOARD_USART7_RX_PORT)
                                                  : static_cast<std::uint8_t>(BOARD_USART8_RX_PORT))),
              (N == 1U) ? BOARD_USART1_RX_PIN
                        : ((N == 3U) ? BOARD_USART3_RX_PIN : ((N == 7U) ? BOARD_USART7_RX_PIN : BOARD_USART8_RX_PIN)),
              (N == 7U))
    {
    }
};

} // namespace hal
