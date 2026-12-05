/**
 * @file    board_config.h
 * @brief   板级默认参数与编译期开关，由 BUILD_* 派生三目标差异
 *
 * 契约（改错静默致现场故障）：① 开关只在本文件定义，业务代码只引用；
 * ② BUILD_BOOT/BUILD_RECOVERY/BUILD_APP 恰有一个为 1；
 * ③ 日志级别与环形缓冲尺寸在此集中，不在 .c 内散落 #ifdef。
 * 详见 docs/③工程历史/①工程规范与构建.md（附录卷 II） §7、docs/②架构契约/②接口契约.md §9.1
 */

#pragma once

/* 目标标识：由 EIDE 各 target 的 defineList 提供 */
#if defined(BUILD_BOOT) && (BUILD_BOOT)
#define BUILD_TARGET_NAME       "boot"
#elif defined(BUILD_RECOVERY) && (BUILD_RECOVERY)
#define BUILD_TARGET_NAME       "recovery"
#elif defined(BUILD_APP) && (BUILD_APP)
#define BUILD_TARGET_NAME       "app"
#else
#error "one of BUILD_BOOT / BUILD_RECOVERY / BUILD_APP must be 1"
#endif

/* 串口：USART1 固定 115200 8N1；环形缓冲静态分配 */
#define BOARD_UART_BAUD         (115200U)
#define BOARD_UART_TX_RING      (1024U)
#define BOARD_UART_RX_RING      (1024U)

/* 日志：骨架阶段三目标统一 INFO，确保启动标识可见；量产口径可在 target 上收紧 */
#ifndef PL_LOG_LEVEL
#define PL_LOG_LEVEL            (3)
#endif

#define PL_LOG_TX_RING          BOARD_UART_TX_RING
#define PL_ASSERT_ENABLE        (1)

/* 调试构建开关：缺省 0（量产口径：日志走 UART，RTT/SDI printf 关闭）；
   调试口径在对应 target 的 defineList 显式加 APP_DEBUG_BUILD=1 启用 */
#ifndef APP_DEBUG_BUILD
#define APP_DEBUG_BUILD         (0)
#endif

/* ------ RTT begin: 日志 sink 选择与 SEGGER-RTT 参数（docs/②架构契约/②接口契约.md §9.3） ------ */
/* 日志通道 sink：0=UART、1=RTT、2=BOTH；调试构建走 RTT，量产走 UART */
#ifndef PL_LOG_SINK
#define PL_LOG_SINK             ((APP_DEBUG_BUILD) ? (1) : (0))
#endif

/* SEGGER-RTT（docs/②架构契约/②接口契约.md §9.3）：调试构建使能；控制块与缓冲放 .noinit，软件复位不丢 */
#ifndef BOARD_RTT_ENABLE
#define BOARD_RTT_ENABLE        ((APP_DEBUG_BUILD) ? (1) : (0))
#endif
#define BOARD_RTT_UP_SIZE       (4096U)
#define BOARD_RTT_DOWN_SIZE     (0U)
/* ------ RTT end ------ */

/* SDI printf（WCH-LinkE 调试通道，docs/②架构契约/②接口契约.md §1.1）：调试构建使能；需 WCH-LinkE 固件 ≥2.10 */
#ifndef BOARD_SDI_PRINTF_ENABLE
#define BOARD_SDI_PRINTF_ENABLE ((APP_DEBUG_BUILD) ? (1) : (0))
#endif

/* 板级默认值 */
/* IWDG 超时（docs/②架构契约/②接口契约.md §1.4）：主循环单次迭代最坏阻塞 ≈2.2s（dev::Eth::restart 内
   PHY 自协商等待），5s 留 ≈2.3 倍余量；启动路径（dev::Eth::start 3s 链路等待 +
   失败自愈重建 2.2s）发生在 pl_iwdg_start() 之前，不受该超时约束（docs/②架构契约/②接口契约.md §1.0）。 */
#define BOARD_IWDG_TIMEOUT_MS   (5000U)
#define BOARD_DI_DEBOUNCE_MS    (10U)
#define BOARD_VDDA_MV           (3300U)
#define DI_ACTIVE_LOW           (1)

/* 以太网：默认 IP 参数（dev_param 落地前使用；与 Config/boot_record.h 注释一致） */
#define BOARD_ETH_IP_ADDR0      (192U)
#define BOARD_ETH_IP_ADDR1      (168U)
#define BOARD_ETH_IP_ADDR2      (114U)
#define BOARD_ETH_IP_ADDR3      (100U)
#define BOARD_ETH_MASK0         (255U)
#define BOARD_ETH_MASK1         (255U)
#define BOARD_ETH_MASK2         (255U)
#define BOARD_ETH_MASK3         (0U)
#define BOARD_ETH_GW0           (192U)
#define BOARD_ETH_GW1           (168U)
#define BOARD_ETH_GW2           (114U)
#define BOARD_ETH_GW3           (1U)

/* 以太网 DMA 描述符环（docs/②架构契约/②接口契约.md §6.1）：RX 8×1536B / TX 4×1536B，放 .bss 4 字节对齐 */
#define BOARD_ETH_RX_DESC_COUNT (8U)
#define BOARD_ETH_TX_DESC_COUNT (4U)

/* 链路灯 PE8/PE9：1 = 保持 ETH_LED0/1 复用由 PHY 驱动（硬件默认）；0 = 普通 GPIO */
#define BOARD_ETH_LED_AF        (1)
