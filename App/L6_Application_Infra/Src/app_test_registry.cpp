/**
 * @file    app_test_registry.cpp
 * @brief   测试 app 驱动：段边界访问 + 业务调用点的固定遍历实现（常驻，永不变）
 *
 * 机制（契约册 §5.8）：业务（NetAO/TestAO）经 NetTestDriver/UartTestDriver 的
 * 静态方法调用测试 app；app 存在与否由 .test_app 段内容决定——无 app 时遍历
 * 为空、零行为。app 文件之间禁止互相调用；本文件不感知任何具体测试 app。
 * 压测形态（APP_NET_TEST_BENCH != 0）：网口测试驱动退化为压测编排
 * （原 app_net_test.cpp 压测入口迁入，行为零变化）。
 */

#include "app_test_registry.hpp"

#include "app_net_test_internal.h"
#include "hal_log.hpp"
#include "initcall.h"

/* 链接脚本 PROVIDE 的段边界符号（binutils 语义：被引用才定义；本文件即引用方）。
   全局作用域声明：链接符号为 C 名，不可放入命名空间（避免名字修饰）。 */
extern const app::TestAppEntry __test_app_start[];
extern const app::TestAppEntry __test_app_end[];

/** @brief 是否由编译期宏强制 mode（0xFF = 用下发 mode） */
#define NET_TEST_MODE_OVERRIDDEN ((APP_NET_TEST_MODE_OVERRIDE) <= (0xFU))

namespace app
{

const TestAppEntry *TestApps::begin() const
{
    return &__test_app_start[0];
}

const TestAppEntry *TestApps::end() const
{
    return &__test_app_end[0];
}

#if (APP_NET_TEST_BENCH) == 0

/* ---- 正常形态：网口测试驱动（kind 匹配的条目 set_mode，其余 stop） ---- */

void NetTestDriver::set_mode(TestKind kind)
{
    std::uint8_t mode = (kind == TestKind::NetTcp) ? 0U : 1U;
    const TestKind target = (mode == 0U) ? TestKind::NetTcp : TestKind::NetUdp;

#if NET_TEST_MODE_OVERRIDDEN
    mode = (uint8_t)(APP_NET_TEST_MODE_OVERRIDE);
#endif

    hal::Log::write(hal::Log::Level::Info, "nettest", "set mode %u", (unsigned)mode);

    for (const TestAppEntry &e : TestApps{})
    {
        if ((e.kind != TestKind::NetTcp) && (e.kind != TestKind::NetUdp))
        {
            continue;
        }
        if ((e.kind == target) && (e.set_mode != nullptr))
        {
            e.set_mode(mode);
        }
        else if (e.stop != nullptr)
        {
            e.stop();
        }
    }
}

void NetTestDriver::stop(void)
{
    for (const TestAppEntry &e : TestApps{})
    {
        if (((e.kind == TestKind::NetTcp) || (e.kind == TestKind::NetUdp)) && (e.stop != nullptr))
        {
            e.stop();
        }
    }
    hal::Log::write(hal::Log::Level::Info, "nettest", "stopped");
}

void NetTestDriver::poll(void)
{
    for (const TestAppEntry &e : TestApps{})
    {
        if (((e.kind == TestKind::NetTcp) || (e.kind == TestKind::NetUdp)) && (e.poll != nullptr))
        {
            e.poll();
        }
    }
}

#else /* APP_NET_TEST_BENCH != 0 */

/* ---- 压测形态：网口测试驱动 = 压测编排（自 app_net_test.cpp 迁入，行为零变化） ---- */

void NetTestDriver::poll(void)
{
    uint32_t now = 0U;
    net_bench_ctx_t &b = net_bench_ctx();

    if (!b.started)
    {
        return;
    }

    now = hal_tick_ms_c();

    /* 启动失败（端口/内存）：5s 后清干净重来 */
    if ((b.tcp_listen == NULL) && (b.udp == NULL) && (b.retry_due_ms != 0U) &&
        ((int32_t)(now - b.retry_due_ms) >= 0))
    {
        net_bench_stop();
        net_bench_start();
        return;
    }

    switch (APP_NET_TEST_BENCH)
    {
    case k_bench_tcp_tx:
        net_bench_tcp_flood_tick(now);
        break;
    case k_bench_tcp_echo:
        net_bench_tcp_echo_tick();
        break;
    case k_bench_udp_tx:
        net_bench_udp_flood_tick();
        break;
    case k_bench_udp_echo:
        /* 回显完全由收包回调驱动（svc::Net::poll 内），节拍无额外动作 */
        break;
    case k_bench_tcp_storm:
        /* accept 回调内关闭连接，节拍无额外动作 */
        break;
    default:
        break;
    }

    if ((int32_t)(now - b.stat_due_ms) >= 0)
    {
        net_bench_log_stat(now);
        b.stat_due_ms = now + k_bench_stat_period_ms;
    }
}

void NetTestDriver::set_mode(TestKind kind)
{
    uint8_t mode = (kind == TestKind::NetTcp) ? 0U : 1U;
    net_bench_ctx_t &b = net_bench_ctx();

    (void)mode;
    if (!b.started)
    {
        b.started = true;
        net_bench_start();
    }
}

void NetTestDriver::stop(void)
{
    net_bench_stop();
    net_bench_ctx().started = false;
}

#endif /* APP_NET_TEST_BENCH */

/* ---- 串口测试驱动（TestAO 调用；两种形态共用） ---- */

void UartTestDriver::init(void)
{
    for (const TestAppEntry &e : TestApps{})
    {
        if ((e.kind == TestKind::Uart) && (e.init != nullptr))
        {
            e.init();
        }
    }
}

void UartTestDriver::set_mode(uint8_t mode)
{
    for (const TestAppEntry &e : TestApps{})
    {
        if ((e.kind == TestKind::Uart) && (e.set_mode != nullptr))
        {
            e.set_mode(mode);
        }
    }
}

void UartTestDriver::stop(void)
{
    for (const TestAppEntry &e : TestApps{})
    {
        if ((e.kind == TestKind::Uart) && (e.stop != nullptr))
        {
            e.stop();
        }
    }
}

void UartTestDriver::on_rx(void)
{
    for (const TestAppEntry &e : TestApps{})
    {
        if ((e.kind == TestKind::Uart) && (e.on_rx != nullptr))
        {
            e.on_rx();
        }
    }
}

void UartTestDriver::poll(void)
{
    for (const TestAppEntry &e : TestApps{})
    {
        if ((e.kind == TestKind::Uart) && (e.poll != nullptr))
        {
            e.poll();
        }
    }
}

} // namespace app

/* 常驻登记：串口测试 app 的 init 时机与迁移前一致（.sw_initcall.3）。
   initcall 宏要求裸标识符（token pasting），故经常驻转发函数。 */
static void uart_test_init_call(void)
{
    app::UartTestDriver::init();
}

sw_app_initcall(uart_test_init_call);
