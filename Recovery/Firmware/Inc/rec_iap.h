/**
 * @file    rec_iap.h
 * @brief   Recovery 0E 升级服务：Common svc::Iap::UdpIap（会话 + UDP 10011 传输）
 *
 * 契约（改错静默致现场故障）：① 本模块不得擦写 APP 与 GOLDEN（只写
 * BOOTMETA/PARAM/STAGING，docs/②架构契约/③Flash分区与Bootloader.md §7.6）；② 会话/帧层/传输在 Common
 * （svc::Iap 的 UdpIap/Session/Parser，解析器可替换，git 历史（原 31 册，已删除）§1.5）；
 * ③ 不得引用 Bootloader 与 Application。
 * 详见 docs/②架构契约/③Flash分区与Bootloader.md §7、docs/②架构契约/④远程升级协议.md
 */

#pragma once

#include <cstdint>

namespace rec
{

/** @brief 会话初始化 + UDP 10011 监听（svc::Net）；主循环前调用一次。 */
void rec_iap_init();

/** @brief 主循环每轮调用：会话超时/0x05 完成/延迟复位。 */
void rec_iap_poll();

/** @brief 下载会话是否进行中（60s 等待 0x04 逻辑用）。 */
bool rec_iap_downloading();

/** @brief 已收到的有效 0x05 数据帧累计数（RUN 灯数据同步闪烁用）。 */
std::uint32_t rec_iap_rx_frames();

} // namespace rec
