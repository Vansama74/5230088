/**
 * @file    app_net_test.cpp
 * @brief   网口测试模块常驻支撑：共享报文工具 + 压测形态编排（APP_NET_TEST_BENCH 构建）
 *
 * 注册表形态（契约册 §5.8）：本文件不注册测试 app——正常形态下为 tcp/udp
 * app 提供共享工具（net_test_payload/kind_name）；压测形态下持有压测上下文
 * 与编排（net_bench_start/stop/log_stat，由 NetTestDriver 调用）。
 * 两种构建形态（APP_NET_TEST_BENCH）编译期二选一。
 * 详见 docs/②架构契约/②接口契约.md §4.1 约束③、§5.8
 */

#include "app_test_registry.hpp"

#include "app_net_test_internal.h"
#include "dev_dip_switch.hpp"
#include "hal_log.hpp"

/* ---- 共享工具（正常形态，tcp/udp app 消费） ---- */

/** @brief 生成 "TCP seq=00000123\n" 形式的计数报文，返回字节数。 */
std::uint16_t net_test_payload(char *buf, const char *prefix, std::uint32_t seq)
{
    std::uint16_t n = 0U;
    std::uint8_t i = 0U;
    char digits[8];

    while ((prefix[n] != '\0') && (n < static_cast<std::uint16_t>(k_payload_max - 10U)))
    {
        buf[n] = prefix[n];
        n++;
    }
    for (i = 0U; i < 8U; i++)
    {
        digits[7U - i] = static_cast<char>('0' + static_cast<char>(seq % 10U));
        seq /= 10U;
    }
    for (i = 0U; i < 8U; i++)
    {
        buf[n] = digits[i];
        n++;
    }
    buf[n] = '\n';

    return static_cast<std::uint16_t>(n + 1U);
}

const char *net_test_kind_name(NetTestKind kind)
{
    if (kind == NetTestKind::Tcp)
    {
        return "tcp";
    }
    if (kind == NetTestKind::Udp)
    {
        return "udp";
    }
    return "idle";
}

#if (APP_NET_TEST_BENCH) != 0

/* ==========================================================================
 * 压测形态：场景 1..5（每次构建只选一个场景，见 APP_NET_TEST_BENCH）
 *
 * 1 = TCP 发送洪泛：accept 后每轮 poll 尽量写满 sndbuf（1KB 块）
 * 2 = TCP 回显：收到即回写（pbuf 延迟队列 + tcp_recved 按已回写字节归还）
 * 3 = UDP 发送洪泛：每轮 poll 突发 k_bench_udp_burst 个 1400B 数据报（32 位序号）
 * 4 = UDP 回显：收到数据报原样回发（同一 pbuf 复用，发送后 free）
 * 5 = TCP 连接风暴：accept 后立即 close，统计 accept 次数与间隔
 *
 * 统计：每 5s 一条串口日志（速率 + 累计 + 失败）。所有 lwIP 调用仍在
 * NetAO 的 poll / 回调上下文（NO_SYS=1），无阻塞、无动态内存。
 * 压测构建为整件编入口径（不做部分排除）；三函数入口在 app_test_registry.cpp。
 * ========================================================================== */

namespace
{

net_bench_ctx_t s_bench = {false}; /* 首成员 started，其余值初始化 */

} // namespace

net_bench_ctx_t &net_bench_ctx(void)
{
    return s_bench;
}

/** @brief 32 位序号写入大端（主机侧按大端解析，便于跨语言脚本）。 */
void net_bench_put_seq(std::uint32_t seq)
{
    net_bench_ctx_t &b = net_bench_ctx();

    b.payload[0] = static_cast<uint8_t>(seq >> 24);
    b.payload[1] = static_cast<uint8_t>(seq >> 16);
    b.payload[2] = static_cast<uint8_t>(seq >> 8);
    b.payload[3] = static_cast<uint8_t>(seq);
}

void net_bench_payload_fill(void)
{
    net_bench_ctx_t &b = net_bench_ctx();

    for (std::uint16_t i = 0U; i < static_cast<std::uint16_t>(k_bench_udp_payload); i++)
    {
        b.payload[i] = static_cast<uint8_t>(i & 0xFFU);
    }
}

void net_bench_reset_stat(std::uint32_t now)
{
    net_bench_ctx_t &b = net_bench_ctx();

    b.stat_ms = now;
    b.stat_due_ms = now + k_bench_stat_period_ms;
    b.stat_tx_bytes = b.tx_bytes;
    b.stat_rx_bytes = b.rx_bytes;
    b.stat_tx_pkts = b.tx_pkts;
    b.stat_rx_pkts = b.rx_pkts;
}

/** @brief 按场景启动服务；失败置 5s 重试。 */
void net_bench_start(void)
{
    const std::uint32_t now = hal_tick_ms_c();
    bool ok = true;
    const uint8_t dip = dev::DipSwitch::instance().mode();
    net_bench_ctx_t &b = net_bench_ctx();

    IP_ADDR4(&b.peer, k_peer_ip0, k_peer_ip1, k_peer_ip2, k_peer_ip3);
    net_bench_payload_fill();
    net_bench_reset_stat(now);
    b.retry_due_ms = 0U;

    hal::Log::write(hal::Log::Level::Info, "nettest", "bench %u start (dip raw %u ignored)",
                    (unsigned)APP_NET_TEST_BENCH, (unsigned)dip);

    switch (APP_NET_TEST_BENCH)
    {
    case k_bench_tcp_tx:
        ok = net_bench_start_tcp(net_bench_tcp_flood_accept);
        if (ok)
        {
            hal::Log::write(hal::Log::Level::Info, "nettest", "tcp tx flood :%u, wait peer", (unsigned)k_tcp_port);
        }
        break;
    case k_bench_tcp_echo:
        ok = net_bench_start_tcp(net_bench_tcp_echo_accept);
        if (ok)
        {
            hal::Log::write(hal::Log::Level::Info, "nettest", "tcp echo :%u, wait peer", (unsigned)k_tcp_port);
        }
        break;
    case k_bench_udp_tx:
        ok = net_bench_start_udp(false);
        if (ok)
        {
            hal::Log::write(hal::Log::Level::Info, "nettest", "udp tx %u B x%u/poll -> %u.%u.%u.%u:%u",
                            (unsigned)k_bench_udp_payload, (unsigned)k_bench_udp_burst, (unsigned)k_peer_ip0,
                            (unsigned)k_peer_ip1, (unsigned)k_peer_ip2, (unsigned)k_peer_ip3,
                            (unsigned)k_udp_port);
        }
        break;
    case k_bench_udp_echo:
        ok = net_bench_start_udp(true);
        if (ok)
        {
            hal::Log::write(hal::Log::Level::Info, "nettest", "udp echo :%u", (unsigned)k_udp_port);
        }
        break;
    case k_bench_tcp_storm:
        ok = net_bench_start_tcp(net_bench_tcp_storm_accept);
        if (ok)
        {
            hal::Log::write(hal::Log::Level::Info, "nettest", "tcp storm :%u, close on accept", (unsigned)k_tcp_port);
        }
        break;
    default:
        ok = false;
        break;
    }

    if (!ok)
    {
        hal::Log::write(hal::Log::Level::Err, "nettest", "bench %u start failed, retry in %u ms",
                        (unsigned)APP_NET_TEST_BENCH, (unsigned)k_bench_retry_period_ms);
        b.retry_due_ms = now + k_bench_retry_period_ms;
    }
}

/** @brief 停止全部服务（释放 PCB 与挂起 pbuf），用于启动失败重试前清理。 */
void net_bench_stop(void)
{
    net_bench_ctx_t &b = net_bench_ctx();

    net_bench_tcp_close("stop");

    if (b.tcp_listen != nullptr)
    {
        (void)tcp_close(b.tcp_listen);
        b.tcp_listen = nullptr;
    }
    if (b.udp != nullptr)
    {
        udp_remove(b.udp);
        b.udp = nullptr;
    }
}

void net_bench_log_stat(std::uint32_t now)
{
    net_bench_ctx_t &b = net_bench_ctx();
    std::uint32_t elapsed = now - b.stat_ms;
    const std::uint32_t dtx = b.tx_bytes - b.stat_tx_bytes;
    const std::uint32_t drx = b.rx_bytes - b.stat_rx_bytes;
    const std::uint32_t dtxp = b.tx_pkts - b.stat_tx_pkts;
    const std::uint32_t drxp = b.rx_pkts - b.stat_rx_pkts;

    if (elapsed == 0U)
    {
        elapsed = 1U;
    }

    switch (APP_NET_TEST_BENCH)
    {
    case k_bench_tcp_tx:
        hal::Log::write(hal::Log::Level::Info, "nettest", "b1 tcp tx %lu KB/s tot %lu KB fail %lu",
                        (unsigned long)(dtx / elapsed), (unsigned long)(b.tx_bytes >> 10),
                        (unsigned long)b.tx_fail);
        break;
    case k_bench_tcp_echo:
        hal::Log::write(hal::Log::Level::Info, "nettest", "b2 tcp echo rx %lu tx %lu KB/s fail %lu",
                        (unsigned long)(drx / elapsed), (unsigned long)(dtx / elapsed), (unsigned long)b.tx_fail);
        break;
    case k_bench_udp_tx:
        hal::Log::write(hal::Log::Level::Info, "nettest", "b3 udp tx %lu pkt/s %lu KB/s fail %lu",
                        (unsigned long)((dtxp * 1000U) / elapsed), (unsigned long)(dtx / elapsed),
                        (unsigned long)b.tx_fail);
        break;
    case k_bench_udp_echo:
        hal::Log::write(hal::Log::Level::Info, "nettest", "b4 udp echo rx %lu tx %lu pkt/s fail %lu",
                        (unsigned long)((drxp * 1000U) / elapsed), (unsigned long)((dtxp * 1000U) / elapsed),
                        (unsigned long)b.tx_fail);
        break;
    case k_bench_tcp_storm:
    {
        const std::uint32_t gap_avg = (b.gap_cnt == 0U) ? 0U : (b.gap_sum_ms / b.gap_cnt);

        hal::Log::write(hal::Log::Level::Info, "nettest", "b5 accept %lu fail %lu gap avg %lu max %lu ms",
                        (unsigned long)b.accept_ok, (unsigned long)b.accept_fail, (unsigned long)gap_avg,
                        (unsigned long)b.gap_max_ms);
        b.gap_sum_ms = 0U;
        b.gap_max_ms = 0U;
        b.gap_cnt = 0U;
        break;
    }
    default:
        break;
    }

    b.stat_ms = now;
    b.stat_tx_bytes = b.tx_bytes;
    b.stat_rx_bytes = b.rx_bytes;
    b.stat_tx_pkts = b.tx_pkts;
    b.stat_rx_pkts = b.rx_pkts;
}

#endif /* APP_NET_TEST_BENCH */
