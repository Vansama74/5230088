/**
 * @file    app_uart_test.cpp
 * @brief   拨码模式选择的串口底层测试实现；契约见 app_uart_test.h
 *
 * mode 2 = USART1 回环；mode 3 = USART1 自适应波特率；mode 4 = USART3 回环；
 * mode 5 = USART8 半双工回环（DE=PE7 由 dir_cb 驱动）；mode 6 = USART1 8E1 回环。
 * 回环帧 32 字节（长度/序号/递增数据/XOR 校验），与最近发送帧逐字节比对。
 * 串口访问经 hal::Usart<N>（M12-a 吸收 pl_uart 垫片后直用类接口）。
 * 详见 docs/②架构契约/②接口契约.md §4.1、docs/②架构契约/②接口契约.md（附录卷 II） §3.1
 */

#include "app_uart_test.h"

#include <cstdint>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

#include "ao_events.hpp"
#include "app_test_ao.h"
#include "board_config.h"
#include "board_pins.h"
#include "hal_gpio.hpp"
#include "hal_log.hpp"
#include "hal_tick.hpp"
#include "hal_usart.hpp"
#include "initcall.h"

#define UT_FRAME_LEN           (32U)    /**< 回环帧字节数 */
#define UT_SEND_PERIOD_MS      (500U)   /**< 回环帧发送周期 */
#define UT_STAT_PERIOD_MS      (10000U) /**< 统计日志周期 */
#define UT_AUTOBAUD_PERIOD_MS  (500U)   /**< 成功后再次测量的节流周期 */
#define UT_AUTOBAUD_RETRY_MS   (200U)   /**< 失败后重试间隔（脉冲串还在时尽快重测） */
#define UT_AUTOBAUD_TIMEOUT_MS (300U)   /**< 单次测量窗口（仅在检测到 RX 活动后调用） */

/** @brief 是否由编译期宏强制 mode（0xFF = 用下发 mode） */
#define UT_MODE_OVERRIDDEN ((APP_UART_TEST_MODE_OVERRIDE) <= (0xFU))

/** @brief 测试实例编号（沿用原 pl_uart 垫片 id 0..3 口径，事件载荷 uart_id 语义不变）。 */
enum
{
    UT_UART1 = 0,
    UT_UART3,
    UT_UART7,
    UT_UART8,
};

typedef enum
{
    UT_KIND_IDLE = 0,
    UT_KIND_LOOP,     /**< 回环测试（USART1/3/8） */
    UT_KIND_AUTOBAUD, /**< USART1 自适应波特率 */
} ut_kind_t;

typedef struct
{
    uint8_t mode;                /**< 当前生效 mode，0..15 */
    ut_kind_t kind;              /**< 当前测试类型 */
    bool started;                /**< init 已执行 */
    bool usart1_dirty;           /**< USART1 被改成非默认配置，退出模式需恢复 */
    hal::UsartBase *h;           /**< 当前测试串口（Usart<N>::instance() 基类子对象） */
    uint8_t id;                  /**< 当前测试实例（UT_UART1..8，统计日志用） */
    uint8_t frame[UT_FRAME_LEN]; /**< 最近发送帧（回环比对基准） */
    uint8_t rx_pos;              /**< 回环比对游标 */
    uint32_t seq;                /**< 帧序号 */
    uint32_t next_send_ms;       /**< 下一帧发送时刻 */
    uint32_t stat_due_ms;        /**< 下一统计日志时刻 */
    uint32_t tx_ok;              /**< 已发送帧数 */
    uint32_t rx_ok;              /**< 完整回环匹配帧数 */
    uint32_t rx_bad;             /**< 不匹配字节数 */
    uint32_t tx_fail;            /**< 发送失败帧数（环满） */
    uint32_t ab_next_ms;         /**< 下一次自适应测量时刻 */
    uint32_t ab_waits;           /**< 自适应等待计数（抽样日志用） */
    bool measuring;              /**< EXTI 自适应测量进行中 */
} ut_ctx_t;

static ut_ctx_t s_ut = {
    .mode = 0xFFU,
    .kind = UT_KIND_IDLE,
};

/** @brief 按实例编号取串口基类子对象；无效编号返回 NULL。 */
static hal::UsartBase *ut_usart(uint8_t id)
{
    switch (id)
    {
    case UT_UART1:
        return &hal::Usart<1>::instance();
    case UT_UART3:
        return &hal::Usart<3>::instance();
    case UT_UART7:
        return &hal::Usart<7>::instance();
    case UT_UART8:
        return &hal::Usart<8>::instance();
    default:
        return NULL;
    }
}

/** @brief USART8 DE 回调（ISR 上下文）：只写 GPIO，契约见 hal_usart.hpp ②。 */
static void ut_dir_cb(bool tx)
{
    hal::gpio_detail::write(BOARD_USART8_DE_PORT, BOARD_USART8_DE_PIN, tx);
}

/** @brief RX 桥（ISR 上下文）：只投 SIG_UART_RX，数据在 TestAO RTC 内取。 */
static void ut_rx_isr(void *ctx)
{
    QK_ISR_ENTRY();

    auto *ev = Q_NEW_X(ao_evt::EvtUartRx, 0U, ao_evt::SIG_UART_RX);
    if (ev != nullptr)
    {
        ev->uart_id = static_cast<std::uint8_t>(reinterpret_cast<std::uintptr_t>(ctx));
        ev->len = 0U;
        (void)app::TestAO::instance().postx_(ev, 0U, nullptr);
    }

    QK_ISR_EXIT();
}

static void ut_frame_build(uint8_t f[UT_FRAME_LEN], uint32_t seq)
{
    uint8_t i = 0U;
    uint8_t x = 0U;

    f[0] = UT_FRAME_LEN;
    f[1] = (uint8_t)seq;
    for (i = 2U; i < (UT_FRAME_LEN - 1U); i++)
    {
        f[i] = (uint8_t)(i + seq);
    }
    for (i = 0U; i < (UT_FRAME_LEN - 1U); i++)
    {
        x ^= f[i];
    }
    f[UT_FRAME_LEN - 1U] = x;
}

/** @brief 恢复 USART1 默认配置（115200 8N1，日志口口径）。 */
static void ut_restore_usart1(void)
{
    hal::UsartCfg cfg = {};

    cfg.baud = BOARD_UART_BAUD;
    cfg.data_bits = 8U;
    cfg.parity = hal::Parity::None;
    cfg.stop_bits = 1U;
    cfg.remap = false;
    cfg.half_duplex = false;

    (void)hal::Usart<1>::instance().setup(cfg);
}

static void ut_start_loop(uint8_t id, hal::Parity parity, bool half_duplex)
{
    hal::UsartCfg cfg = {};
    hal::UsartBase *u = ut_usart(id);
    err_t err = ERR_OK;

    if (u == NULL)
    {
        return;
    }

    cfg.baud = BOARD_UART_BAUD;
    cfg.data_bits = 8U;
    cfg.parity = parity;
    cfg.stop_bits = 1U;
    cfg.remap = (id == UT_UART7);
    cfg.half_duplex = half_duplex;

    err = u->setup(cfg);
    if (err != ERR_OK)
    {
        hal::Log::write(hal::Log::Level::Err, "uart", "setup u%d failed %d", (int)id, (int)err);
        return;
    }

    s_ut.id = id;
    s_ut.h = u;
    s_ut.kind = UT_KIND_LOOP;
    s_ut.rx_pos = 0U;
    s_ut.next_send_ms = hal::Tick::ms() + UT_SEND_PERIOD_MS;
    s_ut.stat_due_ms = hal::Tick::ms() + UT_STAT_PERIOD_MS;
    (void)u->rx_flush();
    (void)u->set_rx_notify(ut_rx_isr, reinterpret_cast<void *>(static_cast<uintptr_t>(id)));
    hal::Log::write(hal::Log::Level::Info, "uart", "loop u%d start %lu bps par=%d hd=%d", (int)id,
                    (unsigned long)cfg.baud, (int)parity, (int)half_duplex);
}

/** @brief 按 mode 重建测试：先停旧测试并恢复 USART1，再启动新测试。 */
static void ut_apply_mode(uint8_t mode)
{
    if (s_ut.measuring)
    {
        s_ut.h->autobaud_abort();
        s_ut.measuring = false;
    }
    if (s_ut.h != NULL)
    {
        (void)s_ut.h->set_rx_notify(NULL, NULL);
    }

    s_ut.kind = UT_KIND_IDLE;
    s_ut.h = NULL;
    s_ut.seq = 0U;
    s_ut.tx_ok = 0U;
    s_ut.rx_ok = 0U;
    s_ut.rx_bad = 0U;
    s_ut.tx_fail = 0U;
    s_ut.rx_pos = 0U;
    s_ut.ab_waits = 0U;

    if (s_ut.usart1_dirty)
    {
        ut_restore_usart1();
        s_ut.usart1_dirty = false;
    }

    switch (mode)
    {
    case APP_UART_TEST_MODE_LOOP1:
        ut_start_loop(UT_UART1, hal::Parity::None, false);
        break;
    case APP_UART_TEST_MODE_AUTOBAUD:
        /* 从 115200 8N1 起步，EXTI 非阻塞测量成功后按对端实际波特率重配 */
        ut_restore_usart1();
        s_ut.id = UT_UART1;
        s_ut.h = ut_usart(UT_UART1);
        s_ut.kind = UT_KIND_AUTOBAUD;
        s_ut.ab_next_ms = hal::Tick::ms();
        s_ut.measuring = false;
        s_ut.usart1_dirty = true;
        (void)s_ut.h->set_rx_notify(ut_rx_isr, reinterpret_cast<void *>(static_cast<uintptr_t>(UT_UART1)));
        hal::Log::write(hal::Log::Level::Info, "uart", "autobaud u1 listen (host: send 0x55 burst)");
        break;
    case APP_UART_TEST_MODE_LOOP3:
        ut_start_loop(UT_UART3, hal::Parity::None, false);
        break;
    case APP_UART_TEST_MODE_HALF8:
        /* DE 脚先写低再切输出（契约 ①：输出前先建立电平）；dir_cb 必须在 setup 前注册 */
        hal::gpio_detail::write(BOARD_USART8_DE_PORT, BOARD_USART8_DE_PIN, false);
        (void)hal::gpio_detail::config(BOARD_USART8_DE_PORT, BOARD_USART8_DE_PIN, hal::GpioMode::OutPP,
                                       hal::GpioPull::None);
        (void)hal::Usart<8>::instance().set_dir_cb(ut_dir_cb);
        ut_start_loop(UT_UART8, hal::Parity::None, true);
        break;
    case APP_UART_TEST_MODE_PARITY1:
        s_ut.usart1_dirty = true;
        ut_start_loop(UT_UART1, hal::Parity::Even, false);
        break;
    default:
        break; /* mode 0/1/7..15：空闲 */
    }
}

/** @brief 回环测试：500ms 发一帧；收侧由 SIG_UART_RX 事件驱动比对。 */
static void ut_loop_poll(void)
{
    uint32_t now = hal::Tick::ms();

    if ((int32_t)(now - s_ut.next_send_ms) >= 0)
    {
        s_ut.next_send_ms = now + UT_SEND_PERIOD_MS;
        ut_frame_build(s_ut.frame, s_ut.seq);
        s_ut.seq++;
        if (s_ut.h->write(s_ut.frame, UT_FRAME_LEN) != ERR_OK)
        {
            s_ut.tx_fail++;
        }
        else
        {
            s_ut.tx_ok++;
        }
    }

    if ((int32_t)(now - s_ut.stat_due_ms) >= 0)
    {
        s_ut.stat_due_ms = now + UT_STAT_PERIOD_MS;
        hal::Log::write(hal::Log::Level::Info, "uart", "loop u%d tx %lu ok %lu bad %lu fail %lu over %lu", (int)s_ut.id,
                        (unsigned long)s_ut.tx_ok, (unsigned long)s_ut.rx_ok, (unsigned long)s_ut.rx_bad,
                        (unsigned long)s_ut.tx_fail, (unsigned long)s_ut.h->overruns());
    }
}

void app_uart_test_on_rx(void)
{
    uint8_t buf[64];
    int32_t n = 0;
    uint32_t i = 0U;

    if (!s_ut.started || (s_ut.h == NULL) || (s_ut.kind != UT_KIND_LOOP))
    {
        return;
    }

    while ((n = s_ut.h->read(buf, sizeof(buf))) > 0)
    {
        for (i = 0U; i < (uint32_t)n; i++)
        {
            if (buf[i] == s_ut.frame[s_ut.rx_pos])
            {
                s_ut.rx_pos++;
                if (s_ut.rx_pos == UT_FRAME_LEN)
                {
                    s_ut.rx_ok++;
                    s_ut.rx_pos = 0U;
                }
            }
            else
            {
                s_ut.rx_bad++;
                s_ut.rx_pos = 0U; /* 失步重搜：下个字节重新从帧头比对 */
            }
        }
    }
}

/** @brief 自适应波特率：EXTI 非阻塞测量，成功按新波特率回一条确认帧。 */
static void ut_autobaud_poll(void)
{
    uint32_t now = hal::Tick::ms();
    uint32_t baud = 0U;
    err_t err = ERR_OK;

    if (!s_ut.measuring)
    {
        if ((int32_t)(now - s_ut.ab_next_ms) < 0)
        {
            return;
        }
        err = s_ut.h->autobaud_begin(UT_AUTOBAUD_TIMEOUT_MS);
        if (err == ERR_OK)
        {
            s_ut.measuring = true;
        }
        else if (err != ERR_BUSY)
        {
            s_ut.ab_waits++;
            if ((s_ut.ab_waits <= 3U) || ((s_ut.ab_waits % 20U) == 0U))
            {
                hal::Log::write(hal::Log::Level::Warn, "uart", "autobaud begin err %d (#%lu)", (int)err,
                                (unsigned long)s_ut.ab_waits);
            }
            s_ut.ab_next_ms = now + UT_AUTOBAUD_RETRY_MS;
        }
        return;
    }

    err = s_ut.h->autobaud_poll(&baud);
    if (err == ERR_BUSY)
    {
        return;
    }
    s_ut.measuring = false;

    if (err == ERR_OK)
    {
        char line[24];
        int len = 0;

        len = snprintf(line, sizeof(line), "UART %lu 8N1\r\n", (unsigned long)baud);
        if ((len > 0) && ((size_t)len < sizeof(line)))
        {
            (void)s_ut.h->write(line, (uint32_t)len);
        }
        hal::Log::write(hal::Log::Level::Info, "uart", "autobaud ok %lu bps, replied", (unsigned long)baud);
        s_ut.ab_waits = 0U;
        s_ut.ab_next_ms = now + UT_AUTOBAUD_PERIOD_MS;
    }
    else if (err != ERR_TIMEOUT)
    {
        /* 线上有活动但测不出 0x55（噪声/非 0x55 数据）：抽样记录，不刷屏。
           ERR_TIMEOUT 是空闲窗口的正常结果，不记录。 */
        s_ut.ab_waits++;
        if ((s_ut.ab_waits <= 3U) || ((s_ut.ab_waits % 20U) == 0U))
        {
            hal::Log::write(hal::Log::Level::Warn, "uart", "autobaud err %d (#%lu)", (int)err,
                            (unsigned long)s_ut.ab_waits);
        }
        s_ut.ab_next_ms = now + UT_AUTOBAUD_RETRY_MS;
    }
    else
    {
        s_ut.ab_next_ms = now + UT_AUTOBAUD_RETRY_MS;
    }
}

void app_uart_test_set_mode(uint8_t mode)
{
#if PL_LOG_SINK != 1
    /* UART 口径下测试帧与日志共用一个串口，拒绝启动（与原模块契约一致） */
    (void)mode;
#else
#if UT_MODE_OVERRIDDEN
    mode = (uint8_t)(APP_UART_TEST_MODE_OVERRIDE);
#endif

    s_ut.started = true;
    if (mode != s_ut.mode)
    {
        hal::Log::write(hal::Log::Level::Info, "uart", "set mode %u", (unsigned)mode);
        s_ut.mode = mode;
        ut_apply_mode(mode);
    }
#endif
}

void app_uart_test_stop(void)
{
    s_ut.mode = 0xFFU;
    ut_apply_mode(0xFFU);
}

void app_uart_test_poll(void)
{
    if (!s_ut.started)
    {
        return;
    }

    if (s_ut.kind == UT_KIND_LOOP)
    {
        ut_loop_poll();
    }
    else if (s_ut.kind == UT_KIND_AUTOBAUD)
    {
        ut_autobaud_poll();
    }
}

void app_uart_test_init(void)
{
#if PL_LOG_SINK != 1
    /* UART 口径下测试帧与日志会互扰（共用 USART1），拒绝启动 */
    hal::Log::write(hal::Log::Level::Warn, "uart", "test disabled: needs RTT sink (PL_LOG_SINK=1)");
    return;
#endif
    s_ut.started = true;
    hal::Log::write(hal::Log::Level::Info, "uart", "test ready");
}

sw_app_initcall(app_uart_test_init);
