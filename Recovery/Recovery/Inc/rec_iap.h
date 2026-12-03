/**
 * @file    rec_iap.h
 * @brief   recovery 目标对外接口：升级服务轮询（网口板级已接入，帧协议为桩）
 *
 * 契约（改错静默致现场故障）：① 本模块不得擦写 APP 与 GOLDEN；
 * ② 收包与写 Staging 的状态迁移见 docs/06；③ 不得引用 Bootloader 与 Application。
 * 详见 docs/05_Flash分区与Bootloader.md §7、docs/06_远程升级协议.md §5
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief  轮询一次 IAP 通道。
 * @note   当前为空桩；UDP 10011 / USART1 收包与帧分派（docs/06 §2、§3）待
 *         iap_core 落地后实现。网口板级（pl_eth/pl_net/dev_eth）已接入主循环。
 */
void rec_iap_poll(void);

#ifdef __cplusplus
}
#endif
