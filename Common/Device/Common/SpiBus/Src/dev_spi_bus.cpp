/**
 * @file    dev_spi_bus.cpp
 * @brief   dev::SpiBus 实现：双 SPI 主机（DMA 编排 + 片选策略）；契约见 dev_spi_bus.hpp
 *
 * 芯片访问已上收 hal::Spi（契约册 §2.19）——本层保留总线校验、
 * DMA 绑定/启动与回调编排、GPIO 片选。帧语义不在本层（#7）。
 */

#include "dev_spi_bus.hpp"

#include "board_pins.h"
#include "hal_dma.hpp"
#include "hal_gpio.hpp"
#include "hal_spi.hpp"
#include "initcall.h"

namespace dev
{
namespace
{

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
    hal::Spi::init();
}

err_t SpiBus::xfer(Bus bus, const void *tx, void *rx, std::uint16_t len)
{
    if (!bus_ok(bus) || ((tx == nullptr) && (rx == nullptr)))
    {
        return ERR_PARAM;
    }

    return hal::Spi::xfer(static_cast<hal::Spi::Bus>(bus), tx, rx, len);
}

err_t SpiBus::xfer_dma_async(Bus bus, const void *tx, void *rx, std::uint16_t len)
{
    if (!bus_ok(bus) || ((tx == nullptr) && (rx == nullptr)))
    {
        return ERR_PARAM;
    }

    const bool is_spi2 = (bus == Bus::Spi2);

    if (rx != nullptr)
    {
        const hal::Dma::Req req = is_spi2 ? hal::Dma::Req::Spi2Rx : hal::Dma::Req::Spi3Rx;

        if (hal::Dma::instance().bind(req, rx, len, hal::Dma::Dir::P2M) != ERR_OK)
        {
            return ERR_STATE;
        }
        (void)hal::Dma::instance().start(req);
        hal::Spi::enable_dma(static_cast<hal::Spi::Bus>(bus), true, false);
    }
    if (tx != nullptr)
    {
        const hal::Dma::Req req = is_spi2 ? hal::Dma::Req::Spi2Tx : hal::Dma::Req::Spi3Tx;

        if (hal::Dma::instance().bind(req, const_cast<void *>(tx), len, hal::Dma::Dir::M2P) != ERR_OK)
        {
            return ERR_STATE;
        }
        (void)hal::Dma::instance().start(req);
        hal::Spi::enable_dma(static_cast<hal::Spi::Bus>(bus), false, true);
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
