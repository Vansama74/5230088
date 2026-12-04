/**
 * @file    iap_frame.hpp
 * @brief   IAP 帧数据类：会话上下边界的唯一货币（docs/②架构契约/②接口契约.md（附录卷 II） §5.3）
 *
 * 契约：① Frame 不携带协议魔数/CRC/字节序——协议差异全部封闭在 Parser 内；
 * ② data[] 为载荷 word 数组（解析器已做字节序规范化）；
 * ③ 本模块（Common/Device/Common/Iap）依赖 BootMeta/Param/pl_flash 等
 * Platform/Device 能力，按 L4 归位（docs/②架构契约/④远程升级协议.md §2.1 的 Kernel/iap_core 规划
 * 修正为 Device/Common/Iap，2026-12-04）。
 */

#pragma once

#include <cstdint>

#include "iap_proto.h"

namespace iap {

/** @brief 一帧：协议无关的纯数据结构。 */
struct Frame {
    std::uint32_t seq{0U};                                /**< 0=无序号；0x05 为 1..max_frames */
    std::uint32_t cmd{0U};                                /**< 解析器输出的命令标识 */
    std::uint16_t len{0U};                                /**< 载荷 word 数 0..256 */
    std::uint32_t data[IAP_FRAME_MAX_PAYLOAD]{};          /**< 载荷 */
};

/** @brief 解析结果。 */
enum class ParseResult : std::uint8_t { Ok, NeedMore, Invalid };

} // namespace iap
