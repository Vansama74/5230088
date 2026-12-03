/**
 * @file    pl_eth_internal.h
 * @brief   pl_eth 与 pl_eth_phy 之间的内部接口（不对外发布）
 *
 * 只被 Platform/Src/pl_eth.c 与 Platform/Src/pl_eth_phy.c 包含。
 * 链路状态所有权在 pl_eth.c，PHY/SMI 操作在 pl_eth_phy.c。
 */

#pragma once

#include "pl_eth.h"

/* SMI 时钟分频：HCLK/102（200MHz → 1.96MHz，≤2.5MHz MII 上限） */
#define ETH_MACMIIAR_CR_DIV102 (0x00000010U)

/** @brief 是否已完成 pl_eth_setup（pl_eth.c 实现）。 */
bool pl_eth_state_setup_done(void);

/** @brief 当前链路缓存（pl_eth.c 实现）。 */
pl_eth_link_t pl_eth_state_link(void);

/** @brief 更新链路缓存并按速率/双工写 MACCR（pl_eth.c 实现）。 */
void pl_eth_state_set_link(pl_eth_link_t link);

/** @brief 调用已注册的链路回调（pl_eth.c 实现）。 */
void pl_eth_state_notify_link(pl_eth_link_t link);

/** @brief PHY 上电、软复位、page7 LED 配置与自协商等待（pl_eth_phy.c 实现）。 */
err_t pl_eth_phy_init(void);

/** @brief 分段 PHY 初始化：开始（不阻塞，不等待自协商）。 */
void pl_eth_phy_init_begin(void);

/** @brief 分段 PHY 初始化：推进一步；1=完成，0=进行中，-1=失败。 */
int pl_eth_phy_init_step(void);

/** @brief PHY 状态轮询是否到期（5Hz 节流；pl_eth_phy.c 实现）。 */
bool pl_eth_phy_poll_due(void);

/** @brief 读 PHY 状态并判定链路（pl_eth_phy.c 实现）。 */
pl_eth_link_t pl_eth_phy_read_link(void);

/** @brief PHY SMI 是否连续有效（连续 3 次 0xFFFF 判失效；pl_eth_phy.c 实现）。 */
bool pl_eth_phy_smi_ok(void);
