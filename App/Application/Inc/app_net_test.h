/**
 * @file    app_net_test.h
 * @brief   拨码模式选择的以太网 TCP/UDP 链路测试（mode 0=TCP，mode 1=UDP）
 *
 * 契约（改错静默致现场故障）：① 测试类型由 NetAO 通过 set_mode 显式下发，
 * mode 0/1 之外必须停止全部测试；② 每 10ms 节拍最多发一帧，全程非阻塞；
 * ③ 只做计数链路测试，不解析、不应答任何业务帧；④ 全部 lwIP 调用只在
 * NetAO 的 poll 上下文执行（NO_SYS=1，回调同上下文）。
 * 编译期开关（默认值 = 原行为，量产不受影响）见下面三个宏。
 * 详见 docs/02_HAL_BSP接口设计.md §6.4
 */

#pragma once

#include <stdint.h>

#include "iap_proto.h"

/**
 * @brief 模式来源覆盖：0xFF = 直读拨码（默认）；0..15 = 编译期强制该 mode。
 * @note  放在本模块头文件而不是 board_config.h：它只影响这个临时测试模块，
 *        不属于板级硬件参数。拨码焊上后把宏改回 0xFF 即恢复原逻辑（拨码读取
 *        代码保留，不做软件去抖）。
 */
#ifndef APP_NET_TEST_MODE_OVERRIDE
#define APP_NET_TEST_MODE_OVERRIDE  (0xFFU)
#endif

/**
 * @brief 压测场景选择：0 = 正常 10ms 计数测试（默认）；1..5 = 压测场景。
 * @note  非 0 时忽略拨码与 MODE_OVERRIDE，按场景固定启动对应服务；场景定义见
 *        app_net_test.c 的 APP_NET_TEST_BENCH_* 宏。压测构建产物不得作为出厂固件。
 */
#ifndef APP_NET_TEST_BENCH
#define APP_NET_TEST_BENCH          (0U)
#endif

#if (APP_NET_TEST_MODE_OVERRIDE) > (0xFFU)
#error "APP_NET_TEST_MODE_OVERRIDE must be 0..0xFF (0xFF = dip)"
#endif
#if (APP_NET_TEST_BENCH) > (5U)
#error "APP_NET_TEST_BENCH must be 0..5"
#endif

/** @brief 拨码 mode 0：TCP 服务端测试（板端监听，等待对端连接） */
#define APP_NET_TEST_MODE_TCP       (0U)
/** @brief 拨码 mode 1：UDP 发送测试（板端定频发往对端） */
#define APP_NET_TEST_MODE_UDP       (1U)

#define APP_NET_TEST_TCP_PORT       (9528U)         /**< TCP 监听端口；与 boot_record.tcp_port 出厂默认一致 */
#define APP_NET_TEST_UDP_PORT       (IAP_UDP_PORT)  /**< UDP 目标端口；沿用 IAP 出厂默认 10011 */
#define APP_NET_TEST_PERIOD_MS      (10U)           /**< 发送周期，毫秒 */

/* 固定对端 192.168.114.27（联调主机）；TCP 接受任意对端但按此值标注是否匹配 */
#define APP_NET_TEST_PEER_IP0       (192U)
#define APP_NET_TEST_PEER_IP1       (168U)
#define APP_NET_TEST_PEER_IP2       (114U)
#define APP_NET_TEST_PEER_IP3       (27U)

/**
 * @brief  由 NetAO 显式设置测试模式并启动/切换对应测试（mode 0=TCP，1=UDP）。
 * @note   NetAO RTC 内调用；模式切换会先停旧测试。非 0/1 模式停止测试。
 */
void app_net_test_set_mode(uint8_t mode);

/** @brief 停止当前网络测试（断开 PCB、释放资源）；NetAO RTC 内调用。 */
void app_net_test_stop(void);

/**
 * @brief  测试模块轮询：按 10ms 节拍发送计数报文。
 * @note   NetAO 的 pl_net_poll() 之后调用；非阻塞。
 *         APP_NET_TEST_BENCH != 0 时为压测节拍（每轮尽量多发送，仍非阻塞）。
 */
void app_net_test_poll(void);
