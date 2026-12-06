/**
 * @file    dev_spi_bus.cpp
 * @brief   dev::SpiBus 实现：双 SPI 主机轮询；契约见 dev_spi_bus.hpp
 *
 * M9-b：docs/②架构契约/②接口契约.md §3.7 纸面契约类化。
 * 片选 GPIO 映射待板上验证校对；帧语义不在本层（#7）。
 */

#include "dev_spi_bus.hpp"

#include "board_pins.h"
#include "ch32v4x7.h"
#include "ch32v4x7_rcc.h"
#include "hal_dma.hpp"
#include "hal_gpio.hpp"
#include "initcall.h"

namespace dev
{
namespace
{

SPI_TypeDef *spi_of(SpiBus::Bus bus)
{
    switch (bus)
    {
    case SpiBus::Bus::Spi2:
        return SPI2;
    default:
        return SPI3;
    }
}

bool bus_ok(SpiBus::Bus bus)
{
    switch (bus)
    {
    case SpiBus::Bus::Spi2:
    case SpiBus::Bus::Spi3:
        return true;
    default:
        return false;
    }
}

} // namespace

SpiBus &SpiBus::instance()
{
    static SpiBus inst;
    return inst;
}

void SpiBus::init()
{
    RCC->PB1PCENR |= RCC_PB1Periph_SPI2 | RCC_PB1Periph_SPI3;

    /* 主机模式：主/全双工/8bit/MSB 先/模式 0（CPOL=0 CPHA=0） */
    SPI_TypeDef *spi2 = SPI2;

    spi2->CTLR1 = SPI_CTLR1_MSTR | SPI_CTLR1_SSM | SPI_CTLR1_SSI;
    spi2->CTLR1 |= SPI_CTLR1_SPE;
    SPI3->CTLR1 = SPI_CTLR1_MSTR | SPI_CTLR1_SSM | SPI_CTLR1_SSI;
    SPI3->CTLR1 |= SPI_CTLR1_SPE;
}

err_t SpiBus::xfer(Bus bus, const void *tx, void *rx, std::uint16_t len)
{
    if (!bus_ok(bus) || ((tx == nullptr) && (rx == nullptr)))
    {
        return ERR_PARAM;
    }

    SPI_TypeDef *spi = spi_of(bus);
    const std::uint8_t *txb = static_cast<const std::uint8_t *>(tx);
    std::uint8_t *rxb = static_cast<std::uint8_t *>(rx);

    for (std::uint16_t i = 0U; i < len; i++)
    {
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

err_t SpiBus::xfer_dma_async(Bus bus, const void *tx, void *rx, std::uint16_t len)
{
    if (!bus_ok(bus) || ((tx == nullptr) && (rx == nullptr)))
    {
        return ERR_PARAM;
    }

    SPI_TypeDef *spi = spi_of(bus);
    const bool is_spi2 = (bus == Bus::Spi2);

    if (rx != nullptr)
    {
        const hal::Dma::Req req = is_spi2 ? hal::Dma::Req::Spi2Rx : hal::Dma::Req::Spi3Rx;

        if (hal::Dma::instance().bind(req, rx, len, hal::Dma::Dir::P2M) != ERR_OK)
        {
            return ERR_STATE;
        }
        (void)hal::Dma::instance().start(req);
        spi->CTLR2 |= SPI_CTLR2_RXDMAEN;
    }
    if (tx != nullptr)
    {
        const hal::Dma::Req req = is_spi2 ? hal::Dma::Req::Spi2Tx : hal::Dma::Req::Spi3Tx;

        if (hal::Dma::instance().bind(req, const_cast<void *>(tx), len, hal::Dma::Dir::M2P) != ERR_OK)
        {
            return ERR_STATE;
        }
        (void)hal::Dma::instance().start(req);
        spi->CTLR2 |= SPI_CTLR2_TXDMAEN;
    }

    return ERR_OK;
}

err_t SpiBus::set_done_cb(Bus bus, void (*cb)(void *ctx), void *ctx)
{
    if (!bus_ok(bus))
    {
        return ERR_PARAM;
    }

    const hal::Dma::Req req = (bus == Bus::Spi2) ? hal::Dma::Req::Spi2Rx : hal::Dma::Req::Spi3Rx;

    return hal::Dma::instance().set_irq(req, cb, ctx);
}

void SpiBus::cs_select(Bus bus, Cs cs, bool assert)
{
    /* 片选 GPIO：PE10..PE13（SPI2 CS0..3）——待板上验证校对 */
    (void)bus;
    const std::uint8_t cs_num = static_cast<std::uint8_t>(cs);

    if (cs_num > 3U)
    {
        return;
    }

    const std::uint8_t pin = static_cast<std::uint8_t>(10U + cs_num);

    hal::gpio_detail::write(BOARD_PORT_E, pin, !assert); /* 低有效片选 */
    (void)hal::gpio_detail::config(BOARD_PORT_E, pin, hal::GpioMode::OutPP, hal::GpioPull::Up);
}

} // namespace dev

static void dev_spi_bus_initcall(void)
{
    dev::SpiBus::instance().init();
}

hw_dev_initcall(dev_spi_bus_initcall);
