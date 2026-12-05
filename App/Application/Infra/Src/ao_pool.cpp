/**
 * @file    ao_pool.cpp
 * @brief   QP 三尺寸静态事件池；契约见 ao_pool.hpp
 *
 * 块大小 16/48/160 B，容量 32/16/8，全部静态 .bss；由 app_qp_init 在 QF::init 后调用。
 */

#include "ao_pool.hpp"

#include <cstdint>

#include "qp_port.hpp"

namespace ao
{
namespace
{

constexpr std::uint32_t k_small_evt = ao::pool::k_small_evt_size;
constexpr std::uint32_t k_medium_evt = ao::pool::k_medium_evt_size;
constexpr std::uint32_t k_large_evt = ao::pool::k_large_evt_size;
constexpr std::uint32_t k_small_count = 32U;
constexpr std::uint32_t k_medium_count = 16U;
constexpr std::uint32_t k_large_count = 8U;

std::uint8_t l_small[k_small_evt * k_small_count];
std::uint8_t l_medium[k_medium_evt * k_medium_count];
std::uint8_t l_large[k_large_evt * k_large_count];

bool s_ready = false;

} // namespace

void pool_init()
{
    if (s_ready)
    {
        return;
    }

    QP::QF::poolInit(l_small, sizeof(l_small), static_cast<std::uint_fast16_t>(k_small_evt));
    QP::QF::poolInit(l_medium, sizeof(l_medium), static_cast<std::uint_fast16_t>(k_medium_evt));
    QP::QF::poolInit(l_large, sizeof(l_large), static_cast<std::uint_fast16_t>(k_large_evt));
    s_ready = true;
}

} // namespace ao
