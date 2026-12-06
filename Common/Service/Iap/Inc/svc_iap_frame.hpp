/**
 * @file    svc_iap_frame.hpp
 * @brief   svc::Iap 帧层：Frame/Parser（可替换点①，换协议只换 Parser 实现）+ 载荷编解码与帧校验
 *
 * 契约（改错静默致现场故障）：① Frame 不携带协议魔数/CRC/字节序——协议差异
 * 全部封闭在 Parser 内；② parse 返回 Ok 时 Frame 已字节序规范化；NeedMore=缓冲
 * 不足等待；Invalid=丢弃该帧（不回复）；③ encode 输出整帧字节流（含头与 CRC），
 * 返回 0 表示失败（载荷/容量非法）；④ 版本/IP 编解码与帧头/传输布局校验为
 * 帧层工具，由 Session 消费。
 * 详见 docs/②架构契约/②接口契约.md §4.3、docs/②架构契约/④远程升级协议.md §3
 */

#pragma once

#include <cstdint>

#include "iap_proto.h"

namespace svc::Iap
{

/** @brief 一帧：协议无关的纯数据结构。 */
struct Frame
{
    std::uint32_t seq{0U};                            /**< 0=无序号；0x05 为 1..max_frames */
    std::uint32_t cmd{0U};                            /**< 解析器输出的命令标识 */
    std::uint16_t len{0U};                            /**< 载荷 word 数 0..256 */
    std::uint32_t data[IAP_FRAME_MAX_PAYLOAD]{};      /**< 载荷 */
};

/** @brief 解析结果。 */
enum class ParseResult : std::uint8_t { Ok, NeedMore, Invalid };

struct Parser
{
    virtual ~Parser() = default;

    /** @brief 字节流 → Frame；nbytes 为一帧定界后的字节数。 */
    virtual ParseResult parse(const std::uint8_t *buf, std::uint32_t nbytes, Frame &out) = 0;

    /** @brief Frame → 字节流；返回字节数，0=失败。 */
    virtual std::uint32_t encode(const Frame &f, std::uint8_t *buf, std::uint32_t cap) = 0;
};

/** @brief 当前协议解析器（0E 第一版实现）。 */
Parser &parser_instance();

/* ---- 传输槽常量（每帧一槽，与 iap_proto.h 的帧载荷上限同源） ---- */

constexpr std::uint32_t k_slot_bytes = 1024U;            /**< 槽字节数 */
constexpr std::uint32_t k_words_per_slot = k_slot_bytes / 4U; /**< 槽 word 数（= IAP_FRAME_MAX_PAYLOAD） */

/* ---- 载荷编解码（帧层工具，Session 消费） ---- */

/** @brief "MAJOR.MINOR.PATCH"（ASCII，NUL 填充）；ok=false 表示非法或溢出。 */
struct Version
{
    std::uint32_t maj{0U};
    std::uint32_t min{0U};
    std::uint32_t pat{0U};
    bool ok{false};
};

Version parse_version(const std::uint8_t s[32]);       /**< 版本串 → 三段数值（非法/溢出 ok=false） */
int compare_version(const Version &a, const Version &b); /**< -1/0/1（a 相对 b） */
std::uint32_t ip_to_word(const std::uint8_t ip[4]);    /**< 网络字节序数组 → 大端 word */
void word_to_ip(std::uint32_t w, std::uint8_t ip[4]);  /**< 大端 word → 网络字节序数组 */
bool ip_valid(std::uint32_t w);                        /**< 非 0 非全 1 */
bool mask_valid(std::uint32_t w);                      /**< 连续前缀 */
void version_to_words(const std::uint8_t s[32], std::uint32_t out[8]); /**< 版本串 → 8 word */
void words_to_version(const std::uint32_t in[8], std::uint8_t s[32]);  /**< 8 word → 版本串 */
bool version_empty(const std::uint8_t s[32]);          /**< 全 0 */

/* ---- 帧头与传输布局校验（帧层工具，Session 消费） ---- */

/** @brief 命令头合法：n ∈ 1..7 且方向 ∈ {0x0000（旧工具）, 0x4B00（0E）}。 */
bool cmd_header_valid(std::uint32_t cmd);

/** @brief 0x05 帧布局合法：seq ∈ 1..max_frames；非末帧必须满槽，末帧等于剩余 word 数。 */
bool transfer_layout_ok(std::uint32_t seq, std::uint32_t len, std::uint32_t max_frames, std::uint32_t stg_words);

} // namespace svc::Iap
