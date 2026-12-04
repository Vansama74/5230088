/**
 * @file    hal_crc.cpp
 * @brief   hal::Crc 实现：字节流 CRC32-MPEG2 软件计算；契约见 hal_crc.hpp
 *
 * 详见 docs/②架构契约/②接口契约.md §2.2
 */

#include "hal_crc.hpp"

#include <cstddef>

#include "crc_utils.h"
#include "err_code.h"
#include "initcall.h"

namespace {

constexpr std::uint32_t k_poly = 0x04C11DB7U;    /**< MPEG-2 / Ethernet，非反射 */
constexpr std::uint32_t k_init = 0xFFFFFFFFU;    /**< 初值 */
constexpr std::uint32_t k_xorout = 0x00000000U;  /**< 结果异或 */
constexpr std::uint32_t k_msb = 0x80000000U;
constexpr std::uint32_t k_bits_per_byte = 8U;

std::uint32_t s_stream = 0U; /**< 流式接口当前值；begin/feed/end 不可重入 */

std::uint32_t crc32_byte(std::uint32_t crc, std::uint8_t byte)
{
    crc ^= static_cast<std::uint32_t>(byte) << 24;
    for (std::uint32_t i = 0U; i < k_bits_per_byte; i++) {
        if ((crc & k_msb) != 0U) {
            crc = (crc << 1) ^ k_poly;
        }
        else {
            crc = crc << 1;
        }
    }

    return crc;
}

} // namespace

namespace hal {

void Crc::init()
{
    /* 软件 CRC 无硬件初始化；保留 initcall 入口对齐 docs/②架构契约/②接口契约.md §0.5 注册表 */
}

std::uint32_t Crc::compute(const void *data, std::uint32_t len)
{
    const std::uint8_t *bytes = static_cast<const std::uint8_t *>(data);
    std::uint32_t crc = k_init;

    if ((bytes == nullptr) || (len == 0U)) {
        return crc;
    }

    for (std::uint32_t i = 0U; i < len; i++) {
        crc = crc32_byte(crc, bytes[i]);
    }

    return crc ^ k_xorout;
}

bool Crc::selftest()
{
    /* 固定向量为契约一部分（docs/②架构契约/②接口契约.md §2.2）：验证 Kernel 的 word 口径链与
       本类的字节流口径；两种口径结果不同，不得互换。 */
    static const std::uint8_t k_digits[9] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    constexpr std::uint32_t k_vec_digits = 0x0376E6E7U;
    constexpr std::uint32_t k_vec_empty = 0xFFFFFFFFU;

    if (crc_utils_selftest() != ERR_OK) {
        return false;
    }
    if (compute(k_digits, 9U) != k_vec_digits) {
        return false;
    }
    if (compute(nullptr, 0U) != k_vec_empty) {
        return false;
    }

    return true;
}

void Crc::begin()
{
    s_stream = k_init;
}

void Crc::feed(const void *data, std::uint32_t len)
{
    const std::uint8_t *bytes = static_cast<const std::uint8_t *>(data);

    if ((bytes == nullptr) || (len == 0U)) {
        return;
    }

    for (std::uint32_t i = 0U; i < len; i++) {
        s_stream = crc32_byte(s_stream, bytes[i]);
    }
}

std::uint32_t Crc::end()
{
    return s_stream ^ k_xorout;
}

} // namespace hal

/* 类静态成员不能直接进 initcall 宏（:: 无法拼接符号名）：用文件级垫片转发 */
static void hal_crc_initcall(void)
{
    hal::Crc::init();
}

hw_pl_initcall(hal_crc_initcall);
