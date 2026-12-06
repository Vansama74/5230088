/**
 * @file    hal_spi.cpp
 * @brief   hal::Spi 实现：SPI2/SPI3 寄存器访问；契约见 hal_spi.hpp
 *
 * 限制见 hal_spi.hpp 文件头；本文件实现限制 ①②③。
 * 详见 docs/②架构契约/②接口契约.md §2.19
 */

#include "hal_spi.hpp"

#include "initcall.h"

/* ---- chip access ---- */
#include "ch32v4x7.h"
#include "ch32v4x7_rcc.h"

namespace hal
{
namespace
{

SPI_TypeDef *spi_of(Spi::Bus bus)
{
    switch (bus)
    {
    case Spi::Bus::Spi2:
        return SPI2;
    default:
        return SPI3;
    }
}

} // namespace

void Spi::init()
{
    /* ---- chip access ---- */
    RCC->PB1PCENR |= RCC_PB1Periph_SPI2 | RCC_PB1Periph_SPI3;

    /* 主机模式：主/全双工/8bit/MSB 先/模式 0（CPOL=0 CPHA=0） */
    SPI2->CTLR1 = SPI_CTLR1_MSTR | SPI_CTLR1_SSM | SPI_CTLR1_SSI;
    SPI2->CTLR1 |= SPI_CTLR1_SPE;
    SPI3->CTLR1 = SPI_CTLR1_MSTR | SPI_CTLR1_SSM | SPI_CTLR1_SSI;
    SPI3->CTLR1 |= SPI_CTLR1_SPE;
}

err_t Spi::xfer(Bus bus, const void *tx, void *rx, std::uint16_t len)
{
    if ((tx == nullptr) && (rx == nullptr))
    {
        return ERR_PARAM;
    }

    SPI_TypeDef *spi = spi_of(bus);
    const std::uint8_t *txb = static_cast<const std::uint8_t *>(tx);
    std::uint8_t *rxb = static_cast<std::uint8_t *>(rx);

    for (std::uint16_t i = 0U; i < len; i++)
    {
        /* ---- chip access ---- */
        spi->DATAR = (txb != nullptr) ? txb[i] : 0xFFU;
        while ((spi->STATR & SPI_STATR_RXNE) == 0U)
        {
        }
        const std::uint8_t d = static_cast<std::uint8_t>(spi->DATAR);

        if (rxb != nullptr)
        {
            rxb[i] = d;
        }
    }

    return ERR_OK;
}

void Spi::enable_dma(Bus bus, bool rx_en, bool tx_en)
{
    SPI_TypeDef *spi = spi_of(bus);

    /* ---- chip access ---- */
    if (rx_en)
    {
        spi->CTLR2 |= SPI_CTLR2_RXDMAEN;
    }
    if (tx_en)
    {
        spi->CTLR2 |= SPI_CTLR2_TXDMAEN;
    }
}

} // namespace hal

static void hal_spi_initcall(void)
{
    hal::Spi::init();
}

hw_pl_initcall(hal_spi_initcall);
