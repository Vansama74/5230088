/**
 * @file    pl_eth.h
 * @brief   CH32V407 内置 MAC + 10M/100M PHY 驱动：描述符环收发、链路状态
 *
 * 契约（改错静默致现场故障）：① MDI（U2.42-45）是 PHY 专用模拟脚，固件不配置 GPIO；
 * ② 描述符与缓冲全部放 .bss 且 4 字节对齐，禁止放 Flash；③ ISR 内不分配 pbuf、
 * 不调 LwIP、不打印日志；④ pl_eth_transmit 不阻塞，无空闲描述符返回 ERR_BUSY。
 * 详见 docs/②架构契约/②接口契约.md §6.1
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "err_code.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief 链路状态；LINK_DOWN 之外为自协商结果。 */
typedef enum {
    PL_ETH_LINK_DOWN = 0,   /**< 无链路 */
    PL_ETH_LINK_10M_HD,     /**< 10M 半双工 */
    PL_ETH_LINK_10M_FD,     /**< 10M 全双工 */
    PL_ETH_LINK_100M_HD,    /**< 100M 半双工 */
    PL_ETH_LINK_100M_FD,    /**< 100M 全双工 */
} pl_eth_link_t;

/** @brief 网络底层健康检查结果；非 OK 由上层执行热重启（不重启系统）。 */
typedef enum {
    PL_ETH_HEALTH_OK = 0,       /**< 正常 */
    PL_ETH_HEALTH_RX_STALL,     /**< RX DMA 无进展/环满挂起 */
    PL_ETH_HEALTH_TX_STALL,     /**< TX 描述符全部被 DMA 占用且无完成 */
    PL_ETH_HEALTH_PHY,          /**< PHY SMI 连续无响应 */
    PL_ETH_HEALTH_DMA_FATAL,    /**< DMA 总线/访问/停止错误 */
} pl_eth_health_t;

typedef struct {
    uint8_t mac[6];             /**< MAC 地址，先导字节在前 */
} pl_eth_cfg_t;

/** @brief 链路状态变化回调（任务上下文）；参数为当前链路状态。 */
typedef void (*pl_eth_link_cb_t)(pl_eth_link_t link);
/** @brief 收到帧回调（任务上下文，仅置标志/唤醒，不做数据处理）。 */
typedef void (*pl_eth_rx_cb_t)(void *ctx);

/** @brief 注册 hw_pl initcall（只做注册）；幂等。 */
void pl_eth_init(void);

/**
 * @brief  配置并初始化 MAC/PHY 与描述符环；不启动收发、不等待链路。
 * @param  cfg  配置，非 NULL；mac 为以太网字节序。描述符数量取本文件的
 *              PL_ETH_RX_DESC_COUNT / PL_ETH_TX_DESC_COUNT（批量收发策略）。
 * @return ERR_OK / ERR_PARAM / ERR_IO（HSE 超时或 PHY 无响应）。
 * @note   重复调用幂等（已 setup 直接返回 ERR_OK）。
 */
err_t pl_eth_setup(const pl_eth_cfg_t *cfg);

/**
 * @brief  启动 DMA 收发与中断，等待链路建立。
 * @return ERR_OK；链路 3s 未建立返回 ERR_TIMEOUT（MAC 保持运行，插线后可恢复）。
 */
err_t pl_eth_start(void);

/** @brief 停止收发并关中断；幂等。 */
err_t pl_eth_stop(void);

/**
 * @brief  时钟恢复后重建 MAC/PHY：stop → 重新 setup（HSE/ETHPLL 等待、MAC 软复位、
 *         PHY 重新上电/软复位/自协商、描述符环重建）→ 直接启动 DMA，不等链路。
 * @return ERR_OK；HSE/ETHPLL 未就绪（ERR_IO）或 PHY 无响应时返回错误，
 *         此时 s_setup_done=0，收发 API 返回 ERR_STATE，可下次再试。
 * @note   任务上下文调用；内部最长约 2.3s（PHY 软复位盲等 50ms + 自协商等待
 *         2200ms，无网线时走满）。会先以 PL_ETH_LINK_DOWN 回调通知上层把
 *         netif 置 down。
 */
err_t pl_eth_restart(void);

/**
 * @brief  分段重建网口：开始（停 DMA、关中断、置链路 down、保存 MAC）。
 * @return ERR_OK / ERR_STATE（已有重建在进行）。
 * @note   任务上下文；返回后由 pl_eth_restart_step() 推进，不阻塞。
 */
err_t pl_eth_restart_begin(void);

/**
 * @brief  分段重建网口：推进一步。
 * @return ERR_BUSY=进行中；ERR_OK=完成（DMA 已启动）；其它=失败。
 * @note   每次调用只做一个子步骤（HSE/PLL 等待、MAC 复位、PHY 上电/复位、
 *         描述符、DMA 启动），单步 ≤10ms；不等待 PHY 自协商，链路随后由
 *         pl_eth_poll_link() 发现。
 */
err_t pl_eth_restart_step(void);

/** @brief 读回当前 MAC 地址。 */
err_t pl_eth_get_mac(uint8_t mac[6]);

/** @brief 查询缓存链路状态（不访问 PHY）。 */
pl_eth_link_t pl_eth_link_state(void);

/** @brief 返回链路速率 Mbps；无链路返回 0。 */
uint32_t pl_eth_link_mbps(void);

/** @brief 当前链路是否为全双工。 */
bool pl_eth_link_full_duplex(void);

/** @brief 注册链路状态回调；重复注册覆盖。 */
err_t pl_eth_set_link_cb(pl_eth_link_cb_t cb);

/**
 * @brief  主循环调用：扫描描述符环取走一帧到 buf，并把描述符归还 DMA。
 * @param  buf  接收缓冲，至少 PL_ETH_FRAME_BUF_SIZE 字节。
 * @param  len  输出帧长。
 * @return 帧字节数；无帧 ERR_NOT_FOUND；参数非法 ERR_PARAM；
 *         未 setup（HSE 失效回退路径）ERR_STATE。
 */
int32_t pl_eth_receive(void *buf, uint16_t *len);

/**
 * @brief  非阻塞发送一帧。
 * @param  buf  帧数据（不含 FCS），调用方所有。
 * @param  len  帧长 14..1518。
 * @return ERR_OK / ERR_PARAM / ERR_BUSY（无空闲描述符）/ ERR_STATE（无链路）。
 * @note   连续调用依次占用连续的空闲描述符，同一轮最多可在途
 *         PL_ETH_TX_DESC_COUNT 帧；环满即返回 ERR_BUSY，由上层丢帧或重试。
 */
err_t pl_eth_transmit(const void *buf, uint16_t len);

/** @brief 返回 RX 环中已完成描述符个数（诊断用）。 */
uint32_t pl_eth_rx_pending(void);

/** @brief 注册收到帧回调（ISR 上下文，只允许投事件）；ctx 可为 NULL。 */
err_t pl_eth_set_rx_cb(pl_eth_rx_cb_t cb, void *ctx);

/** @brief 轮询链路状态；变化时更新缓存并调用链路回调。任务上下文 1s 周期。 */
void pl_eth_poll_link(void);

/**
 * @brief  网络底层健康检查：RX/TX 描述符、DMA 错误位、PHY SMI。
 * @return PL_ETH_HEALTH_OK；非 OK 表示检测到损坏，由上层执行热重启
 *         （dev::Eth::restart，不重启系统）。
 * @note   任务上下文，1s 周期；不在 ISR 调用。
 */
pl_eth_health_t pl_eth_health_poll(void);

/** @brief 以太网接收缓冲单帧容量；帧超长截断。 */
#define PL_ETH_FRAME_BUF_SIZE   (1536U)

/**
 * @brief DMA 描述符环深度（Platform 批量收发策略，docs/②架构契约/②接口契约.md §6.1）。
 *
 * 2026-11-09 实测：1ms 轮询节拍下「每轮只取 1 帧」把接收锁在 1000 帧/s，
 * TCP 发送又被「每轮 1 个 ACK」锁在 1 MSS/ms；批量取帧改为按环深一轮抽干。
 *   - RX 32：一轮最多抽干 32 帧，并让 DMA 环吸收约 2ms 的 100M 突发
 *     （≈8.75 帧/ms）。2026-11-09 在 16 环下实测 UDP 回显；2026-12-02
 *     风暴实测（73k pps 单播 UDP）控制流量仍有约 4% 丢失，扩大到 32 环
 *     并配合 PBUF_POOL 16 降低突发丢弃（RAM 代价 +24KB 描述符缓冲）。
 *   - TX 4：2026-11-09 峰值实测 TX 在途描述符 ≤2（TCP 洪泛/回显、UDP 洪泛/
 *     回显均如此，DMA 排空快于 CPU 提交），取 4（峰值×2）。16→4 省 18 432B；
 *     全部场景 tx busy=0、吞吐不变。
 *
 * board_config.h 的 BOARD_ETH_*_DESC_COUNT（8/4）是板级最小预留，三工程
 * 共享且 boot 不编入网口栈；环深属驱动批量策略，只在本头文件定义，
 * 改动只需同步 Recovery（check_sync.py 规则），不牵动 Config 层。
 * 编译期断言见 pl_eth.c：BOARD_* 不得超过本宏。
 */
#define PL_ETH_RX_DESC_COUNT    (32U)
#define PL_ETH_TX_DESC_COUNT    (4U)

#ifdef __cplusplus
}
#endif
