/**
 * @file    app_net_test.cpp
 * @brief   模式选择的以太网 TCP/UDP 链路测试实现（NO_SYS=1 raw API）
 *
 * 契约见 app_net_test.h；本文件实现契约 ①②③④。
 * 两种构建形态（编译期二选一，默认 = 正常测试）：
 *   APP_NET_TEST_BENCH == 0  正常 10ms 计数测试（mode 由拨码或 MODE_OVERRIDE 决定）
 *   APP_NET_TEST_BENCH != 0  压测场景 1..5（忽略 mode，固定启动对应服务）
 * 注意：lwIP 的 err_t 与 Kernel err_code.h 的 err_t 不能同处一个编译单元，
 * 故本文件只用 hal_tick_ms_c()/svc_net_link_up_c() 的前置声明，不包含
 * hal_tick.hpp、svc_net.hpp（两处 C 桥声明分别见这两个头文件尾部）。
 * 详见 docs/②架构契约/②接口契约.md §6.4
 */

#include "app_net_test.h"

#include <stdbool.h>
#include <stddef.h>

#include "hal_log.hpp"
#include "lwip/ip_addr.h"
#include "lwip/pbuf.h"
#include "lwip/tcp.h"
#include "lwip/udp.h"

/* 与 hal_tick.hpp / svc_net.hpp 尾部 C 桥原型一致（避免包含这两个头引入冲突的 err_t） */
extern "C"
{
    extern "C" std::uint32_t hal_tick_ms_c(void);
    bool svc_net_link_up_c(void);
}

/** @brief 是否由编译期宏强制 mode（0xFF = 用下发 mode） */
#define NET_TEST_MODE_OVERRIDDEN ((APP_NET_TEST_MODE_OVERRIDE) <= (0xFU))

#if (APP_NET_TEST_BENCH) == 0

/* ==========================================================================
 * 正常形态：10ms 计数测试（mode 0=TCP，1=UDP，其它停止）
 * ========================================================================== */

static err_t net_test_tcp_recv(void *arg, struct tcp_pcb *tpcb, struct pbuf *p, err_t err);
static void net_test_tcp_err(void *arg, err_t err);
static void net_test_tcp_close_conn(const char *why);

#define NET_TEST_PAYLOAD_MAX     (24U)    /**< 计数报文最大字节数（"TCP seq=" + 8 位 + '\n'） */
#define NET_TEST_STAT_PERIOD_MS  (10000U) /**< 运行计数日志周期，毫秒 */
#define NET_TEST_RETRY_PERIOD_MS (5000U)  /**< 启动失败后的重试周期，毫秒 */
#define NET_TEST_FAIL_LOG_EVERY  (1000U)  /**< UDP 连续失败日志的抽样间隔，条 */

typedef enum
{
    NET_TEST_KIND_IDLE = 0, /**< 无测试（mode ≥ 2） */
    NET_TEST_KIND_TCP,      /**< TCP 服务端测试 */
    NET_TEST_KIND_UDP       /**< UDP 发送测试 */
} net_test_kind_t;

typedef struct
{
    uint8_t mode;               /**< 当前生效 mode，0..15 */
    net_test_kind_t kind;       /**< 当前生效的测试类型 */
    bool started;               /**< init 已执行 */
    struct tcp_pcb *tcp_listen; /**< 监听 PCB；未监听为 NULL */
    struct tcp_pcb *tcp_conn;   /**< 已建连接 PCB；无连接为 NULL */
    struct udp_pcb *udp;        /**< UDP PCB；未启用为 NULL */
    ip_addr_t peer;             /**< 固定对端 192.168.114.27 */
    uint32_t seq;               /**< 报文序号，从 0 开始递增 */
    uint32_t tx_ok;             /**< 已入队/已发送条数 */
    uint32_t tx_fail;           /**< 发送失败条数（缓冲不足、ARP 未解析等） */
    uint32_t next_due_ms;       /**< 下一帧发送时刻（tick 绝对值） */
    uint32_t stat_due_ms;       /**< 下一统计日志时刻 */
    uint32_t retry_due_ms;      /**< 启动失败重试时刻；0 表示无待重试 */
} app_net_test_ctx_t;

static app_net_test_ctx_t s_net_test = {
    .mode = 0xFFU,
    .kind = NET_TEST_KIND_IDLE,
    .started = false,
};

/** @brief 生成 "TCP seq=00000123\n" 形式的计数报文，返回字节数。 */
static uint16_t net_test_payload(char *buf, const char *prefix, uint32_t seq)
{
    uint16_t n = 0U;
    uint8_t i = 0U;
    char digits[8];

    while ((prefix[n] != '\0') && (n < (uint16_t)(NET_TEST_PAYLOAD_MAX - 10U)))
    {
        buf[n] = prefix[n];
        n++;
    }
    for (i = 0U; i < 8U; i++)
    {
        digits[7U - i] = (char)('0' + (char)(seq % 10U));
        seq /= 10U;
    }
    for (i = 0U; i < 8U; i++)
    {
        buf[n] = digits[i];
        n++;
    }
    buf[n] = '\n';

    return (uint16_t)(n + 1U);
}

static const char *net_test_kind_name(net_test_kind_t kind)
{
    if (kind == NET_TEST_KIND_TCP)
    {
        return "tcp";
    }
    if (kind == NET_TEST_KIND_UDP)
    {
        return "udp";
    }
    return "idle";
}

/** @brief 断开并释放 TCP 连接（RST，立即回收 PCB；不走 FIN_WAIT）。 */
static void net_test_tcp_close_conn(const char *why)
{
    if (s_net_test.tcp_conn == NULL)
    {
        return;
    }

    tcp_arg(s_net_test.tcp_conn, NULL);
    tcp_recv(s_net_test.tcp_conn, NULL);
    tcp_err(s_net_test.tcp_conn, NULL);
    (void)tcp_abort(s_net_test.tcp_conn);
    s_net_test.tcp_conn = NULL;

    hal::Log::write(hal::Log::Level::Info, "nettest", "tcp conn closed (%s), tx %lu", why,
                    (unsigned long)s_net_test.tx_ok);
}

/** @brief 停止当前测试：断开连接、关闭监听、删除 UDP PCB。 */
static void net_test_stop(void)
{
    net_test_tcp_close_conn("stop");

    if (s_net_test.tcp_listen != NULL)
    {
        (void)tcp_close(s_net_test.tcp_listen);
        s_net_test.tcp_listen = NULL;
    }
    if (s_net_test.udp != NULL)
    {
        udp_remove(s_net_test.udp);
        s_net_test.udp = NULL;
    }

    s_net_test.kind = NET_TEST_KIND_IDLE;
}

/**
 * @brief TCP 连接建立：记录对端并挂接收发回调。
 * @note  单连接策略：已有连接时先断开旧连接；回调运行在 svc::Net::poll 上下文。
 */
static err_t net_test_tcp_accept(void *arg, struct tcp_pcb *newpcb, err_t err)
{
    bool match = false;

    (void)arg;

    if ((newpcb == NULL) || (err != ERR_OK))
    {
        hal::Log::write(hal::Log::Level::Warn, "nettest", "tcp accept failed %d", (int)err);
        return ERR_MEM; /* 拒绝接入（lwIP 回 RST），不保留半开连接 */
    }

    net_test_tcp_close_conn("replaced");

    s_net_test.tcp_conn = newpcb;
    tcp_arg(newpcb, NULL);
    tcp_recv(newpcb, net_test_tcp_recv);
    tcp_err(newpcb, net_test_tcp_err);
    tcp_nagle_disable(newpcb); /* 关闭 Nagle，保证 10ms 小报文即时出队 */
    s_net_test.seq = 0U;
    s_net_test.tx_ok = 0U;
    s_net_test.tx_fail = 0U;

    match = ip4_addr_cmp(ip_2_ip4(&newpcb->remote_ip), ip_2_ip4(&s_net_test.peer));
    hal::Log::write(
        hal::Log::Level::Info, "nettest", "tcp peer %u.%u.%u.%u:%u %s",
        (unsigned)ip4_addr1(ip_2_ip4(&newpcb->remote_ip)), (unsigned)ip4_addr2(ip_2_ip4(&newpcb->remote_ip)),
        (unsigned)ip4_addr3(ip_2_ip4(&newpcb->remote_ip)), (unsigned)ip4_addr4(ip_2_ip4(&newpcb->remote_ip)),
        (unsigned)newpcb->remote_port, match ? "(expected)" : "(unexpected, accepted)");

    return ERR_OK;
}

/** @brief 收到对端数据：只回收窗口，不解析（测试模块不应答业务帧）。 */
static err_t net_test_tcp_recv(void *arg, struct tcp_pcb *tpcb, struct pbuf *p, err_t err)
{
    (void)arg;

    if (p == NULL)
    {
        /* 对端 FIN：本端被动关闭，先摘回调再释放 */
        s_net_test.tcp_conn = NULL;
        tcp_arg(tpcb, NULL);
        tcp_recv(tpcb, NULL);
        tcp_err(tpcb, NULL);
        if (tcp_close(tpcb) != ERR_OK)
        {
            (void)tcp_abort(tpcb);
        }
        hal::Log::write(hal::Log::Level::Info, "nettest", "tcp peer closed, tx %lu", (unsigned long)s_net_test.tx_ok);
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
static void net_test_tcp_err(void *arg, err_t err)
{
    (void)arg;

    s_net_test.tcp_conn = NULL;
    hal::Log::write(hal::Log::Level::Warn, "nettest", "tcp aborted %d, tx %lu", (int)err,
                    (unsigned long)s_net_test.tx_ok);
}

static bool net_test_start_tcp(void)
{
    struct tcp_pcb *pcb = tcp_new();
    struct tcp_pcb *listen = NULL;
    err_t err = ERR_OK;

    if (pcb == NULL)
    {
        hal::Log::write(hal::Log::Level::Err, "nettest", "tcp_new failed");
        return false;
    }

    err = tcp_bind(pcb, IP_ANY_TYPE, APP_NET_TEST_TCP_PORT);
    if (err != ERR_OK)
    {
        (void)tcp_close(pcb);
        hal::Log::write(hal::Log::Level::Err, "nettest", "tcp bind %u failed %d", (unsigned)APP_NET_TEST_TCP_PORT,
                        (int)err);
        return false;
    }

    listen = tcp_listen(pcb);
    if (listen == NULL)
    {
        (void)tcp_close(pcb); /* listen 失败不接管原 pcb */
        hal::Log::write(hal::Log::Level::Err, "nettest", "tcp listen failed");
        return false;
    }

    tcp_accept(listen, net_test_tcp_accept);
    s_net_test.tcp_listen = listen;
    s_net_test.kind = NET_TEST_KIND_TCP;

    hal::Log::write(hal::Log::Level::Info, "nettest", "tcp listen :%u, expect peer %u.%u.%u.%u",
                    (unsigned)APP_NET_TEST_TCP_PORT, (unsigned)APP_NET_TEST_PEER_IP0, (unsigned)APP_NET_TEST_PEER_IP1,
                    (unsigned)APP_NET_TEST_PEER_IP2, (unsigned)APP_NET_TEST_PEER_IP3);

    return true;
}

static bool net_test_start_udp(void)
{
    struct udp_pcb *pcb = udp_new();
    err_t err = ERR_OK;

    if (pcb == NULL)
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

    s_net_test.udp = pcb;
    s_net_test.kind = NET_TEST_KIND_UDP;

    hal::Log::write(hal::Log::Level::Info, "nettest", "udp send %u.%u.%u.%u:%u every %u ms",
                    (unsigned)APP_NET_TEST_PEER_IP0, (unsigned)APP_NET_TEST_PEER_IP1, (unsigned)APP_NET_TEST_PEER_IP2,
                    (unsigned)APP_NET_TEST_PEER_IP3, (unsigned)APP_NET_TEST_UDP_PORT, (unsigned)APP_NET_TEST_PERIOD_MS);

    return true;
}

/** @brief 按 mode 重建测试：先停旧测试，再启动新测试（mode ≥2 保持空闲）。 */
static void net_test_apply_mode(uint8_t mode)
{
    uint32_t now = hal_tick_ms_c();
    bool ok = true;

    net_test_stop();

    s_net_test.mode = mode;
    s_net_test.seq = 0U;
    s_net_test.tx_ok = 0U;
    s_net_test.tx_fail = 0U;
    s_net_test.retry_due_ms = 0U;
    IP_ADDR4(&s_net_test.peer, APP_NET_TEST_PEER_IP0, APP_NET_TEST_PEER_IP1, APP_NET_TEST_PEER_IP2,
             APP_NET_TEST_PEER_IP3);

    if (mode == 0U)
    {
        ok = net_test_start_tcp();
    }
    else if (mode == 1U)
    {
        ok = net_test_start_udp();
    }
    else
    {
        hal::Log::write(hal::Log::Level::Info, "nettest", "mode %u: test disabled (0=tcp, 1=udp)", (unsigned)mode);
        return;
    }

    if (!ok)
    {
        s_net_test.kind = NET_TEST_KIND_IDLE;
        s_net_test.retry_due_ms = now + NET_TEST_RETRY_PERIOD_MS;
    }

    s_net_test.next_due_ms = now + APP_NET_TEST_PERIOD_MS;
    s_net_test.stat_due_ms = now + NET_TEST_STAT_PERIOD_MS;
}

/** @brief TCP 节拍：已连接时写入一帧计数报文并立即输出。 */
static void net_test_tcp_tick(void)
{
    char payload[NET_TEST_PAYLOAD_MAX];
    uint16_t len = 0U;
    err_t err = ERR_OK;

    if (s_net_test.tcp_conn == NULL)
    {
        return;
    }
    if (!svc_net_link_up_c())
    {
        net_test_tcp_close_conn("link down");
        return;
    }

    len = net_test_payload(payload, "TCP seq=", s_net_test.seq);
    if (tcp_sndbuf(s_net_test.tcp_conn) < len)
    {
        s_net_test.tx_fail++;
        return;
    }

    err = tcp_write(s_net_test.tcp_conn, payload, len, TCP_WRITE_FLAG_COPY);
    if (err != ERR_OK)
    {
        s_net_test.tx_fail++; /* 堆/段不足：下一节拍重试同一序号 */
        return;
    }

    s_net_test.seq++;
    s_net_test.tx_ok++;
    (void)tcp_output(s_net_test.tcp_conn); /* 已入队；ERR_MEM 由 ACK/tcp_tmr 续发 */
}

/** @brief UDP 节拍：组装一帧计数报文发往 192.168.114.27:10011。 */
static void net_test_udp_tick(void)
{
    char payload[NET_TEST_PAYLOAD_MAX];
    uint16_t len = 0U;
    struct pbuf *p = NULL;
    err_t err = ERR_OK;

    if (s_net_test.udp == NULL)
    {
        return;
    }

    len = net_test_payload(payload, "UDP seq=", s_net_test.seq);
    p = pbuf_alloc(PBUF_TRANSPORT, len, PBUF_RAM);
    if (p == NULL)
    {
        s_net_test.tx_fail++;
        return;
    }
    (void)pbuf_take(p, payload, len);
    err = udp_sendto(s_net_test.udp, p, &s_net_test.peer, APP_NET_TEST_UDP_PORT);
    pbuf_free(p);

    if (err == ERR_OK)
    {
        if ((s_net_test.tx_ok == 0U) && (s_net_test.tx_fail != 0U))
        {
            /* ARP 未解析阶段会连续失败；首帧成功说明对端 MAC 已入表 */
            hal::Log::write(hal::Log::Level::Info, "nettest", "udp first send ok after %lu retries",
                            (unsigned long)s_net_test.tx_fail);
        }
        s_net_test.seq++;
        s_net_test.tx_ok++;
    }
    else
    {
        s_net_test.tx_fail++;
        if ((s_net_test.tx_fail == 1U) || ((s_net_test.tx_fail % NET_TEST_FAIL_LOG_EVERY) == 0U))
        {
            hal::Log::write(hal::Log::Level::Warn, "nettest", "udp send fail %d, fails %lu", (int)err,
                            (unsigned long)s_net_test.tx_fail);
        }
    }
}

void app_net_test_poll(void)
{
    uint32_t now = 0U;

    if (!s_net_test.started)
    {
        return;
    }

    now = hal_tick_ms_c();

    /* 启动失败（内存/端口）按 5s 重试；成功启动后 retry_due_ms 恒为 0 */
    if ((s_net_test.kind == NET_TEST_KIND_IDLE) && (s_net_test.retry_due_ms != 0U) &&
        ((int32_t)(now - s_net_test.retry_due_ms) >= 0))
    {
        net_test_apply_mode(s_net_test.mode);
        return;
    }

    if ((int32_t)(now - s_net_test.next_due_ms) < 0)
    {
        return;
    }

    if (s_net_test.kind == NET_TEST_KIND_TCP)
    {
        net_test_tcp_tick();
    }
    else if (s_net_test.kind == NET_TEST_KIND_UDP)
    {
        net_test_udp_tick();
    }
    else
    {
        /* 空闲：不重排节拍，等待 mode 变化 */
        return;
    }

    s_net_test.next_due_ms += APP_NET_TEST_PERIOD_MS;
    if ((int32_t)(now - s_net_test.next_due_ms) >= 0)
    {
        /* 落后 ≥1 个周期（日志/Flash 操作等长耗时）：重新对齐，禁止补发风暴 */
        s_net_test.next_due_ms = now + APP_NET_TEST_PERIOD_MS;
    }

    if ((int32_t)(now - s_net_test.stat_due_ms) >= 0)
    {
        hal::Log::write(hal::Log::Level::Info, "nettest", "%s tx %lu fail %lu seq %lu",
                        net_test_kind_name(s_net_test.kind), (unsigned long)s_net_test.tx_ok,
                        (unsigned long)s_net_test.tx_fail, (unsigned long)s_net_test.seq);
        s_net_test.stat_due_ms = now + NET_TEST_STAT_PERIOD_MS;
    }
}

void app_net_test_set_mode(ao_evt::TestKind kind)
{
    uint8_t mode = (kind == ao_evt::TestKind::NetTcp) ? 0U : 1U;
#if NET_TEST_MODE_OVERRIDDEN
    mode = (uint8_t)(APP_NET_TEST_MODE_OVERRIDE);
#endif

    s_net_test.started = true;
    hal::Log::write(hal::Log::Level::Info, "nettest", "set mode %u", (unsigned)mode);
    net_test_apply_mode(mode);
}

void app_net_test_stop(void)
{
    s_net_test.started = true;
    s_net_test.mode = 0xFFU;
    net_test_stop();
    hal::Log::write(hal::Log::Level::Info, "nettest", "stopped");
}

#else /* APP_NET_TEST_BENCH != 0 */

/* ==========================================================================
 * 压测形态：场景 1..5（每次构建只选一个场景，见 APP_NET_TEST_BENCH）
 *
 * 1 = TCP 发送洪泛：accept 后每轮 poll 尽量写满 sndbuf（1KB 块）
 * 2 = TCP 回显：收到即回写（pbuf 延迟队列 + tcp_recved 按已回写字节归还）
 * 3 = UDP 发送洪泛：每轮 poll 突发 NET_BENCH_UDP_BURST 个 1400B 数据报（32 位序号）
 * 4 = UDP 回显：收到数据报原样回发（同一 pbuf 复用，发送后 free）
 * 5 = TCP 连接风暴：accept 后立即 close，统计 accept 次数与间隔
 *
 * 统计：每 5s 一条串口日志（速率 + 累计 + 失败）。所有 lwIP 调用仍在
 * compat_task 的 poll / 回调上下文（NO_SYS=1），无阻塞、无动态内存。
 * ========================================================================== */

#define APP_NET_TEST_BENCH_TCP_TX    (1U)
#define APP_NET_TEST_BENCH_TCP_ECHO  (2U)
#define APP_NET_TEST_BENCH_UDP_TX    (3U)
#define APP_NET_TEST_BENCH_UDP_ECHO  (4U)
#define APP_NET_TEST_BENCH_TCP_STORM (5U)

#define NET_BENCH_STAT_PERIOD_MS  (5000U) /**< 速率日志周期，毫秒 */
#define NET_BENCH_RETRY_PERIOD_MS (5000U) /**< 启动失败重试周期，毫秒 */
#define NET_BENCH_TCP_CHUNK       (1024U) /**< TCP 洪泛/回显块大小，字节 */
#define NET_BENCH_UDP_PAYLOAD     (1400U) /**< UDP 数据报载荷，字节（MTU 内） */
#define NET_BENCH_UDP_BURST       (24U)   /**< 每轮 poll 最多发多少个 UDP 数据报 */
#define NET_BENCH_TCP_BURST       (32U)   /**< 每轮 poll 最多写多少个 1KB 块（由 sndbuf 先截断） */

typedef struct
{
    bool started;                           /**< init 已执行 */
    struct tcp_pcb *tcp_listen;             /**< 监听 PCB；未监听为 NULL */
    struct tcp_pcb *tcp_conn;               /**< 已建连接 PCB；无连接为 NULL */
    struct udp_pcb *udp;                    /**< UDP PCB；未启用为 NULL */
    struct pbuf *echo_pending;              /**< TCP 回显待回写数据（tcp_write 无空间时暂存） */
    ip_addr_t peer;                         /**< 固定对端 192.168.114.27 */
    uint8_t payload[NET_BENCH_UDP_PAYLOAD]; /**< 发送模板（UDP 前 4 字节为序号） */
    uint32_t seq;                           /**< 下一序号（UDP 数据报 / 调试用） */
    uint32_t tx_bytes;                      /**< 已交给协议栈的字节数 */
    uint32_t rx_bytes;                      /**< 已收到的字节数 */
    uint32_t tx_pkts;                       /**< 已发送/已回写的报文数 */
    uint32_t rx_pkts;                       /**< 已收到的报文数 */
    uint32_t tx_fail;                       /**< 发送失败次数 */
    uint32_t stat_due_ms;                   /**< 下一统计日志时刻 */
    uint32_t stat_ms;                       /**< 上次统计时刻 */
    uint32_t stat_tx_bytes;                 /**< 上次统计时的 tx_bytes 基数 */
    uint32_t stat_rx_bytes;                 /**< 上次统计时的 rx_bytes 基数 */
    uint32_t stat_tx_pkts;                  /**< 上次统计时的 tx_pkts 基数 */
    uint32_t stat_rx_pkts;                  /**< 上次统计时的 rx_pkts 基数 */
    uint32_t accept_ok;                     /**< 连接风暴：accept 成功次数 */
    uint32_t accept_fail;                   /**< 连接风暴：close 失败次数 */
    uint32_t last_accept_ms;                /**< 上一次 accept 时刻 */
    uint32_t gap_sum_ms;                    /**< accept 间隔累计（毫秒） */
    uint32_t gap_max_ms;                    /**< accept 最大间隔（毫秒） */
    uint32_t gap_cnt;                       /**< accept 间隔样本数 */
    uint32_t retry_due_ms;                  /**< 启动失败重试时刻；0 = 无待重试 */
} net_bench_ctx_t;

static net_bench_ctx_t s_bench = {
    .started = false,
};

/** @brief 32 位序号写入大端（主机侧按大端解析，便于跨语言脚本）。 */
static void net_bench_put_seq(uint32_t seq)
{
    s_bench.payload[0] = (uint8_t)(seq >> 24);
    s_bench.payload[1] = (uint8_t)(seq >> 16);
    s_bench.payload[2] = (uint8_t)(seq >> 8);
    s_bench.payload[3] = (uint8_t)seq;
}

static void net_bench_payload_fill(void)
{
    uint16_t i = 0U;

    for (i = 0U; i < (uint16_t)NET_BENCH_UDP_PAYLOAD; i++)
    {
        s_bench.payload[i] = (uint8_t)(i & 0xFFU);
    }
}

static void net_bench_reset_stat(uint32_t now)
{
    s_bench.stat_ms = now;
    s_bench.stat_due_ms = now + NET_BENCH_STAT_PERIOD_MS;
    s_bench.stat_tx_bytes = s_bench.tx_bytes;
    s_bench.stat_rx_bytes = s_bench.rx_bytes;
    s_bench.stat_tx_pkts = s_bench.tx_pkts;
    s_bench.stat_rx_pkts = s_bench.rx_pkts;
}

static void net_bench_tcp_close(const char *why)
{
    if (s_bench.tcp_conn == NULL)
    {
        return;
    }

    tcp_arg(s_bench.tcp_conn, NULL);
    tcp_recv(s_bench.tcp_conn, NULL);
    tcp_err(s_bench.tcp_conn, NULL);
    (void)tcp_abort(s_bench.tcp_conn);
    s_bench.tcp_conn = NULL;

    if (s_bench.echo_pending != NULL)
    {
        pbuf_free(s_bench.echo_pending);
        s_bench.echo_pending = NULL;
    }

    hal::Log::write(hal::Log::Level::Info, "nettest", "conn closed (%s)", why);
}

/* ------------------------------ TCP 发送洪泛 ------------------------------ */

/** @brief 洪泛连接只回收对端数据，不发业务响应。 */
static err_t net_bench_flood_recv(void *arg, struct tcp_pcb *tpcb, struct pbuf *p, err_t err)
{
    (void)arg;

    if (p == NULL)
    {
        net_bench_tcp_close("peer fin");
        return ERR_OK;
    }
    if (err == ERR_OK)
    {
        s_bench.rx_bytes += p->tot_len;
        s_bench.rx_pkts++;
        tcp_recved(tpcb, p->tot_len);
    }
    pbuf_free(p);
    return ERR_OK;
}

static void net_bench_tcp_err(void *arg, err_t err)
{
    (void)arg;

    s_bench.tcp_conn = NULL;
    if (s_bench.echo_pending != NULL)
    {
        pbuf_free(s_bench.echo_pending);
        s_bench.echo_pending = NULL;
    }
    hal::Log::write(hal::Log::Level::Warn, "nettest", "tcp aborted %d tx %lu", (int)err,
                    (unsigned long)(s_bench.tx_bytes >> 10));
}

static err_t net_bench_tcp_flood_accept(void *arg, struct tcp_pcb *newpcb, err_t err)
{
    (void)arg;

    if ((newpcb == NULL) || (err != ERR_OK))
    {
        return ERR_MEM;
    }

    net_bench_tcp_close("replaced");

    s_bench.tcp_conn = newpcb;
    s_bench.seq = 0U;
    s_bench.tx_bytes = 0U;
    s_bench.tx_pkts = 0U;
    s_bench.tx_fail = 0U;
    s_bench.rx_bytes = 0U;
    s_bench.rx_pkts = 0U;
    tcp_arg(newpcb, NULL);
    tcp_recv(newpcb, net_bench_flood_recv);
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
static void net_bench_tcp_flood_tick(uint32_t now)
{
    uint32_t budget = NET_BENCH_TCP_BURST;

    (void)now;

    if (s_bench.tcp_conn == NULL)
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
        if (tcp_sndbuf(s_bench.tcp_conn) < (u16_t)NET_BENCH_TCP_CHUNK)
        {
            break;
        }
        if (tcp_write(s_bench.tcp_conn, s_bench.payload, (u16_t)NET_BENCH_TCP_CHUNK, TCP_WRITE_FLAG_COPY) != ERR_OK)
        {
            s_bench.tx_fail++;
            break;
        }
        s_bench.tx_bytes += NET_BENCH_TCP_CHUNK;
        s_bench.tx_pkts++;
        budget--;
    }

    (void)tcp_output(s_bench.tcp_conn);
}

/* -------------------------------- TCP 回显 -------------------------------- */

/**
 * @brief 把挂起的回显数据尽量写回；每写成功一个 pbuf 节点才 tcp_recved。
 * @note  tcp_sndbuf 不足时保留剩余链，等下一次 poll 继续（背压经接收窗口传递）。
 */
static void net_bench_echo_flush(struct tcp_pcb *pcb)
{
    while (s_bench.echo_pending != NULL)
    {
        struct pbuf *head = s_bench.echo_pending;
        err_t werr;

        if (tcp_sndbuf(pcb) < head->len)
        {
            break;
        }
        werr = tcp_write(pcb, head->payload, head->len, TCP_WRITE_FLAG_COPY);
        if (werr != ERR_OK)
        {
            s_bench.tx_fail++;
            break;
        }

        s_bench.tx_bytes += head->len;
        s_bench.tx_pkts++;
        tcp_recved(pcb, head->len);

        /* 手动摘除链头：pbuf_dechain() 会 pbuf_free() 剩余链（引用计数），
           在“只消费头部、其余留待下次”的用法下会把整条链释放掉，不能用。 */
        {
            struct pbuf *rest = head->next;

            head->next = NULL;
            head->tot_len = head->len;
            s_bench.echo_pending = rest;
            pbuf_free(head);
        }
    }

    (void)tcp_output(pcb);
}

static err_t net_bench_tcp_echo_recv(void *arg, struct tcp_pcb *tpcb, struct pbuf *p, err_t err)
{
    (void)arg;

    if (p == NULL)
    {
        net_bench_tcp_close("peer fin");
        return ERR_OK;
    }
    if (err != ERR_OK)
    {
        pbuf_free(p);
        return ERR_OK;
    }

    s_bench.rx_bytes += p->tot_len;
    s_bench.rx_pkts++;

    /* 挂到待回写链尾（同一连接只保留一条链，顺序天然不乱） */
    if (s_bench.echo_pending == NULL)
    {
        s_bench.echo_pending = p;
    }
    else
    {
        pbuf_cat(s_bench.echo_pending, p);
    }

    net_bench_echo_flush(tpcb);

    return ERR_OK;
}

static err_t net_bench_tcp_echo_accept(void *arg, struct tcp_pcb *newpcb, err_t err)
{
    (void)arg;

    if ((newpcb == NULL) || (err != ERR_OK))
    {
        return ERR_MEM;
    }

    net_bench_tcp_close("replaced");

    s_bench.tcp_conn = newpcb;
    s_bench.tx_bytes = 0U;
    s_bench.tx_pkts = 0U;
    s_bench.tx_fail = 0U;
    s_bench.rx_bytes = 0U;
    s_bench.rx_pkts = 0U;
    s_bench.echo_pending = NULL;
    tcp_arg(newpcb, NULL);
    tcp_recv(newpcb, net_bench_tcp_echo_recv);
    tcp_err(newpcb, net_bench_tcp_err);
    tcp_nagle_disable(newpcb);
    net_bench_reset_stat(hal_tick_ms_c());

    hal::Log::write(
        hal::Log::Level::Info, "nettest", "echo peer %u.%u.%u.%u:%u", (unsigned)ip4_addr1(ip_2_ip4(&newpcb->remote_ip)),
        (unsigned)ip4_addr2(ip_2_ip4(&newpcb->remote_ip)), (unsigned)ip4_addr3(ip_2_ip4(&newpcb->remote_ip)),
        (unsigned)ip4_addr4(ip_2_ip4(&newpcb->remote_ip)), (unsigned)newpcb->remote_port);

    return ERR_OK;
}

/** @brief 回显节拍：上一轮因 sndbuf 不足没写完的数据在这里继续。 */
static void net_bench_tcp_echo_tick(void)
{
    if (s_bench.tcp_conn == NULL)
    {
        return;
    }
    if (!svc_net_link_up_c())
    {
        net_bench_tcp_close("link down");
        return;
    }
    if (s_bench.echo_pending != NULL)
    {
        net_bench_echo_flush(s_bench.tcp_conn);
    }
}

/* ------------------------------ 连接风暴 --------------------------------- */

static err_t net_bench_tcp_storm_accept(void *arg, struct tcp_pcb *newpcb, err_t err)
{
    uint32_t now = 0U;

    (void)arg;

    if ((newpcb == NULL) || (err != ERR_OK))
    {
        return ERR_MEM;
    }

    now = hal_tick_ms_c();
    s_bench.accept_ok++;
    if (s_bench.last_accept_ms != 0U)
    {
        uint32_t gap = now - s_bench.last_accept_ms;

        s_bench.gap_sum_ms += gap;
        s_bench.gap_cnt++;
        if (gap > s_bench.gap_max_ms)
        {
            s_bench.gap_max_ms = gap;
        }
    }
    s_bench.last_accept_ms = now;

    if (tcp_close(newpcb) != ERR_OK)
    {
        s_bench.accept_fail++;
        (void)tcp_abort(newpcb);
    }

    return ERR_OK;
}

/* ------------------------------- UDP 洪泛 -------------------------------- */

/** @brief 每轮 poll 突发若干个 1400B 数据报，直到描述符/内存不足。 */
static void net_bench_udp_flood_tick(void)
{
    uint32_t i = 0U;

    if (s_bench.udp == NULL)
    {
        return;
    }

    for (i = 0U; i < NET_BENCH_UDP_BURST; i++)
    {
        struct pbuf *p = NULL;
        err_t err;

        net_bench_put_seq(s_bench.seq);
        p = pbuf_alloc(PBUF_TRANSPORT, (u16_t)NET_BENCH_UDP_PAYLOAD, PBUF_RAM);
        if (p == NULL)
        {
            s_bench.tx_fail++;
            break;
        }
        (void)pbuf_take(p, s_bench.payload, (u16_t)NET_BENCH_UDP_PAYLOAD);
        err = udp_sendto(s_bench.udp, p, &s_bench.peer, APP_NET_TEST_UDP_PORT);
        pbuf_free(p);

        if (err != ERR_OK)
        {
            s_bench.tx_fail++;
            break;
        }
        s_bench.seq++;
        s_bench.tx_pkts++;
        s_bench.tx_bytes += NET_BENCH_UDP_PAYLOAD;
    }
}

/* -------------------------------- UDP 回显 -------------------------------- */

static void net_bench_udp_echo_recv(void *arg, struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *addr, u16_t port)
{
    (void)arg;

    if (p == NULL)
    {
        return;
    }

    s_bench.rx_pkts++;
    s_bench.rx_bytes += p->tot_len;

    if (udp_sendto(pcb, p, addr, port) == ERR_OK)
    {
        s_bench.tx_pkts++;
        s_bench.tx_bytes += p->tot_len;
    }
    else
    {
        s_bench.tx_fail++;
    }

    pbuf_free(p);
}

/* ------------------------------- 启动/日志 -------------------------------- */

static bool net_bench_start_tcp(err_t (*accept_fn)(void *, struct tcp_pcb *, err_t))
{
    struct tcp_pcb *pcb = tcp_new();
    struct tcp_pcb *listen = NULL;
    err_t err = ERR_OK;

    if (pcb == NULL)
    {
        hal::Log::write(hal::Log::Level::Err, "nettest", "tcp_new failed");
        return false;
    }

    err = tcp_bind(pcb, IP_ANY_TYPE, APP_NET_TEST_TCP_PORT);
    if (err != ERR_OK)
    {
        (void)tcp_close(pcb);
        hal::Log::write(hal::Log::Level::Err, "nettest", "tcp bind %u failed %d", (unsigned)APP_NET_TEST_TCP_PORT,
                        (int)err);
        return false;
    }

    listen = tcp_listen(pcb);
    if (listen == NULL)
    {
        (void)tcp_close(pcb);
        hal::Log::write(hal::Log::Level::Err, "nettest", "tcp listen failed");
        return false;
    }

    tcp_accept(listen, accept_fn);
    s_bench.tcp_listen = listen;
    return true;
}

static bool net_bench_start_udp(bool echo)
{
    struct udp_pcb *pcb = udp_new();
    err_t err = ERR_OK;

    if (pcb == NULL)
    {
        hal::Log::write(hal::Log::Level::Err, "nettest", "udp_new failed");
        return false;
    }

    err = udp_bind(pcb, IP_ANY_TYPE, (u16_t)(echo ? APP_NET_TEST_UDP_PORT : 0U));
    if (err != ERR_OK)
    {
        udp_remove(pcb);
        hal::Log::write(hal::Log::Level::Err, "nettest", "udp bind %u failed %d",
                        (unsigned)(echo ? APP_NET_TEST_UDP_PORT : 0U), (int)err);
        return false;
    }

    if (echo)
    {
        udp_recv(pcb, net_bench_udp_echo_recv, NULL);
    }

    s_bench.udp = pcb;
    return true;
}

/** @brief 按场景启动服务；失败置 5s 重试。 */
static void net_bench_start(void)
{
    uint32_t now = hal_tick_ms_c();
    bool ok = true;
    uint8_t dip = dev::DipSwitch::instance().mode();

    IP_ADDR4(&s_bench.peer, APP_NET_TEST_PEER_IP0, APP_NET_TEST_PEER_IP1, APP_NET_TEST_PEER_IP2, APP_NET_TEST_PEER_IP3);
    net_bench_payload_fill();
    net_bench_reset_stat(now);
    s_bench.retry_due_ms = 0U;

    hal::Log::write(hal::Log::Level::Info, "nettest", "bench %u start (dip raw %u ignored)",
                    (unsigned)APP_NET_TEST_BENCH, (unsigned)dip);

    switch (APP_NET_TEST_BENCH)
    {
    case APP_NET_TEST_BENCH_TCP_TX:
        ok = net_bench_start_tcp(net_bench_tcp_flood_accept);
        if (ok)
        {
            hal::Log::write(hal::Log::Level::Info, "nettest", "tcp tx flood :%u, wait peer",
                            (unsigned)APP_NET_TEST_TCP_PORT);
        }
        break;
    case APP_NET_TEST_BENCH_TCP_ECHO:
        ok = net_bench_start_tcp(net_bench_tcp_echo_accept);
        if (ok)
        {
            hal::Log::write(hal::Log::Level::Info, "nettest", "tcp echo :%u, wait peer",
                            (unsigned)APP_NET_TEST_TCP_PORT);
        }
        break;
    case APP_NET_TEST_BENCH_UDP_TX:
        ok = net_bench_start_udp(false);
        if (ok)
        {
            hal::Log::write(hal::Log::Level::Info, "nettest", "udp tx %u B x%u/poll -> %u.%u.%u.%u:%u",
                            (unsigned)NET_BENCH_UDP_PAYLOAD, (unsigned)NET_BENCH_UDP_BURST,
                            (unsigned)APP_NET_TEST_PEER_IP0, (unsigned)APP_NET_TEST_PEER_IP1,
                            (unsigned)APP_NET_TEST_PEER_IP2, (unsigned)APP_NET_TEST_PEER_IP3,
                            (unsigned)APP_NET_TEST_UDP_PORT);
        }
        break;
    case APP_NET_TEST_BENCH_UDP_ECHO:
        ok = net_bench_start_udp(true);
        if (ok)
        {
            hal::Log::write(hal::Log::Level::Info, "nettest", "udp echo :%u", (unsigned)APP_NET_TEST_UDP_PORT);
        }
        break;
    case APP_NET_TEST_BENCH_TCP_STORM:
        ok = net_bench_start_tcp(net_bench_tcp_storm_accept);
        if (ok)
        {
            hal::Log::write(hal::Log::Level::Info, "nettest", "tcp storm :%u, close on accept",
                            (unsigned)APP_NET_TEST_TCP_PORT);
        }
        break;
    default:
        ok = false;
        break;
    }

    if (!ok)
    {
        hal::Log::write(hal::Log::Level::Err, "nettest", "bench %u start failed, retry in %u ms",
                        (unsigned)APP_NET_TEST_BENCH, (unsigned)NET_BENCH_RETRY_PERIOD_MS);
        s_bench.retry_due_ms = now + NET_BENCH_RETRY_PERIOD_MS;
    }
}

/** @brief 停止全部服务（释放 PCB 与挂起 pbuf），用于启动失败重试前清理。 */
static void net_bench_stop(void)
{
    net_bench_tcp_close("stop");

    if (s_bench.tcp_listen != NULL)
    {
        (void)tcp_close(s_bench.tcp_listen);
        s_bench.tcp_listen = NULL;
    }
    if (s_bench.udp != NULL)
    {
        udp_remove(s_bench.udp);
        s_bench.udp = NULL;
    }
}

static void net_bench_log_stat(uint32_t now)
{
    uint32_t elapsed = now - s_bench.stat_ms;
    uint32_t dtx = s_bench.tx_bytes - s_bench.stat_tx_bytes;
    uint32_t drx = s_bench.rx_bytes - s_bench.stat_rx_bytes;
    uint32_t dtxp = s_bench.tx_pkts - s_bench.stat_tx_pkts;
    uint32_t drxp = s_bench.rx_pkts - s_bench.stat_rx_pkts;

    if (elapsed == 0U)
    {
        elapsed = 1U;
    }

    switch (APP_NET_TEST_BENCH)
    {
    case APP_NET_TEST_BENCH_TCP_TX:
        hal::Log::write(hal::Log::Level::Info, "nettest", "b1 tcp tx %lu KB/s tot %lu KB fail %lu",
                        (unsigned long)(dtx / elapsed), (unsigned long)(s_bench.tx_bytes >> 10),
                        (unsigned long)s_bench.tx_fail);
        break;
    case APP_NET_TEST_BENCH_TCP_ECHO:
        hal::Log::write(hal::Log::Level::Info, "nettest", "b2 tcp echo rx %lu tx %lu KB/s fail %lu",
                        (unsigned long)(drx / elapsed), (unsigned long)(dtx / elapsed), (unsigned long)s_bench.tx_fail);
        break;
    case APP_NET_TEST_BENCH_UDP_TX:
        hal::Log::write(hal::Log::Level::Info, "nettest", "b3 udp tx %lu pkt/s %lu KB/s fail %lu",
                        (unsigned long)((dtxp * 1000U) / elapsed), (unsigned long)(dtx / elapsed),
                        (unsigned long)s_bench.tx_fail);
        break;
    case APP_NET_TEST_BENCH_UDP_ECHO:
        hal::Log::write(hal::Log::Level::Info, "nettest", "b4 udp echo rx %lu tx %lu pkt/s fail %lu",
                        (unsigned long)((drxp * 1000U) / elapsed), (unsigned long)((dtxp * 1000U) / elapsed),
                        (unsigned long)s_bench.tx_fail);
        break;
    case APP_NET_TEST_BENCH_TCP_STORM:
    {
        uint32_t gap_avg = (s_bench.gap_cnt == 0U) ? 0U : (s_bench.gap_sum_ms / s_bench.gap_cnt);

        hal::Log::write(hal::Log::Level::Info, "nettest", "b5 accept %lu fail %lu gap avg %lu max %lu ms",
                        (unsigned long)s_bench.accept_ok, (unsigned long)s_bench.accept_fail, (unsigned long)gap_avg,
                        (unsigned long)s_bench.gap_max_ms);
        s_bench.gap_sum_ms = 0U;
        s_bench.gap_max_ms = 0U;
        s_bench.gap_cnt = 0U;
        break;
    }
    default:
        break;
    }

    s_bench.stat_ms = now;
    s_bench.stat_tx_bytes = s_bench.tx_bytes;
    s_bench.stat_rx_bytes = s_bench.rx_bytes;
    s_bench.stat_tx_pkts = s_bench.tx_pkts;
    s_bench.stat_rx_pkts = s_bench.rx_pkts;
}

void app_net_test_poll(void)
{
    uint32_t now = 0U;

    if (!s_bench.started)
    {
        return;
    }

    now = hal_tick_ms_c();

    /* 启动失败（端口/内存）：5s 后清干净重来 */
    if ((s_bench.tcp_listen == NULL) && (s_bench.udp == NULL) && (s_bench.retry_due_ms != 0U) &&
        ((int32_t)(now - s_bench.retry_due_ms) >= 0))
    {
        net_bench_stop();
        net_bench_start();
        return;
    }

    switch (APP_NET_TEST_BENCH)
    {
    case APP_NET_TEST_BENCH_TCP_TX:
        net_bench_tcp_flood_tick(now);
        break;
    case APP_NET_TEST_BENCH_TCP_ECHO:
        net_bench_tcp_echo_tick();
        break;
    case APP_NET_TEST_BENCH_UDP_TX:
        net_bench_udp_flood_tick();
        break;
    case APP_NET_TEST_BENCH_UDP_ECHO:
        /* 回显完全由收包回调驱动（svc::Net::poll 内），节拍无额外动作 */
        break;
    case APP_NET_TEST_BENCH_TCP_STORM:
        /* accept 回调内关闭连接，节拍无额外动作 */
        break;
    default:
        break;
    }

    if ((int32_t)(now - s_bench.stat_due_ms) >= 0)
    {
        net_bench_log_stat(now);
        s_bench.stat_due_ms = now + NET_BENCH_STAT_PERIOD_MS;
    }
}

void app_net_test_set_mode(ao_evt::TestKind kind)
{
    uint8_t mode = (kind == ao_evt::TestKind::NetTcp) ? 0U : 1U;
    (void)mode;
    if (!s_bench.started)
    {
        s_bench.started = true;
        net_bench_start();
    }
}

void app_net_test_stop(void)
{
    net_bench_stop();
    s_bench.started = false;
}

#endif /* APP_NET_TEST_BENCH */
