/**
 * @file    hal_rtt.hpp
 * @brief   SEGGER-RTT 兼容上行通道类：非阻塞写、环满丢弃计数（C++ 类接口）
 *
 * 契约（改错静默致现场故障）：① 非阻塞，环满截断并计数；② ISR 可调用；
 * ③ 控制块与上行缓冲放 .noinit，软复位保留崩溃现场；④ 跨固件版本升级时
 * 校验指针/尺寸，布局变化则重建控制块。
 * 详见 docs/02_HAL_BSP接口设计.md §9.3
 */

#pragma once

#include <cstdint>

namespace hal {

/** @brief SEGGER-RTT 兼容上行通道（单上行环，主机经 OpenOCD rtt start 读取）。 */
class Rtt final {
public:
    /** @brief hw_dev initcall：初始化控制块与上行缓冲；ID 已有效视为复位保留。幂等。 */
    static void init();

    /**
     * @brief  写入上行通道。
     * @param  buf  待写缓冲，非 nullptr。
     * @param  len  字节数，0 返回 0。
     * @return 实际写入字节数；环满截断，丢弃字节计入 dropped()。
     * @note   非阻塞；ISR 可调用。
     */
    static std::uint32_t write(const void *buf, std::uint32_t len);

    /** @brief 累计因环满丢弃的字节数。 */
    static std::uint32_t dropped();

    /** @brief 当前上行环空闲字节数。 */
    static std::uint32_t free();
};

} // namespace hal
