/**
 * @file    app_uart_test.h
 * @brief   拨码模式选择的串口底层测试（临时模块；mode 2..6）
 *
 * 契约（改错静默致现场故障）：① mode 0/1 归 app_net_test，本模块只认 2..6，
 * 其余一律空闲并恢复 USART1 默认配置；② 只在 compat_task poll 上下文执行，
 * 除自适应波特率单次调用（≤1.5s 阻塞，IWDG 5s 与网络自愈阈值内）外全程非阻塞；
 * ③ 测试要求日志走 RTT（PL_LOG_SINK==1），否则拒绝启动——避免测试帧与日志
 * 在 USART1 上互扰；④ 只做链路/底层测试，不应答业务帧。
 * 详见 docs/02_HAL_BSP接口设计.md §4.1
 */

#pragma once

#include <stdint.h>

/**
 * @brief 模式来源覆盖：0xFF = 直读拨码（默认）；0..15 = 编译期强制该 mode。
 * @note  只影响本测试模块，不属于板级硬件参数；量产构建保持 0xFF 即可。
 */
#ifndef APP_UART_TEST_MODE_OVERRIDE
#define APP_UART_TEST_MODE_OVERRIDE  (0xFFU)
#endif

#if (APP_UART_TEST_MODE_OVERRIDE) > (0xFFU)
#error "APP_UART_TEST_MODE_OVERRIDE must be 0..0xFF (0xFF = dip)"
#endif

/** @brief 拨码 mode 2：USART1 回环 115200 8N1；PA9-PA10 跳线 */
#define APP_UART_TEST_MODE_LOOP1     (2U)
/** @brief 拨码 mode 3：USART1 自适应波特率；PC 发 0x55 串，检测到活动才测量 */
#define APP_UART_TEST_MODE_AUTOBAUD  (3U)
/** @brief 拨码 mode 4：USART3 回环 115200 8N1；PB10-PB11 跳线（RS232 通道 TTL 侧） */
#define APP_UART_TEST_MODE_LOOP3     (4U)
/** @brief 拨码 mode 5：USART8 半双工回环 115200 8N1；PC4-PC5 跳线，DE=PE7 */
#define APP_UART_TEST_MODE_HALF8     (5U)
/** @brief 拨码 mode 6：USART1 8E1 偶校验回环；PA9-PA10 跳线 */
#define APP_UART_TEST_MODE_PARITY1   (6U)

/**
 * @brief  测试模块初始化；注册于 .sw_initcall.3。
 * @note   非 RTT 日志口径（PL_LOG_SINK != 1）时拒绝启动并打一条 WARN。
 */
void app_uart_test_init(void);

/**
 * @brief  测试模块轮询：检测 mode 变化、执行回环/自适应波特率测试。
 * @note   compat_task 循环体内调用；非阻塞（自适应波特率单次 ≤1.5s 除外）。
 */
void app_uart_test_poll(void);
