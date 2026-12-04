/**
 * @file    hal_crc.hpp
 * @brief   字节流 CRC32-MPEG2 计算类：一次性与流式接口（C++ 类接口）
 *
 * 契约（改错静默致现场故障）：① 算法参数固定，不得按调用点修改；
 * ② 流式接口不可重入，同一时刻只允许一个 CRC 流；
 * ③ 帧/镜像/记录 CRC 必须用 Kernel 的 crc32_words_be()，不得用本模块；
 * ④ 固定向量 "123456789" → 0x0376E6E7。
 * 详见 docs/②架构契约/②接口契约.md §2.2
 */

#pragma once

#include <cstdint>

namespace hal {

/** @brief CRC32-MPEG2（非反射，初值 0xFFFFFFFF，无结果异或）。 */
class Crc final {
public:
    /** @brief hw_dev initcall：软件实现无硬件配置，仅占位（幂等）。 */
    static void init();

    /** @brief 一次性计算字节流 CRC32；data=nullptr 且 len=0 返回初值。 */
    static std::uint32_t compute(const void *data, std::uint32_t len);

    /** @brief 自检：Kernel 向量链（crc_utils_selftest）+ 本类字节流固定向量
     *  "123456789"→0x0376E6E7、空输入→初值。false = CRC 口径失效（docs/②架构契约/②接口契约.md §2.2）。 */
    static bool selftest();

    /** @brief 开始一个新 CRC 流（重置为初值）。流式接口不可重入。 */
    static void begin();

    /** @brief 向当前流喂入字节。 */
    static void feed(const void *data, std::uint32_t len);

    /** @brief 结束当前流并返回结果。 */
    static std::uint32_t end();
};

} // namespace hal
