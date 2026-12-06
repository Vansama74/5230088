/**
 * @file    ao_events.hpp
 * @brief   AO 信号表与事件载荷（docs/②架构契约/②接口契约.md §5.3/§5.4 的落地）
 *
 * 契约（改错静默致现场故障）：① 信号值唯一且不得占用 QP 保留区（0..3）；
 * ② 载荷结构必须 trivial（Q_NEW 只分配不构造）；③ 载荷尺寸必须落入对应池块；
 * ④ 新增信号同步更新 docs/②架构契约/②接口契约.md §5.3 与消费方处理器。
 */

#pragma once

#include <cstdint>

#include "ao_pool.hpp"         /* ao::pool::k_small/medium_evt_size（池尺寸断言单一来源） */
#include "hal_clk_events.hpp"  /* hal::ClkEvents（EvtClk.events；轻量头，零 err 依赖） */
#include "hal_led_blinker.hpp" /* hal::LedBlinker::Mode（EvtLed） */
#include "qp_port.hpp"

/* 前置声明（避免 err_code.h 经 eth_dev.hpp 拖入本头——app_net_test 直用 lwIP 的
   err_t 冲突边界；lwIP err_t 与 Kernel err_t 撞名属 lwIP 集成约束，登记为已知
   限制（git 历史（原 31 册，已删除）附录 C C4）） */
namespace hal
{
enum class HealthFault : std::uint8_t;
}

namespace app
{

/* ---- 信号（与 docs/②架构契约/②接口契约.md §5.3 对齐） ---- */
static constexpr QP::QSignal SIG_TIMEOUT = QP::Q_USER_SIG; /**< 4：TimeEvt 到期 */
static constexpr QP::QSignal SIG_HEARTBEAT = 0x0005U;      /**< 5：AO 心跳（→Diag） */
static constexpr QP::QSignal SIG_ASSERT = 0x0006U;         /**< 6：QP 断言现场（→Diag） */
static constexpr QP::QSignal SIG_RX_READY = 0x0007U;       /**< 7：以太网帧到达（ISR） */
static constexpr QP::QSignal SIG_DIP_CHANGED = 0x0100U;    /**< Supervisor 拨码变化 */
static constexpr QP::QSignal SIG_MODE_SET = 0x0101U;       /**< 模式路由 */
static constexpr QP::QSignal SIG_REBUILD_DUE = 0x0102U;    /**< Supervisor 重建到期 */
static constexpr QP::QSignal SIG_CLK_EVENT = 0x0103U;      /**< 时钟事件 */
static constexpr QP::QSignal SIG_DI_CHANGE = 0x0104U;      /**< DI 变化（InputMonitor sink 桥接） */
static constexpr QP::QSignal SIG_ADC_DONE = 0x0105U;       /**< ADC 采样完成（done_cb 桥接） */
static constexpr QP::QSignal SIG_LED_SET = 0x0120U;        /**< LedAO 模式设置 */
static constexpr QP::QSignal SIG_LINK_UP = 0x0140U;        /**< 链路 up */
static constexpr QP::QSignal SIG_LINK_DOWN = 0x0141U;      /**< 链路 down */
static constexpr QP::QSignal SIG_HEALTH_FAULT = 0x0142U;   /**< 网络健康故障 */
static constexpr QP::QSignal SIG_NET_TICK = 0x0143U;       /**< NetAO 10ms 节拍 */
static constexpr QP::QSignal SIG_NET_LINK_POLL = 0x0144U;  /**< NetAO 1s 链路轮询 */
static constexpr QP::QSignal SIG_NET_TCP_START = 0x0145U;  /**< 启动 TCP 测试 */
static constexpr QP::QSignal SIG_NET_TCP_STOP = 0x0146U;   /**< 停止 TCP 测试 */
static constexpr QP::QSignal SIG_NET_UDP_START = 0x0147U;  /**< 启动 UDP 测试 */
static constexpr QP::QSignal SIG_NET_SET_IP = 0x0148U;     /**< 运行期改 IP */
static constexpr QP::QSignal SIG_NET_REBUILD = 0x0149U;    /**< 请求重建网口 */
static constexpr QP::QSignal SIG_NET_TEST_STOP = 0x014AU;  /**< 停止全部网络测试 */
static constexpr QP::QSignal SIG_TEST_START = 0x0160U;     /**< Supervisor 启动测试 */
static constexpr QP::QSignal SIG_TEST_STOP = 0x0161U;      /**< Supervisor 停止测试 */
static constexpr QP::QSignal SIG_UART_RX = 0x0162U;        /**< 串口 RX 桥 */
static constexpr QP::QSignal SIG_TRACE_DUMP = 0x0180U;     /**< 转储事件追踪环 */
static constexpr QP::QSignal SIG_FEED_DOG = 0x0181U;       /**< 保留：显式喂狗 */

/** @brief AO 编号（心跳载荷 src、统计索引）。 */
enum class AoId : std::uint8_t
{
    Supervisor = 0U,
    Led = 1U,
    Test = 2U,
    Net = 3U,
    Diag = 4U
};

/** @brief 测试类型（SIG_TEST_START 载荷）。 */
enum class TestKind : std::uint8_t
{
    None = 0U,
    NetTcp,
    NetUdp,
    Uart
};

struct EvtHeartbeat : QP::QEvt
{
    AoId src; /**< 心跳来源（栈水位由 Diag 统一观测，QK 单栈） */
};

struct EvtAssert : QP::QEvt
{
    const char *file;
    std::uint16_t line;
};

struct EvtDip : QP::QEvt
{
    std::uint8_t mode;
};

struct EvtMode : QP::QEvt
{
    std::uint8_t mode;
};

struct EvtLink : QP::QEvt
{
    std::uint8_t mbps;
    bool full_duplex;
    bool via_selfheal;
};

struct EvtHealth : QP::QEvt
{
    hal::HealthFault fault;
    std::uint32_t count;
};

struct EvtNetCmd : QP::QEvt
{
    std::uint16_t port;
    std::uint8_t peer_ip[4];
};

struct EvtNetIp : QP::QEvt
{
    std::uint8_t ip[4];
    std::uint8_t mask[4];
    std::uint8_t gw[4];
};

struct EvtLed : QP::QEvt
{
    hal::LedBlinker::Mode stat_mode;
    hal::LedBlinker::Mode run_mode;
};

struct EvtDiChange : QP::QEvt
{
    std::uint16_t changed; /**< 变化位图 */
    std::uint16_t state;   /**< 稳定位图 */
};

struct EvtAdcDone : QP::QEvt
{
    std::uint8_t ch_mask; /**< 本轮完成通道位图（低 4 位） */
    std::uint8_t pad;
    std::uint16_t value[4]; /**< 通道快照（原始码） */
};

struct EvtTest : QP::QEvt
{
    TestKind kind;
    std::uint8_t mode;    /**< 拨码 mode 0..15 */
    std::uint8_t uart_id; /**< 串口实例（kind==Uart 时有效） */
    std::uint32_t baud;   /**< 预留：指定波特率，0=默认 */
};

struct EvtUartRx : QP::QEvt
{
    std::uint8_t uart_id;
    std::uint8_t len;
    std::uint8_t data[32];
};

struct EvtClk : QP::QEvt
{
    hal::ClkEvents events;
    std::uint32_t hclk_hz;
};

/* 池归属（§5.4 约束②）：16B 小池 11 型，48B 中池 NetIp/UartRx/AdcDone（QEvt 头 8B 已计入）。
   池尺寸单一来源：ao_pool.hpp（ao::pool::k_small_evt_size / k_medium_evt_size）。 */
static_assert(sizeof(EvtHeartbeat) <= ao::pool::k_small_evt_size, "EvtHeartbeat must fit the small pool");
static_assert(sizeof(EvtAssert) <= ao::pool::k_small_evt_size, "EvtAssert must fit the small pool");
static_assert(sizeof(EvtDip) <= ao::pool::k_small_evt_size, "EvtDip must fit the small pool");
static_assert(sizeof(EvtMode) <= ao::pool::k_small_evt_size, "EvtMode must fit the small pool");
static_assert(sizeof(EvtLink) <= ao::pool::k_small_evt_size, "EvtLink must fit the small pool");
static_assert(sizeof(EvtHealth) <= ao::pool::k_small_evt_size, "EvtHealth must fit the small pool");
static_assert(sizeof(EvtNetCmd) <= ao::pool::k_small_evt_size, "EvtNetCmd must fit the small pool");
static_assert(sizeof(EvtLed) <= ao::pool::k_small_evt_size, "EvtLed must fit the small pool");
static_assert(sizeof(EvtDiChange) <= ao::pool::k_small_evt_size, "EvtDiChange must fit the small pool");
static_assert(sizeof(EvtTest) <= ao::pool::k_small_evt_size, "EvtTest must fit the small pool");
static_assert(sizeof(EvtClk) <= ao::pool::k_small_evt_size, "EvtClk must fit the small pool");
static_assert(sizeof(EvtNetIp) <= ao::pool::k_medium_evt_size, "EvtNetIp must fit the medium pool");
static_assert(sizeof(EvtUartRx) <= ao::pool::k_medium_evt_size, "EvtUartRx must fit the medium pool");
static_assert(sizeof(EvtAdcDone) <= ao::pool::k_medium_evt_size, "EvtAdcDone must fit the medium pool");

} // namespace app
