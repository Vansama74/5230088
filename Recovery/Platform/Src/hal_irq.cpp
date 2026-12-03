/**
 * @file    hal_irq.cpp
 * @brief   hal::Irq 实现；pl_irq.cpp 为 C 兼容垫片；契约见 hal_irq.hpp
 */

#include "hal_irq.hpp"

#include "ch32v4x7.h"

namespace hal {

/* PFIC 复位默认不嵌套：有效优先级在 IPRIOR 的 bit7:4，低 4 位保留 */
namespace {
constexpr std::uint32_t k_hw_prio_shift = 4U;
}

std::uint32_t Irq::save()
{
    std::uint32_t mstatus = 0U;

    __asm__ volatile("csrrci %0, mstatus, 8" : "=r"(mstatus) : : "memory");
    return mstatus;
}

void Irq::restore(std::uint32_t state)
{
    __asm__ volatile("csrw mstatus, %0" : : "r"(state) : "memory");
}

void Irq::disable()
{
    __asm__ volatile("csrci mstatus, 8" : : : "memory");
}

void Irq::enable()
{
    __asm__ volatile("csrsi mstatus, 8" : : : "memory");
}

err_t Irq::set_priority(std::uint16_t irq, IrqPrio level)
{
    if (static_cast<std::uint32_t>(level) >= static_cast<std::uint32_t>(IrqPrio::Count)) {
        return ERR_PARAM;
    }

    NVIC_SetPriority(static_cast<IRQn_Type>(irq),
                     static_cast<std::uint8_t>(static_cast<std::uint32_t>(level)
                                               << k_hw_prio_shift));
    return ERR_OK;
}

err_t Irq::enable_irq(std::uint16_t irq)
{
    NVIC_EnableIRQ(static_cast<IRQn_Type>(irq));
    return ERR_OK;
}

err_t Irq::disable_irq(std::uint16_t irq)
{
    NVIC_DisableIRQ(static_cast<IRQn_Type>(irq));
    return ERR_OK;
}

} // namespace hal
