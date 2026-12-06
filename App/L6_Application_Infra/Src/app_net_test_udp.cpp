/**
 * @file    app_net_test_udp.cpp
 * @brief   UDP 测试 app：正常形态自包含类（10ms 计数发送）+ 压测 UDP 两场景（BENCH 构建）
 *
 * 注册表形态（契约册 §5.8/§5.8.1）：正常形态为独立测试 app——状态为类成员、
 * 方法为类方法，静态 trampoline 面向上注册表条目；不调用其它 app 文件。
 * 排除本文件 = 构建时从 excludeList 移除，注册表自动缺员，业务零改动。
 */

#include "app_test_registry.hpp"

#include "app_net_test_internal.h"
#include "hal_log.hpp"

#if (APP_NET_TEST_BENCH) == 0

/* ==========================================================================
 * 正常形态：UDP 发送 app（192.168.114.27:10011，10ms 计数报文，自包含类）
 * ========================================================================== */

namespace
{

class UdpTestApp final
{
  public:
    static UdpTestApp &instance()
    {
        static UdpTestApp s_app;

        return s_app;
    }

    /* 注册表条目面（静态 trampoline） */
    static void set_mode(std::uint8_t mode);
    static void stop(void);
    static void poll(void);

  private:
    UdpTestApp() = default;

    void set_mode_();
    void stop_();
    void poll_();
    bool start_();
    void tick_();

    struct udp_pcb *udp_{nullptr}; /**< UDP PCB；未启用为 NULL */
    ip_addr_t peer_{};             /**< 固定对端 192.168.114.27 */
    std::uint32_t seq_{0U};        /**< 报文序号，从 0 开始递增 */
    std::uint32_t tx_ok_{0U};      /**< 已发送条数 */
    std::uint32_t tx_fail_{0U};    /**< 发送失败条数（缓冲不足、ARP 未解析等） */
    std::uint32_t next_due_ms_{0U};  /**< 下一帧发送时刻（tick 绝对值） */
    std::uint32_t stat_due_ms_{0U};  /**< 下一统计日志时刻 */
    std::uint32_t retry_due_ms_{0U}; /**< 启动失败重试时刻；0 表示无待重试 */
};

void UdpTestApp::set_mode(std::uint8_t mode)
{
    instance().set_mode_();
    (void)mode; /* 驱动只在 kind 匹配时下发 */
}

void UdpTestApp::stop(void)
{
    instance().stop_();
}

void UdpTestApp::poll(void)
{
    instance().poll_();
}

bool UdpTestApp::start_()
{
    struct udp_pcb *pcb = udp_new();
    err_t err = ERR_OK;

    if (pcb == nullptr)
    {
        hal::Log::write(hal::Log::Level::Err, "nettest", "udp_new failed");
        return false;
    }

    /* 本地端口 0 = 由 lwIP 分配临时端口，避免占用 IAP 的 10011 */
    err = udp_bind(pcb, IP_ANY_TYPE, 0);
    if (err != ERR_OK)
    {
        udp_remove(pcb);
        hal::Log::write(hal::Log::Level::Err, "nettest", "udp bind failed %d", (int)err);
        return false;
    }

    udp_ = pcb;

    hal::Log::write(hal::Log::Level::Info, "nettest", "udp send %u.%u.%u.%u:%u every %u ms",
                    (unsigned)k_peer_ip0, (unsigned)k_peer_ip1, (unsigned)k_peer_ip2, (unsigned)k_peer_ip3,
                    (unsigned)k_udp_port, (unsigned)k_period_ms);

    return true;
}

/** @brief 停止本 app：删除 UDP PCB。 */
void UdpTestApp::stop_()
{
    if (udp_ != nullptr)
    {
        udp_remove(udp_);
        udp_ = nullptr;
    }
}

/** @brief 驱动下发：启动 UDP 发送测试（失败置 5s 重试）。 */
void UdpTestApp::set_mode_()
{
    const std::uint32_t now = hal_tick_ms_c();
    bool ok;

    stop_();

    seq_ = 0U;
    tx_ok_ = 0U;
    tx_fail_ = 0U;
    retry_due_ms_ = 0U;
    IP_ADDR4(&peer_, k_peer_ip0, k_peer_ip1, k_peer_ip2, k_peer_ip3);

    ok = start_();
    if (!ok)
    {
        retry_due_ms_ = now + k_retry_period_ms;
    }

    next_due_ms_ = now + k_period_ms;
    stat_due_ms_ = now + k_stat_period_ms;
}

/** @brief UDP 节拍：组装一帧计数报文发往 192.168.114.27:10011。 */
void UdpTestApp::tick_()
{
    char payload[k_payload_max];
    std::uint16_t len = 0U;
    struct pbuf *p = nullptr;
    err_t err = ERR_OK;

    if (udp_ == nullptr)
    {
        return;
    }

    len = net_test_payload(payload, "UDP seq=", seq_);
    p = pbuf_alloc(PBUF_TRANSPORT, len, PBUF_RAM);
    if (p == nullptr)
    {
        tx_fail_++;
        return;
    }
    (void)pbuf_take(p, payload, len);
    err = udp_sendto(udp_, p, &peer_, static_cast<u16_t>(k_udp_port));
    pbuf_free(p);

    if (err == ERR_OK)
    {
        if ((tx_ok_ == 0U) && (tx_fail_ != 0U))
        {
            /* ARP 未解析阶段会连续失败；首帧成功说明对端 MAC 已入表 */
            hal::Log::write(hal::Log::Level::Info, "nettest", "udp first send ok after %lu retries",
                            (unsigned long)tx_fail_);
        }
        seq_++;
        tx_ok_++;
    }
    else
    {
        tx_fail_++;
        if ((tx_fail_ == 1U) || ((tx_fail_ % k_fail_log_every) == 0U))
        {
            hal::Log::write(hal::Log::Level::Warn, "nettest", "udp send fail %d, fails %lu", (int)err,
                            (unsigned long)tx_fail_);
        }
    }
}

/** @brief 驱动节拍：启动失败 5s 重试、10ms 发送节拍、10s 统计。 */
void UdpTestApp::poll_()
{
    std::uint32_t now = 0U;

    now = hal_tick_ms_c();

    if ((udp_ == nullptr) && (retry_due_ms_ != 0U) &&
        (static_cast<std::int32_t>(now - retry_due_ms_) >= 0))
    {
        set_mode_();
        return;
    }

    if (static_cast<std::int32_t>(now - next_due_ms_) < 0)
    {
        return;
    }

    tick_();

    next_due_ms_ += k_period_ms;
    if (static_cast<std::int32_t>(now - next_due_ms_) >= 0)
    {
        /* 落后 ≥1 个周期（日志/Flash 操作等长耗时）：重新对齐，禁止补发风暴 */
        next_due_ms_ = now + k_period_ms;
    }

    if (static_cast<std::int32_t>(now - stat_due_ms_) >= 0)
    {
        hal::Log::write(hal::Log::Level::Info, "nettest", "%s tx %lu fail %lu seq %lu",
                        net_test_kind_name(NetTestKind::Udp), (unsigned long)tx_ok_, (unsigned long)tx_fail_,
                        (unsigned long)seq_);
        stat_due_ms_ = now + k_stat_period_ms;
    }
}

} // namespace

APP_TEST_REGISTER(net_udp, app::TestKind::NetUdp, nullptr, UdpTestApp::set_mode, UdpTestApp::stop,
                  UdpTestApp::poll, nullptr);

#else /* APP_NET_TEST_BENCH != 0 */

/* ==========================================================================
 * 压测形态：UDP 两场景（洪泛 / 回显；与 app_net_test.cpp 编排配合）
 * ========================================================================== */

bool net_bench_start_udp(bool echo)
{
    struct udp_pcb *pcb = udp_new();
    err_t err = ERR_OK;
    net_bench_ctx_t &b = net_bench_ctx();

    if (pcb == nullptr)
    {
        hal::Log::write(hal::Log::Level::Err, "nettest", "udp_new failed");
        return false;
    }

    err = udp_bind(pcb, IP_ANY_TYPE, static_cast<u16_t>(echo ? k_udp_port : 0U));
    if (err != ERR_OK)
    {
        udp_remove(pcb);
        hal::Log::write(hal::Log::Level::Err, "nettest", "udp bind %u failed %d",
                        (unsigned)(echo ? k_udp_port : 0U), (int)err);
        return false;
    }

    if (echo)
    {
        udp_recv(pcb, net_bench_udp_echo_recv, nullptr);
    }

    b.udp = pcb;
    return true;
}

/* ------------------------------- UDP 洪泛 -------------------------------- */

/** @brief 每轮 poll 突发若干个 1400B 数据报，直到描述符/内存不足。 */
void net_bench_udp_flood_tick(void)
{
    std::uint32_t i = 0U;
    net_bench_ctx_t &b = net_bench_ctx();

    if (b.udp == nullptr)
    {
        return;
    }

    for (i = 0U; i < k_bench_udp_burst; i++)
    {
        struct pbuf *p = nullptr;
        err_t err;

        net_bench_put_seq(b.seq);
        p = pbuf_alloc(PBUF_TRANSPORT, static_cast<u16_t>(k_bench_udp_payload), PBUF_RAM);
        if (p == nullptr)
        {
            b.tx_fail++;
            break;
        }
        (void)pbuf_take(p, b.payload, static_cast<u16_t>(k_bench_udp_payload));
        err = udp_sendto(b.udp, p, &b.peer, static_cast<u16_t>(k_udp_port));
        pbuf_free(p);

        if (err != ERR_OK)
        {
            b.tx_fail++;
            break;
        }
        b.seq++;
        b.tx_pkts++;
        b.tx_bytes += k_bench_udp_payload;
    }
}

/* -------------------------------- UDP 回显 -------------------------------- */

void net_bench_udp_echo_recv(void *arg, struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *addr, u16_t port)
{
    net_bench_ctx_t &b = net_bench_ctx();

    (void)arg;

    if (p == nullptr)
    {
        return;
    }

    b.rx_pkts++;
    b.rx_bytes += p->tot_len;

    if (udp_sendto(pcb, p, addr, port) == ERR_OK)
    {
        b.tx_pkts++;
        b.tx_bytes += p->tot_len;
    }
    else
    {
        b.tx_fail++;
    }

    pbuf_free(p);
}

#endif /* APP_NET_TEST_BENCH */
