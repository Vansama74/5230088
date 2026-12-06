/**
 * @file    hal_dma.cpp
 * @brief   hal::Dma 实现：固定通道绑定表；契约见 hal_dma.hpp
 *
 * M9-b：pl_dma 纸面契约类化（docs/②架构契约/①架构与总规划.md §4.1）。
 * 通道映射按 CH32V407 RM 的 DMA1/DMA2 请求表填写——**映射待板上验证校对**
 * （本轮验收不含板上验证，docs/②架构契约/①架构与总规划.md §6 M9-b 验收口径）。
 * M13 ① 类壳收归：s_slots 收归类私有静态成员。
 * ISR 锁存豁免清单：无 ISR 写入成员；DMA1_Channel1 ISR 仅读 s_slots[AdcScan].cb/ctx。
 * 详见 docs/②架构契约/②接口契约.md §1.5
 */

#include "hal_dma.hpp"

#include <cstddef>

#include "ch32v4x7.h"
#include "hal_irq.hpp"
#include "initcall.h"

namespace hal
{
namespace
{

/* ---- chip access ----：通道映射表（DMA_Channel 指针 + 外设寄存器地址）。
   CH32V407 的 DMA1_CH1..CH8 / DMA2_CH1..CH4；AdcScan=DMA1_Channel1（ADC1）。
   UART/SPI 通道映射待板上验证校对（板上验证阶段逐项实测后冻结）。 */
struct ChanMap
{
    DMA_Channel_TypeDef *ch;
    volatile void *periph_addr;
};

constexpr ChanMap k_map[] = {
    /* Uart1Rx */ {DMA1_Channel5, &USART1->DATAR},
    /* Uart3Rx */ {DMA1_Channel6, &USART3->DATAR},
    /* Uart7Rx */ {DMA1_Channel7, &USART7->DATAR},
    /* Uart8Rx */ {DMA1_Channel8, &USART8->DATAR},
    /* Spi2Tx  */ {DMA1_Channel3, &SPI2->DATAR},
    /* Spi2Rx  */ {DMA1_Channel2, &SPI2->DATAR},
    /* Spi3Tx  */ {DMA2_Channel1, &SPI3->DATAR},
    /* Spi3Rx  */ {DMA2_Channel2, &SPI3->DATAR},
    /* AdcScan */ {DMA1_Channel1, &ADC1->RDATAR},
    /* EthRx   */ {nullptr, nullptr},
    /* EthTx   */ {nullptr, nullptr},
};

} // namespace

Dma::Slot Dma::s_slots[static_cast<std::uint8_t>(Dma::Req::Max)];

/* DMA 通道完成入口（ISR 转发）：清 TCIE 后调绑定回调（只清标志/置位）。 */
void dma_irq_handler(std::uint8_t idx)
{
    Dma::Slot &s = Dma::s_slots[idx];
    const ChanMap &m = k_map[idx];

    if (m.ch == nullptr)
    {
        return;
    }
    m.ch->CFGR &= ~static_cast<uint32_t>(DMA_CFGR1_TCIE);
    if (s.cb != nullptr)
    {
        s.cb(s.ctx);
    }
}

Dma &Dma::instance()
{
    static Dma inst;
    return inst;
}

void Dma::init()
{
    /* 映射表编译期固定；无硬件配置（幂等） */
}

err_t Dma::bind(Req req, void *buf, std::uint32_t len, Dir dir)
{
    const std::uint8_t idx = static_cast<std::uint8_t>(req);

    if (idx >= static_cast<std::uint8_t>(Req::Max))
    {
        return ERR_PARAM;
    }
    if (k_map[idx].ch == nullptr)
    {
        return ERR_UNSUPPORTED; /* EthRx/EthTx：MAC 专用 DMA 不在通用绑定表 */
    }
    if ((buf == nullptr) || (len == 0U))
    {
        return ERR_PARAM;
    }
    if ((reinterpret_cast<std::uintptr_t>(buf) & 0x3U) != 0U)
    {
        return ERR_PARAM; /* 4 字节对齐 */
    }

    Slot &s = s_slots[idx];
    const std::uint32_t irq = hal::Irq::save();

    s.buf = buf;
    s.len = len;
    s.dir = dir;
    s.bound = true;
    hal::Irq::restore(irq);

    return ERR_OK;
}

err_t Dma::start(Req req)
{
    const std::uint8_t idx = static_cast<std::uint8_t>(req);
    Slot &s = s_slots[idx];
    const ChanMap &m = k_map[idx];

    if (idx >= static_cast<std::uint8_t>(Req::Max) || (m.ch == nullptr))
    {
        return ERR_UNSUPPORTED;
    }
    if (!s.bound)
    {
        return ERR_STATE;
    }

    m.ch->CFGR &= ~static_cast<uint32_t>(DMA_CFGR1_EN);
    m.ch->CNTR = s.len;
    m.ch->MADDR = reinterpret_cast<std::uint32_t>(s.buf);
    m.ch->PADDR = reinterpret_cast<std::uint32_t>(m.periph_addr);
    m.ch->CFGR = DMA_CFGR1_MINC | DMA_CFGR1_PSIZE_0 | DMA_CFGR1_MSIZE_0; /* 16bit */
    if (s.dir == Dir::P2M)
    {
        m.ch->CFGR |= DMA_CFGR1_DIR;
    }
    if (req == Req::AdcScan)
    {
        m.ch->CFGR |= DMA_CFGR1_CIRC; /* ADC 循环扫描 */
    }
    m.ch->CFGR |= DMA_CFGR1_EN;

    return ERR_OK;
}

std::uint32_t Dma::remaining(Req req) const
{
    const std::uint8_t idx = static_cast<std::uint8_t>(req);

    if (idx >= static_cast<std::uint8_t>(Req::Max) || (k_map[idx].ch == nullptr))
    {
        return 0U;
    }
    return k_map[idx].ch->CNTR;
}

err_t Dma::set_irq(Req req, void (*cb)(void *ctx), void *ctx)
{
    const std::uint8_t idx = static_cast<std::uint8_t>(req);
    Slot &s = s_slots[idx];
    const ChanMap &m = k_map[idx];

    if (idx >= static_cast<std::uint8_t>(Req::Max) || (m.ch == nullptr))
    {
        return ERR_UNSUPPORTED;
    }

    s.cb = cb;
    s.ctx = ctx;

    /* 使能传输完成中断（回调在 ISR 内执行，只清标志/置位） */
    if (cb != nullptr)
    {
        m.ch->CFGR |= DMA_CFGR1_TCIE;
    }
    else
    {
        m.ch->CFGR &= ~static_cast<uint32_t>(DMA_CFGR1_TCIE);
    }

    return ERR_OK;
}

} // namespace hal

/* DMA1_Channel1 IRQ（AdcScan 传输完成）：只清标志 + 转回调 */
extern "C" void DMA1_Channel1_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));

extern "C" void DMA1_Channel1_IRQHandler(void)
{
    DMA1->INTFCR = DMA_CGIF1; /* 清通道 1 传输完成标志 */
    hal::dma_irq_handler(static_cast<std::uint8_t>(hal::Dma::Req::AdcScan));
}

/* 类静态成员不能直接进 initcall 宏：文件级垫片转发 */
static void hal_dma_initcall(void)
{
    hal::Dma::instance().init();
}

hw_pl_initcall(hal_dma_initcall);
