/**
 * @file    app_uart_test.cpp
 * @brief   串口测试 app：拨码模式选择的串口底层测试（自包含类，注册表形态）
 *
 * mode 2 = USART1 回环；mode 3 = USART1 自适应波特率；mode 4 = USART3 回环；
 * mode 5 = USART8 半双工回环（DE=PE7 由 dir_cb 驱动）；mode 6 = USART1 8E1 回环。
 * 回环帧 32 字节（长度/序号/递增数据/XOR 校验），与最近发送帧逐字节比对。
 * 串口访问经 hal::Usart<N>。注册表形态（契约册 §5.8.1）：状态为类成员、方法为
 * 类方法，静态 trampoline 面向上注册表条目；init 由常驻驱动经 sw_initcall 调用。
 * 详见 docs/②架构契约/②接口契约.md §1.5、§5.8
 */

#include "app_test_registry.hpp"

#include <cstdint>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

#include "ao_events.hpp"
#include "app_test_ao.hpp"
#include "board_config.h"
#include "board_pins.h"
#include "hal_gpio.hpp"
#include "hal_log.hpp"
#include "hal_tick.hpp"
#include "hal_usart.hpp"
#include "initcall.h"

/** @brief 是否由编译期宏强制 mode（0xFF = 用下发 mode） */
#define UT_MODE_OVERRIDDEN ((APP_UART_TEST_MODE_OVERRIDE) <= (0xFU))

namespace
{

/** @brief 测试实例编号（沿用原 pl_uart 垫片 id 0..3 口径，事件载荷 uart_id 语义不变）。 */
enum UartId : std::uint8_t
{
    k_uart1 = 0,
    k_uart3,
    k_uart7,
    k_uart8,
};

enum class UartTestKind : std::uint8_t
{
    Idle = 0,
    Loop,     /**< 回环测试（USART1/3/8） */
    Autobaud, /**< USART1 自适应波特率 */
};

class UartTestApp final
{
  public:
    static UartTestApp &instance()
    {
        static UartTestApp s_app;

        return s_app;
    }

    /* 注册表条目面（静态 trampoline；init 经常驻驱动 sw_initcall 调用） */
    static void init(void);
    static void set_mode(std::uint8_t mode);
    static void stop(void);
    static void poll(void);
    static void on_rx(void);

  private:
    UartTestApp() = default;

    static constexpr std::uint32_t k_frame_len = 32U;        /**< 回环帧字节数 */
    static constexpr std::uint32_t k_send_period_ms = 500U;  /**< 回环帧发送周期 */
    static constexpr std::uint32_t k_stat_period_ms = 10000U; /**< 统计日志周期 */
    static constexpr std::uint32_t k_autobaud_period_ms = 500U; /**< 成功后再次测量的节流周期 */
    static constexpr std::uint32_t k_autobaud_retry_ms = 200U;  /**< 失败后重试间隔 */
    static constexpr std::uint32_t k_autobaud_timeout_ms = 300U; /**< 单次测量窗口 */
    static constexpr std::uint8_t k_mode_loop1 = 2U;   /**< USART1 回环 115200 8N1 */
    static constexpr std::uint8_t k_mode_autobaud = 3U; /**< USART1 自适应波特率 */
    static constexpr std::uint8_t k_mode_loop3 = 4U;   /**< USART3 回环 115200 8N1 */
    static constexpr std::uint8_t k_mode_half8 = 5U;   /**< USART8 半双工回环 */
    static constexpr std::uint8_t k_mode_parity1 = 6U; /**< USART1 8E1 偶校验回环 */

    void init_();
    void set_mode_(std::uint8_t mode);
    void stop_();
    void poll_();
    void on_rx_();
    void apply_mode_(std::uint8_t mode);
    void start_loop_(std::uint8_t id, hal::Parity parity, bool half_duplex);
    void loop_poll_();
    void autobaud_poll_();

    static hal::UsartBase *usart_(std::uint8_t id);   /**< 按实例编号取串口基类子对象 */
    static void dir_cb_(bool tx);                     /**< USART8 DE 回调（ISR 上下文） */
    static void rx_isr_(void *ctx);                   /**< RX 桥（ISR 上下文）：只投 SIG_UART_RX */
    static void frame_build_(uint8_t f[], std::uint32_t seq);
    static void restore_usart1_();

    std::uint8_t mode_{0xFFU};       /**< 当前生效 mode，0..15 */
    UartTestKind kind_{UartTestKind::Idle}; /**< 当前测试类型 */
    bool started_{false};            /**< init 已执行 */
    bool usart1_dirty_{false};       /**< USART1 被改成非默认配置，退出模式需恢复 */
    hal::UsartBase *h_{nullptr};     /**< 当前测试串口（Usart<N>::instance() 基类子对象） */
    std::uint8_t id_{0U};            /**< 当前测试实例（统计日志用） */
    std::uint8_t frame_[k_frame_len]; /**< 最近发送帧（回环比对基准） */
    std::uint8_t rx_pos_{0U};        /**< 回环比对游标 */
    std::uint32_t seq_{0U};          /**< 帧序号 */
    std::uint32_t next_send_ms_{0U}; /**< 下一帧发送时刻 */
    std::uint32_t stat_due_ms_{0U};  /**< 下一统计日志时刻 */
    std::uint32_t tx_ok_{0U};        /**< 已发送帧数 */
    std::uint32_t rx_ok_{0U};        /**< 完整回环匹配帧数 */
    std::uint32_t rx_bad_{0U};       /**< 不匹配字节数 */
    std::uint32_t tx_fail_{0U};      /**< 发送失败帧数（环满） */
    std::uint32_t ab_next_ms_{0U};   /**< 下一次自适应测量时刻 */
    std::uint32_t ab_waits_{0U};     /**< 自适应等待计数（抽样日志用） */
    bool measuring_{false};          /**< EXTI 自适应测量进行中 */
};

void UartTestApp::init(void)
{
    instance().init_();
}

void UartTestApp::set_mode(std::uint8_t mode)
{
    instance().set_mode_(mode);
}

void UartTestApp::stop(void)
{
    instance().stop_();
}

void UartTestApp::poll(void)
{
    instance().poll_();
}

void UartTestApp::on_rx(void)
{
    instance().on_rx_();
}

/** @brief 按实例编号取串口基类子对象；无效编号返回 nullptr。 */
hal::UsartBase *UartTestApp::usart_(std::uint8_t id)
{
    switch (id)
    {
    case k_uart1:
        return &hal::Usart<1>::instance();
    case k_uart3:
        return &hal::Usart<3>::instance();
    case k_uart7:
        return &hal::Usart<7>::instance();
    case k_uart8:
        return &hal::Usart<8>::instance();
    default:
        return nullptr;
    }
}

/** @brief USART8 DE 回调（ISR 上下文）：只写 GPIO，契约见 hal_usart.hpp ②。 */
void UartTestApp::dir_cb_(bool tx)
{
    hal::gpio_detail::write(BOARD_USART8_DE_PORT, BOARD_USART8_DE_PIN, tx);
}

/** @brief RX 桥（ISR 上下文）：只投 SIG_UART_RX，数据在 TestAO RTC 内取。 */
void UartTestApp::rx_isr_(void *ctx)
{
    QK_ISR_ENTRY();

    auto *ev = Q_NEW_X(app::EvtUartRx, 0U, app::SIG_UART_RX);
    if (ev != nullptr)
    {
        ev->uart_id = static_cast<std::uint8_t>(reinterpret_cast<std::uintptr_t>(ctx));
        ev->len = 0U;
        (void)app::TestAO::instance().postx_(ev, 0U, nullptr);
    }

    QK_ISR_EXIT();
}

void UartTestApp::frame_build_(uint8_t f[], std::uint32_t seq)
{
    std::uint8_t i = 0U;
    std::uint8_t x = 0U;

    f[0] = static_cast<std::uint8_t>(k_frame_len);
    f[1] = static_cast<std::uint8_t>(seq);
    for (i = 2U; i < static_cast<std::uint8_t>(k_frame_len - 1U); i++)
    {
        f[i] = static_cast<std::uint8_t>(i + seq);
    }
    for (i = 0U; i < static_cast<std::uint8_t>(k_frame_len - 1U); i++)
    {
        x ^= f[i];
    }
    f[k_frame_len - 1U] = x;
}

/** @brief 恢复 USART1 默认配置（115200 8N1，日志口口径）。 */
void UartTestApp::restore_usart1_()
{
    hal::UsartCfg cfg = {};

    cfg.baud = BOARD_UART_BAUD;
    cfg.data_bits = hal::DataBits::Bits8;
    cfg.parity = hal::Parity::None;
    cfg.stop_bits = hal::StopBits::One;
    cfg.remap = false;
    cfg.half_duplex = false;

    (void)hal::Usart<1>::instance().setup(cfg);
}

void UartTestApp::start_loop_(std::uint8_t id, hal::Parity parity, bool half_duplex)
{
    hal::UsartCfg cfg = {};
    hal::UsartBase *u = usart_(id);
    err_t err = ERR_OK;

    if (u == nullptr)
    {
        return;
    }

    cfg.baud = BOARD_UART_BAUD;
    cfg.data_bits = hal::DataBits::Bits8;
    cfg.parity = parity;
    cfg.stop_bits = hal::StopBits::One;
    cfg.remap = (id == k_uart7);
    cfg.half_duplex = half_duplex;

    err = u->setup(cfg);
    if (err != ERR_OK)
    {
        hal::Log::write(hal::Log::Level::Err, "uart", "setup u%d failed %d", static_cast<int>(id),
                        static_cast<int>(err));
        return;
    }

    id_ = id;
    h_ = u;
    kind_ = UartTestKind::Loop;
    rx_pos_ = 0U;
    next_send_ms_ = hal::Tick::ms() + k_send_period_ms;
    stat_due_ms_ = hal::Tick::ms() + k_stat_period_ms;
    (void)u->rx_flush();
    (void)u->set_rx_notify(rx_isr_, reinterpret_cast<void *>(static_cast<uintptr_t>(id)));
    hal::Log::write(hal::Log::Level::Info, "uart", "loop u%d start %lu bps par=%d hd=%d", static_cast<int>(id),
                    (unsigned long)cfg.baud, static_cast<int>(parity), static_cast<int>(half_duplex));
}

/** @brief 按 mode 重建测试：先停旧测试并恢复 USART1，再启动新测试。 */
void UartTestApp::apply_mode_(std::uint8_t mode)
{
    if (measuring_)
    {
        h_->autobaud_abort();
        measuring_ = false;
    }
    if (h_ != nullptr)
    {
        (void)h_->set_rx_notify(nullptr, nullptr);
    }

    kind_ = UartTestKind::Idle;
    h_ = nullptr;
    seq_ = 0U;
    tx_ok_ = 0U;
    rx_ok_ = 0U;
    rx_bad_ = 0U;
    tx_fail_ = 0U;
    rx_pos_ = 0U;
    ab_waits_ = 0U;

    if (usart1_dirty_)
    {
        restore_usart1_();
        usart1_dirty_ = false;
    }

    switch (mode)
    {
    case k_mode_loop1:
        start_loop_(k_uart1, hal::Parity::None, false);
        break;
    case k_mode_autobaud:
        /* 从 115200 8N1 起步，EXTI 非阻塞测量成功后按对端实际波特率重配 */
        restore_usart1_();
        id_ = k_uart1;
        h_ = usart_(k_uart1);
        kind_ = UartTestKind::Autobaud;
        ab_next_ms_ = hal::Tick::ms();
        measuring_ = false;
        usart1_dirty_ = true;
        (void)h_->set_rx_notify(rx_isr_, reinterpret_cast<void *>(static_cast<uintptr_t>(k_uart1)));
        hal::Log::write(hal::Log::Level::Info, "uart", "autobaud u1 listen (host: send 0x55 burst)");
        break;
    case k_mode_loop3:
        start_loop_(k_uart3, hal::Parity::None, false);
        break;
    case k_mode_half8:
        /* DE 脚先写低再切输出（契约 ①：输出前先建立电平）；dir_cb 必须在 setup 前注册 */
        hal::gpio_detail::write(BOARD_USART8_DE_PORT, BOARD_USART8_DE_PIN, false);
        (void)hal::gpio_detail::config(BOARD_USART8_DE_PORT, BOARD_USART8_DE_PIN, hal::GpioMode::OutPP,
                                       hal::GpioPull::None);
        (void)hal::Usart<8>::instance().set_dir_cb(dir_cb_);
        start_loop_(k_uart8, hal::Parity::None, true);
        break;
    case k_mode_parity1:
        usart1_dirty_ = true;
        start_loop_(k_uart1, hal::Parity::Even, false);
        break;
    default:
        break; /* mode 0/1/7..15：空闲 */
    }
}

/** @brief 回环测试：500ms 发一帧；收侧由 SIG_UART_RX 事件驱动比对。 */
void UartTestApp::loop_poll_()
{
    const std::uint32_t now = hal::Tick::ms();

    if (static_cast<std::int32_t>(now - next_send_ms_) >= 0)
    {
        next_send_ms_ = now + k_send_period_ms;
        frame_build_(frame_, seq_);
        seq_++;
        if (h_->write(frame_, k_frame_len) != ERR_OK)
        {
            tx_fail_++;
        }
        else
        {
            tx_ok_++;
        }
    }

    if (static_cast<std::int32_t>(now - stat_due_ms_) >= 0)
    {
        stat_due_ms_ = now + k_stat_period_ms;
        hal::Log::write(hal::Log::Level::Info, "uart", "loop u%d tx %lu ok %lu bad %lu fail %lu over %lu",
                        static_cast<int>(id_), (unsigned long)tx_ok_, (unsigned long)rx_ok_, (unsigned long)rx_bad_,
                        (unsigned long)tx_fail_, (unsigned long)h_->overruns());
    }
}

void UartTestApp::on_rx_()
{
    std::uint8_t buf[64];
    std::uint32_t n = 0U;
    std::uint32_t i = 0U;

    if (!started_ || (h_ == nullptr) || (kind_ != UartTestKind::Loop))
    {
        return;
    }

    while ((h_->read(buf, sizeof(buf), n) == ERR_OK) && (n > 0U))
    {
        for (i = 0U; i < n; i++)
        {
            if (buf[i] == frame_[rx_pos_])
            {
                rx_pos_++;
                if (rx_pos_ == k_frame_len)
                {
                    rx_ok_++;
                    rx_pos_ = 0U;
                }
            }
            else
            {
                rx_bad_++;
                rx_pos_ = 0U; /* 失步重搜：下个字节重新从帧头比对 */
            }
        }
    }
}

/** @brief 自适应波特率：EXTI 非阻塞测量，成功按新波特率回一条确认帧。 */
void UartTestApp::autobaud_poll_()
{
    const std::uint32_t now = hal::Tick::ms();
    std::uint32_t baud = 0U;
    err_t err = ERR_OK;

    if (!measuring_)
    {
        if (static_cast<std::int32_t>(now - ab_next_ms_) < 0)
        {
            return;
        }
        err = h_->autobaud_begin(k_autobaud_timeout_ms);
        if (err == ERR_OK)
        {
            measuring_ = true;
        }
        else if (err != ERR_BUSY)
        {
            ab_waits_++;
            if ((ab_waits_ <= 3U) || ((ab_waits_ % 20U) == 0U))
            {
                hal::Log::write(hal::Log::Level::Warn, "uart", "autobaud begin err %d (#%lu)", static_cast<int>(err),
                                (unsigned long)ab_waits_);
            }
            ab_next_ms_ = now + k_autobaud_retry_ms;
        }
        return;
    }

    err = h_->autobaud_poll(baud);
    if (err == ERR_BUSY)
    {
        return;
    }
    measuring_ = false;

    if (err == ERR_OK)
    {
        char line[24];
        int len = 0;

        len = snprintf(line, sizeof(line), "UART %lu 8N1\r\n", (unsigned long)baud);
        if ((len > 0) && (static_cast<size_t>(len) < sizeof(line)))
        {
            (void)h_->write(line, static_cast<std::uint32_t>(len));
        }
        hal::Log::write(hal::Log::Level::Info, "uart", "autobaud ok %lu bps, replied", (unsigned long)baud);
        ab_waits_ = 0U;
        ab_next_ms_ = now + k_autobaud_period_ms;
    }
    else if (err != ERR_TIMEOUT)
    {
        /* 线上有活动但测不出 0x55（噪声/非 0x55 数据）：抽样记录，不刷屏。
           ERR_TIMEOUT 是空闲窗口的正常结果，不记录。 */
        ab_waits_++;
        if ((ab_waits_ <= 3U) || ((ab_waits_ % 20U) == 0U))
        {
            hal::Log::write(hal::Log::Level::Warn, "uart", "autobaud err %d (#%lu)", static_cast<int>(err),
                            (unsigned long)ab_waits_);
        }
        ab_next_ms_ = now + k_autobaud_retry_ms;
    }
    else
    {
        ab_next_ms_ = now + k_autobaud_retry_ms;
    }
}

void UartTestApp::set_mode_(std::uint8_t mode)
{
#if PL_LOG_SINK != 1
    /* UART 口径下测试帧与日志共用一个串口，拒绝启动（与原模块契约一致） */
    (void)mode;
#else
#if UT_MODE_OVERRIDDEN
    mode = static_cast<std::uint8_t>(APP_UART_TEST_MODE_OVERRIDE);
#endif

    started_ = true;
    if (mode != mode_)
    {
        hal::Log::write(hal::Log::Level::Info, "uart", "set mode %u", (unsigned)mode);
        mode_ = mode;
        apply_mode_(mode);
    }
#endif
}

void UartTestApp::stop_()
{
    mode_ = 0xFFU;
    apply_mode_(0xFFU);
}

void UartTestApp::poll_()
{
    if (!started_)
    {
        return;
    }

    if (kind_ == UartTestKind::Loop)
    {
        loop_poll_();
    }
    else if (kind_ == UartTestKind::Autobaud)
    {
        autobaud_poll_();
    }
}

void UartTestApp::init_()
{
#if PL_LOG_SINK != 1
    /* UART 口径下测试帧与日志会互扰（共用 USART1），拒绝启动 */
    hal::Log::write(hal::Log::Level::Warn, "uart", "test disabled: needs RTT sink (PL_LOG_SINK=1)");
    return;
#endif
    started_ = true;
    hal::Log::write(hal::Log::Level::Info, "uart", "test ready");
}

} // namespace

APP_TEST_REGISTER(uart, app::TestKind::Uart, UartTestApp::init, UartTestApp::set_mode, UartTestApp::stop,
                  UartTestApp::poll, UartTestApp::on_rx);
