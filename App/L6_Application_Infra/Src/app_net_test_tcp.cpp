/**
 * @file    app_net_test_tcp.cpp
 * @brief   TCP 测试 app：正常形态自包含类（10ms 计数服务端）+ 压测 TCP 三场景（BENCH 构建）
 *
 * 注册表形态（契约册 §5.8/§5.8.1）：正常形态为独立测试 app——状态为类成员、
 * 方法为类方法，静态 trampoline 面向上注册表条目（lwIP C 回调经静态成员转发，
 * 边界收一处，契约 §4.1 约束③ 口径的刻意 seam）；不调用其它 app 文件。
 * 排除本文件 = 构建时从 excludeList 移除，注册表自动缺员，业务零改动。
 */

#include "app_test_registry.hpp"

#include "app_net_test_internal.h"
#include "hal_log.hpp"

#if (APP_NET_TEST_BENCH) == 0

/* ==========================================================================
 * 正常形态：TCP 服务端 app（监听 9528，10ms 计数报文，自包含类）
 * ========================================================================== */

namespace
{

class TcpTestApp final
{
  public:
    static TcpTestApp &instance()
    {
        static TcpTestApp s_app;

        return s_app;
    }

    /* 注册表条目面（静态 trampoline） */
    static void set_mode(std::uint8_t mode);
    static void stop(void);
    static void poll(void);

  private:
    TcpTestApp() = default;

    void set_mode_();
    void stop_();
    void poll_();
    bool start_();
    void tick_();
    void close_conn_(const char *why);

    /* lwIP C 回调（静态成员转发，arg = 实例指针；边界收此处） */
    static err_t accept_(void *arg, struct tcp_pcb *newpcb, err_t err);
    static err_t recv_(void *arg, struct tcp_pcb *tpcb, struct pbuf *p, err_t err);
    static void err_(void *arg, err_t err);

    struct tcp_pcb *listen_{nullptr}; /**< 监听 PCB；未监听为 NULL */
    struct tcp_pcb *conn_{nullptr};   /**< 已建连接 PCB；无连接为 NULL */
    ip_addr_t peer_{};                /**< 固定对端 192.168.114.27 */
    std::uint32_t seq_{0U};           /**< 报文序号，从 0 开始递增 */
    std::uint32_t tx_ok_{0U};         /**< 已入队条数 */
    std::uint32_t tx_fail_{0U};       /**< 发送失败条数（缓冲不足等） */
    std::uint32_t next_due_ms_{0U};   /**< 下一帧发送时刻（tick 绝对值） */
    std::uint32_t stat_due_ms_{0U};   /**< 下一统计日志时刻 */
    std::uint32_t retry_due_ms_{0U};  /**< 启动失败重试时刻；0 表示无待重试 */
};

void TcpTestApp::set_mode(std::uint8_t mode)
{
    instance().set_mode_();
    (void)mode; /* 驱动只在 kind 匹配时下发 */
}

void TcpTestApp::stop(void)
{
    instance().stop_();
}

void TcpTestApp::poll(void)
{
    instance().poll_();
}

/** @brief 断开并释放 TCP 连接（RST，立即回收 PCB；不走 FIN_WAIT）。 */
void TcpTestApp::close_conn_(const char *why)
{
    if (conn_ == nullptr)
    {
        return;
    }

    tcp_arg(conn_, nullptr);
    tcp_recv(conn_, nullptr);
    tcp_err(conn_, nullptr);
    (void)tcp_abort(conn_);
    conn_ = nullptr;

    hal::Log::write(hal::Log::Level::Info, "nettest", "tcp conn closed (%s), tx %lu", why,
                    (unsigned long)tx_ok_);
}

/**
 * @brief TCP 连接建立：记录对端并挂接收发回调。
 * @note  单连接策略：已有连接时先断开旧连接；回调运行在 svc::Net::poll 上下文。
 */
err_t TcpTestApp::accept_(void *arg, struct tcp_pcb *newpcb, err_t err)
{
    TcpTestApp *self = static_cast<TcpTestApp *>(arg);
    bool match;

    if ((newpcb == nullptr) || (err != ERR_OK))
    {
        hal::Log::write(hal::Log::Level::Warn, "nettest", "tcp accept failed %d", (int)err);
        return ERR_MEM; /* 拒绝接入（lwIP 回 RST），不保留半开连接 */
    }

    self->close_conn_("replaced");

    self->conn_ = newpcb;
    tcp_arg(newpcb, self);
    tcp_recv(newpcb, TcpTestApp::recv_);
    tcp_err(newpcb, TcpTestApp::err_);
    tcp_nagle_disable(newpcb); /* 关闭 Nagle，保证 10ms 小报文即时出队 */
    self->seq_ = 0U;
    self->tx_ok_ = 0U;
    self->tx_fail_ = 0U;

    match = ip4_addr_cmp(ip_2_ip4(&newpcb->remote_ip), ip_2_ip4(&self->peer_));
    hal::Log::write(
        hal::Log::Level::Info, "nettest", "tcp peer %u.%u.%u.%u:%u %s",
        (unsigned)ip4_addr1(ip_2_ip4(&newpcb->remote_ip)), (unsigned)ip4_addr2(ip_2_ip4(&newpcb->remote_ip)),
        (unsigned)ip4_addr3(ip_2_ip4(&newpcb->remote_ip)), (unsigned)ip4_addr4(ip_2_ip4(&newpcb->remote_ip)),
        (unsigned)newpcb->remote_port, match ? "(expected)" : "(unexpected, accepted)");

    return ERR_OK;
}

/** @brief 收到对端数据：只回收窗口，不解析（测试模块不应答业务帧）。 */
err_t TcpTestApp::recv_(void *arg, struct tcp_pcb *tpcb, struct pbuf *p, err_t err)
{
    TcpTestApp *self = static_cast<TcpTestApp *>(arg);

    if (p == nullptr)
    {
        /* 对端 FIN：本端被动关闭，先摘回调再释放 */
        self->conn_ = nullptr;
        tcp_arg(tpcb, nullptr);
        tcp_recv(tpcb, nullptr);
        tcp_err(tpcb, nullptr);
        if (tcp_close(tpcb) != ERR_OK)
        {
            (void)tcp_abort(tpcb);
        }
        hal::Log::write(hal::Log::Level::Info, "nettest", "tcp peer closed, tx %lu",
                        (unsigned long)self->tx_ok_);
        return ERR_OK;
    }

    if (err != ERR_OK)
    {
        pbuf_free(p);
        return ERR_OK; /* 回调只做回收；错误由 lwIP 的连接状态机处理 */
    }

    tcp_recved(tpcb, p->tot_len);
    pbuf_free(p);

    return ERR_OK;
}

/** @brief 连接异常中止：lwIP 已释放 PCB，这里只清引用并记录错误码。 */
void TcpTestApp::err_(void *arg, err_t err)
{
    TcpTestApp *self = static_cast<TcpTestApp *>(arg);

    self->conn_ = nullptr;
    hal::Log::write(hal::Log::Level::Warn, "nettest", "tcp aborted %d, tx %lu", (int)err,
                    (unsigned long)self->tx_ok_);
}

bool TcpTestApp::start_()
{
    struct tcp_pcb *pcb = tcp_new();
    struct tcp_pcb *listen = nullptr;
    err_t err = ERR_OK;

    if (pcb == nullptr)
    {
        hal::Log::write(hal::Log::Level::Err, "nettest", "tcp_new failed");
        return false;
    }

    err = tcp_bind(pcb, IP_ANY_TYPE, static_cast<u16_t>(k_tcp_port));
    if (err != ERR_OK)
    {
        (void)tcp_close(pcb);
        hal::Log::write(hal::Log::Level::Err, "nettest", "tcp bind %u failed %d", (unsigned)k_tcp_port, (int)err);
        return false;
    }

    listen = tcp_listen(pcb);
    if (listen == nullptr)
    {
        (void)tcp_close(pcb); /* listen 失败不接管原 pcb */
        hal::Log::write(hal::Log::Level::Err, "nettest", "tcp listen failed");
        return false;
    }

    tcp_accept(listen, TcpTestApp::accept_);
    listen_ = listen;

    hal::Log::write(hal::Log::Level::Info, "nettest", "tcp listen :%u, expect peer %u.%u.%u.%u",
                    (unsigned)k_tcp_port, (unsigned)k_peer_ip0, (unsigned)k_peer_ip1, (unsigned)k_peer_ip2,
                    (unsigned)k_peer_ip3);

    return true;
}

/** @brief 停止本 app：断开连接、关闭监听。 */
void TcpTestApp::stop_()
{
    close_conn_("stop");

    if (listen_ != nullptr)
    {
        (void)tcp_close(listen_);
        listen_ = nullptr;
    }
}

/** @brief 驱动下发：启动 TCP 服务端测试（失败置 5s 重试）。 */
void TcpTestApp::set_mode_()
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

/** @brief TCP 节拍：已连接时写入一帧计数报文并立即输出。 */
void TcpTestApp::tick_()
{
    char payload[k_payload_max];
    std::uint16_t len = 0U;
    err_t err = ERR_OK;

    if (conn_ == nullptr)
    {
        return;
    }
    if (!svc_net_link_up_c())
    {
        close_conn_("link down");
        return;
    }

    len = net_test_payload(payload, "TCP seq=", seq_);
    if (tcp_sndbuf(conn_) < len)
    {
        tx_fail_++;
        return;
    }

    err = tcp_write(conn_, payload, len, TCP_WRITE_FLAG_COPY);
    if (err != ERR_OK)
    {
        tx_fail_++; /* 堆/段不足：下一节拍重试同一序号 */
        return;
    }

    seq_++;
    tx_ok_++;
    (void)tcp_output(conn_); /* 已入队；ERR_MEM 由 ACK/tcp_tmr 续发 */
}

/** @brief 驱动节拍：启动失败 5s 重试、10ms 发送节拍、10s 统计。 */
void TcpTestApp::poll_()
{
    std::uint32_t now = 0U;

    now = hal_tick_ms_c();

    if ((listen_ == nullptr) && (retry_due_ms_ != 0U) &&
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
                        net_test_kind_name(NetTestKind::Tcp), (unsigned long)tx_ok_, (unsigned long)tx_fail_,
                        (unsigned long)seq_);
        stat_due_ms_ = now + k_stat_period_ms;
    }
}

} // namespace

APP_TEST_REGISTER(net_tcp, app::TestKind::NetTcp, nullptr, TcpTestApp::set_mode, TcpTestApp::stop,
                  TcpTestApp::poll, nullptr);

#else /* APP_NET_TEST_BENCH != 0 */

/* ==========================================================================
 * 压测形态：TCP 三场景（洪泛 / 回显 / 连接风暴；与 app_net_test.cpp 编排配合）
 * ========================================================================== */

namespace
{

void net_bench_tcp_close_impl(const char *why)
{
    net_bench_ctx_t &b = net_bench_ctx();

    if (b.tcp_conn == nullptr)
    {
        return;
    }

    tcp_arg(b.tcp_conn, nullptr);
    tcp_recv(b.tcp_conn, nullptr);
    tcp_err(b.tcp_conn, nullptr);
    (void)tcp_abort(b.tcp_conn);
    b.tcp_conn = nullptr;

    if (b.echo_pending != nullptr)
    {
        pbuf_free(b.echo_pending);
        b.echo_pending = nullptr;
    }

    hal::Log::write(hal::Log::Level::Info, "nettest", "conn closed (%s)", why);
}

} // namespace

void net_bench_tcp_close(const char *why)
{
    net_bench_tcp_close_impl(why);
}

/* ------------------------------ TCP 发送洪泛 ------------------------------ */

/** @brief 洪泛连接只回收对端数据，不发业务响应。 */
err_t net_bench_tcp_flood_recv(void *arg, struct tcp_pcb *tpcb, struct pbuf *p, err_t err)
{
    net_bench_ctx_t &b = net_bench_ctx();

    (void)arg;

    if (p == nullptr)
    {
        net_bench_tcp_close("peer fin");
        return ERR_OK;
    }
    if (err == ERR_OK)
    {
        b.rx_bytes += p->tot_len;
        b.rx_pkts++;
        tcp_recved(tpcb, p->tot_len);
    }
    pbuf_free(p);
    return ERR_OK;
}

void net_bench_tcp_err(void *arg, err_t err)
{
    net_bench_ctx_t &b = net_bench_ctx();

    (void)arg;

    b.tcp_conn = nullptr;
    if (b.echo_pending != nullptr)
    {
        pbuf_free(b.echo_pending);
        b.echo_pending = nullptr;
    }
    hal::Log::write(hal::Log::Level::Warn, "nettest", "tcp aborted %d tx %lu", (int)err,
                    (unsigned long)(b.tx_bytes >> 10));
}

err_t net_bench_tcp_flood_accept(void *arg, struct tcp_pcb *newpcb, err_t err)
{
    net_bench_ctx_t &b = net_bench_ctx();

    (void)arg;

    if ((newpcb == nullptr) || (err != ERR_OK))
    {
        return ERR_MEM;
    }

    net_bench_tcp_close("replaced");

    b.tcp_conn = newpcb;
    b.seq = 0U;
    b.tx_bytes = 0U;
    b.tx_pkts = 0U;
    b.tx_fail = 0U;
    b.rx_bytes = 0U;
    b.rx_pkts = 0U;
    tcp_arg(newpcb, nullptr);
    tcp_recv(newpcb, net_bench_tcp_flood_recv);
    tcp_err(newpcb, net_bench_tcp_err);
    tcp_nagle_disable(newpcb);
    net_bench_reset_stat(hal_tick_ms_c());

    hal::Log::write(hal::Log::Level::Info, "nettest", "flood peer %u.%u.%u.%u:%u",
                    (unsigned)ip4_addr1(ip_2_ip4(&newpcb->remote_ip)),
                    (unsigned)ip4_addr2(ip_2_ip4(&newpcb->remote_ip)),
                    (unsigned)ip4_addr3(ip_2_ip4(&newpcb->remote_ip)),
                    (unsigned)ip4_addr4(ip_2_ip4(&newpcb->remote_ip)), (unsigned)newpcb->remote_port);

    return ERR_OK;
}

/** @brief 每轮 poll 尽量写满 sndbuf；tcp_output 只调一次（lwIP 自行切段）。 */
void net_bench_tcp_flood_tick(std::uint32_t now)
{
    std::uint32_t budget = k_bench_tcp_burst;
    net_bench_ctx_t &b = net_bench_ctx();

    (void)now;

    if (b.tcp_conn == nullptr)
    {
        return;
    }
    if (!svc_net_link_up_c())
    {
        net_bench_tcp_close("link down");
        return;
    }

    while (budget > 0U)
    {
        if (tcp_sndbuf(b.tcp_conn) < static_cast<u16_t>(k_bench_tcp_chunk))
        {
            break;
        }
        if (tcp_write(b.tcp_conn, b.payload, static_cast<u16_t>(k_bench_tcp_chunk), TCP_WRITE_FLAG_COPY) != ERR_OK)
        {
            b.tx_fail++;
            break;
        }
        b.tx_bytes += k_bench_tcp_chunk;
        b.tx_pkts++;
        budget--;
    }

    (void)tcp_output(b.tcp_conn);
}

/* -------------------------------- TCP 回显 -------------------------------- */

/**
 * @brief 把挂起的回显数据尽量写回；每写成功一个 pbuf 节点才 tcp_recved。
 * @note  tcp_sndbuf 不足时保留剩余链，等下一次 poll 继续（背压经接收窗口传递）。
 */
void net_bench_tcp_echo_flush(struct tcp_pcb *pcb)
{
    net_bench_ctx_t &b = net_bench_ctx();

    while (b.echo_pending != nullptr)
    {
        struct pbuf *head = b.echo_pending;
        err_t werr;

        if (tcp_sndbuf(pcb) < head->len)
        {
            break;
        }
        werr = tcp_write(pcb, head->payload, head->len, TCP_WRITE_FLAG_COPY);
        if (werr != ERR_OK)
        {
            b.tx_fail++;
            break;
        }

        b.tx_bytes += head->len;
        b.tx_pkts++;
        tcp_recved(pcb, head->len);

        /* 手动摘除链头：pbuf_dechain() 会 pbuf_free() 剩余链（引用计数），
           在“只消费头部、其余留待下次”的用法下会把整条链释放掉，不能用。 */
        {
            struct pbuf *rest = head->next;

            head->next = nullptr;
            head->tot_len = head->len;
            b.echo_pending = rest;
            pbuf_free(head);
        }
    }

    (void)tcp_output(pcb);
}

err_t net_bench_tcp_echo_recv(void *arg, struct tcp_pcb *tpcb, struct pbuf *p, err_t err)
{
    net_bench_ctx_t &b = net_bench_ctx();

    (void)arg;

    if (p == nullptr)
    {
        net_bench_tcp_close("peer fin");
        return ERR_OK;
    }
    if (err != ERR_OK)
    {
        pbuf_free(p);
        return ERR_OK;
    }

    b.rx_bytes += p->tot_len;
    b.rx_pkts++;

    /* 挂到待回写链尾（同一连接只保留一条链，顺序天然不乱） */
    if (b.echo_pending == nullptr)
    {
        b.echo_pending = p;
    }
    else
    {
        pbuf_cat(b.echo_pending, p);
    }

    net_bench_tcp_echo_flush(tpcb);

    return ERR_OK;
}

err_t net_bench_tcp_echo_accept(void *arg, struct tcp_pcb *newpcb, err_t err)
{
    net_bench_ctx_t &b = net_bench_ctx();

    (void)arg;

    if ((newpcb == nullptr) || (err != ERR_OK))
    {
        return ERR_MEM;
    }

    net_bench_tcp_close("replaced");

    b.tcp_conn = newpcb;
    b.tx_bytes = 0U;
    b.tx_pkts = 0U;
    b.tx_fail = 0U;
    b.rx_bytes = 0U;
    b.rx_pkts = 0U;
    b.echo_pending = nullptr;
    tcp_arg(newpcb, nullptr);
    tcp_recv(newpcb, net_bench_tcp_echo_recv);
    tcp_err(newpcb, net_bench_tcp_err);
    tcp_nagle_disable(newpcb);
    net_bench_reset_stat(hal_tick_ms_c());

    hal::Log::write(
        hal::Log::Level::Info, "nettest", "echo peer %u.%u.%u.%u:%u",
        (unsigned)ip4_addr1(ip_2_ip4(&newpcb->remote_ip)), (unsigned)ip4_addr2(ip_2_ip4(&newpcb->remote_ip)),
        (unsigned)ip4_addr3(ip_2_ip4(&newpcb->remote_ip)), (unsigned)ip4_addr4(ip_2_ip4(&newpcb->remote_ip)),
        (unsigned)newpcb->remote_port);

    return ERR_OK;
}

/** @brief 回显节拍：上一轮因 sndbuf 不足没写完的数据在这里继续。 */
void net_bench_tcp_echo_tick(void)
{
    net_bench_ctx_t &b = net_bench_ctx();

    if (b.tcp_conn == nullptr)
    {
        return;
    }
    if (!svc_net_link_up_c())
    {
        net_bench_tcp_close("link down");
        return;
    }
    if (b.echo_pending != nullptr)
    {
        net_bench_tcp_echo_flush(b.tcp_conn);
    }
}

/* ------------------------------ 连接风暴 --------------------------------- */

err_t net_bench_tcp_storm_accept(void *arg, struct tcp_pcb *newpcb, err_t err)
{
    std::uint32_t now = 0U;
    net_bench_ctx_t &b = net_bench_ctx();

    (void)arg;

    if ((newpcb == nullptr) || (err != ERR_OK))
    {
        return ERR_MEM;
    }

    now = hal_tick_ms_c();
    b.accept_ok++;
    if (b.last_accept_ms != 0U)
    {
        std::uint32_t gap = now - b.last_accept_ms;

        b.gap_sum_ms += gap;
        b.gap_cnt++;
        if (gap > b.gap_max_ms)
        {
            b.gap_max_ms = gap;
        }
    }
    b.last_accept_ms = now;

    if (tcp_close(newpcb) != ERR_OK)
    {
        b.accept_fail++;
        (void)tcp_abort(newpcb);
    }

    return ERR_OK;
}

/* ------------------------------- 启动 ---------------------------------- */

bool net_bench_start_tcp(err_t (*accept_fn)(void *, struct tcp_pcb *, err_t))
{
    struct tcp_pcb *pcb = tcp_new();
    struct tcp_pcb *listen = nullptr;
    err_t err = ERR_OK;
    net_bench_ctx_t &b = net_bench_ctx();

    if (pcb == nullptr)
    {
        hal::Log::write(hal::Log::Level::Err, "nettest", "tcp_new failed");
        return false;
    }

    err = tcp_bind(pcb, IP_ANY_TYPE, static_cast<u16_t>(k_tcp_port));
    if (err != ERR_OK)
    {
        (void)tcp_close(pcb);
        hal::Log::write(hal::Log::Level::Err, "nettest", "tcp bind %u failed %d", (unsigned)k_tcp_port, (int)err);
        return false;
    }

    listen = tcp_listen(pcb);
    if (listen == nullptr)
    {
        (void)tcp_close(pcb);
        hal::Log::write(hal::Log::Level::Err, "nettest", "tcp listen failed");
        return false;
    }

    tcp_accept(listen, accept_fn);
    b.tcp_listen = listen;
    return true;
}

#endif /* APP_NET_TEST_BENCH */
