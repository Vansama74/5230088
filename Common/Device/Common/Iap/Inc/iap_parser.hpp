/**
 * @file    iap_parser.hpp
 * @brief   IAP 帧层接口——可替换点 ①：换协议只换 Parser 实现（docs/③工程历史/②OOP路线史.md §1.5）
 *
 * 契约（改错静默致现场故障）：① Parser 只做帧层（头/长度/CRC 校验与编解码），
 * 定界由传输层负责（UDP=数据报边界；USART1 字节流另配重同步）；
 * ② parse 返回 Ok 时 Frame 已字节序规范化；NeedMore=缓冲不足等待；
 * Invalid=丢弃该帧（不回复）；③ encode 输出整帧字节流（含头与 CRC），
 * 返回 0 表示失败（载荷/容量非法）。
 */

#pragma once

#include <cstdint>

#include "iap_frame.hpp"

namespace iap {

struct Parser {
    virtual ~Parser() = default;

    /** @brief 字节流 → Frame；nbytes 为一帧定界后的字节数。 */
    virtual ParseResult parse(const std::uint8_t *buf, std::uint32_t nbytes, Frame &out) = 0;

    /** @brief Frame → 字节流；返回字节数，0=失败。 */
    virtual std::uint32_t encode(const Frame &f, std::uint8_t *buf, std::uint32_t cap) = 0;
};

/** @brief 当前协议解析器（0E 第一版实现）。 */
Parser &parser_instance();

} // namespace iap
