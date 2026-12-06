/**
 * @file    app_net_test_internal.h
 * @brief   app_net_test 模块内部头：常量、共享工具与压测形态跨文件声明（不对外发布）
 *
 * 只被 app_net_test{,_tcp,_udp}.cpp 与 app_test_registry.cpp 包含。不含 err_code.h
 * 与 hal_tick/svc_net 头（lwIP err_t 冲突边界）：时间与链路状态经 C 桥前置声明
 * （hal_tick_ms_c / svc_net_link_up_c，原型与 hal_tick.hpp/svc_net.hpp 尾部一致）。
 * 注册表形态（契约册 §5.8）：正常形态的 tcp/udp app 各自自包含（类内状态与方法），
 * 跨文件仅共享本头声明的 constexpr 常量、工具与压测形态编排（BENCH 构建全件编入，
 * 不做部分排除）。
 * 详见 docs/②架构契约/②接口契约.md §4.1 约束③、§5.8
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lwip/ip_addr.h"
#include "lwip/pbuf.h"
#include "lwip/tcp.h"
#include "lwip/udp.h"

extern "C"
{
    std::uint32_t hal_tick_ms_c(void);
    bool svc_net_link_up_c(void);
}

/* ---- 网口测试配置常量（k 前缀，运行期语义） ---- */

constexpr std::uint32_t k_tcp_port = 9528U; /**< TCP 监听端口；与 boot_record.tcp_port 出厂默认一致 */
constexpr std::uint32_t k_udp_port = 10011U; /**< UDP 目标端口；沿用 IAP 出厂默认 */
constexpr std::uint32_t k_period_ms = 10U;   /**< 发送周期，毫秒 */

/* 固定对端 192.168.114.27（联调主机）；TCP 接受任意对端但按此值标注是否匹配 */
constexpr std::uint8_t k_peer_ip0 = 192U;
constexpr std::uint8_t k_peer_ip1 = 168U;
constexpr std::uint8_t k_peer_ip2 = 114U;
constexpr std::uint8_t k_peer_ip3 = 27U;

/* ---- 正常形态常量（10ms 计数测试） ---- */

constexpr std::uint32_t k_payload_max = 24U;     /**< 计数报文最大字节数（"TCP seq=" + 8 位 + '\n'） */
constexpr std::uint32_t k_stat_period_ms = 10000U; /**< 运行计数日志周期，毫秒 */
constexpr std::uint32_t k_retry_period_ms = 5000U;  /**< 启动失败后的重试周期，毫秒 */
constexpr std::uint32_t k_fail_log_every = 1000U;  /**< UDP 连续失败日志的抽样间隔，条 */

/* ---- 压测形态常量（APP_NET_TEST_BENCH 场景 1..5；switch case 标签可用 constexpr） ---- */

constexpr std::uint32_t k_bench_tcp_tx = 1U;    /**< TCP 发送洪泛 */
constexpr std::uint32_t k_bench_tcp_echo = 2U;  /**< TCP 回显 */
constexpr std::uint32_t k_bench_udp_tx = 3U;    /**< UDP 发送洪泛 */
constexpr std::uint32_t k_bench_udp_echo = 4U;  /**< UDP 回显 */
constexpr std::uint32_t k_bench_tcp_storm = 5U; /**< TCP 连接风暴 */

constexpr std::uint32_t k_bench_stat_period_ms = 5000U; /**< 速率日志周期，毫秒 */
constexpr std::uint32_t k_bench_retry_period_ms = 5000U; /**< 启动失败重试周期，毫秒 */
constexpr std::uint32_t k_bench_tcp_chunk = 1024U; /**< TCP 洪泛/回显块大小，字节 */
constexpr std::uint32_t k_bench_udp_payload = 1400U; /**< UDP 数据报载荷，字节（MTU 内） */
constexpr std::uint32_t k_bench_udp_burst = 24U;   /**< 每轮 poll 最多发多少个 UDP 数据报 */
constexpr std::uint32_t k_bench_tcp_burst = 32U;   /**< 每轮 poll 最多写多少个 1KB 块（由 sndbuf 先截断） */

/* ---- 共享工具（app_net_test.cpp 常驻支撑实现） ---- */

enum class NetTestKind : std::uint8_t
{
    Idle = 0, /**< 无测试 */
    Tcp,      /**< TCP 服务端测试 */
    Udp       /**< UDP 发送测试 */
};

/** @brief 生成 "TCP seq=00000123\n" 形式的计数报文，返回字节数。 */
std::uint16_t net_test_payload(char *buf, const char *prefix, std::uint32_t seq);
const char *net_test_kind_name(NetTestKind kind);

/* ---- 压测形态：上下文与跨文件编排（app_net_test.cpp 持有，tcp/udp 件消费） ---- */

typedef struct
{
    bool started;                           /**< init 已执行 */
    struct tcp_pcb *tcp_listen;             /**< 监听 PCB；未监听为 NULL */
    struct tcp_pcb *tcp_conn;               /**< 已建连接 PCB；无连接为 NULL */
    struct udp_pcb *udp;                    /**< UDP PCB；未启用为 NULL */
    struct pbuf *echo_pending;              /**< TCP 回显待回写数据（tcp_write 无空间时暂存） */
    ip_addr_t peer;                         /**< 固定对端 192.168.114.27 */
    uint8_t payload[k_bench_udp_payload];   /**< 发送模板（UDP 前 4 字节为序号） */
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

net_bench_ctx_t &net_bench_ctx(void);

void net_bench_put_seq(std::uint32_t seq); /**< 32 位序号写入大端（主机侧按大端解析） */
void net_bench_payload_fill(void);
void net_bench_reset_stat(std::uint32_t now);
void net_bench_start(void);                /**< 压测编排：按场景启动（app_test_registry.cpp 驱动调用） */
void net_bench_stop(void);                 /**< 压测编排：停止全部服务 */
void net_bench_log_stat(std::uint32_t now); /**< 压测编排：周期统计日志 */

/* ---- 压测形态：TCP 侧（app_net_test_tcp.cpp） ---- */

void net_bench_tcp_close(const char *why);
err_t net_bench_tcp_flood_recv(void *arg, struct tcp_pcb *tpcb, struct pbuf *p, err_t err);
void net_bench_tcp_err(void *arg, err_t err);
err_t net_bench_tcp_flood_accept(void *arg, struct tcp_pcb *newpcb, err_t err);
void net_bench_tcp_flood_tick(std::uint32_t now);
void net_bench_tcp_echo_flush(struct tcp_pcb *pcb);
err_t net_bench_tcp_echo_recv(void *arg, struct tcp_pcb *tpcb, struct pbuf *p, err_t err);
err_t net_bench_tcp_echo_accept(void *arg, struct tcp_pcb *newpcb, err_t err);
void net_bench_tcp_echo_tick(void);
err_t net_bench_tcp_storm_accept(void *arg, struct tcp_pcb *newpcb, err_t err);
bool net_bench_start_tcp(err_t (*accept_fn)(void *, struct tcp_pcb *, err_t));

/* ---- 压测形态：UDP 侧（app_net_test_udp.cpp） ---- */

bool net_bench_start_udp(bool echo);
void net_bench_udp_flood_tick(void);
void net_bench_udp_echo_recv(void *arg, struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *addr, u16_t port);
