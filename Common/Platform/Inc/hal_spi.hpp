/**
 * @file    hal_spi.hpp
 * @brief   SPI2/SPI3 主机芯片访问（8bit MSB 先、模式 0；轮询收发 + DMA 使能位）
 *
 * 契约（改错静默致现场故障）：① 主机模式配置固定；② xfer 轮询忙等 RXNE；
 * ③ DMA 绑定/启动与回调编排在 dev::SpiBus，本层只管使能位。
 * 详见 docs/②架构契约/②接口契约.md §2.19
 */

#pragma once

#include <cstdint>

#include "err_code.h"

namespace hal
{

class Spi final
{
  public:
    enum class Bus : std::uint8_t { Spi2 = 2U, Spi3 = 3U };

    /** @brief 时钟使能 + 主机模式（MSTR/SSM/SSI/SPE）；幂等。 */
    static void init();

    /** @brief 轮询收发；tx/rx 可单侧 nullptr（tx=null 发 0xFF）。 */
    static err_t xfer(Bus bus, const void *tx, void *rx, std::uint16_t len);

    /** @brief CTLR2 的 RX/TX DMA 使能位（供 dev::SpiBus 的 DMA 异步编排调用）。 */
    static void enable_dma(Bus bus, bool rx_en, bool tx_en);

};

} // namespace hal
