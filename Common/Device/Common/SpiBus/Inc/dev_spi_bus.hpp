/**
 * @file    dev_spi_bus.hpp
 * @brief   双 SPI 总线（SPI2/SPI3）：配置/收发原语/GPIO 片选（docs/②架构契约/①架构与总规划.md §4.8）
 *
 * 契约：① xfer 阻塞轮询（#19：签名与实现解耦，将来换 DMA 调用方零改动）；
 * ② 帧语义不在此层（扩展卡协议到后另设解析器）；③ 片选为 GPIO 管理。
 */

#pragma once

#include <cstdint>

#include "err_code.h"

namespace dev
{

/** @brief SPI2/SPI3 双总线主机。 */
class SpiBus final
{
  public:
    /** @brief 总线编号（2=SPI2、3=SPI3）。 */
    enum class Bus : std::uint8_t
    {
        Spi2 = 2U,
        Spi3 = 3U
    };

    /** @brief 片选编号（0..3）。 */
    enum class Cs : std::uint8_t
    {
        Cs0 = 0U,
        Cs1,
        Cs2,
        Cs3
    };

    static SpiBus &instance();

    /** @brief hw_dev：SPI2/SPI3 主机配置（board_pins 编译期）。 */
    void init();

    /** @brief 阻塞轮询收发。 */
    err_t xfer(Bus bus, const void *tx, void *rx, std::uint16_t len);

    /** @brief DMA 异步收发（#29 ②：Spi2/Spi3 双通道 TX/RX 同时搬运）；
     *  完成经 set_done_cb 回调（ISR 上下文，只投事件）。 */
    err_t xfer_dma_async(Bus bus, const void *tx, void *rx, std::uint16_t len);

    /** @brief 注册 DMA 完成回调。 */
    err_t set_done_cb(Bus bus, void (*cb)(void *ctx), void *ctx);

    /** @brief GPIO 片选。 */
    void cs_select(Bus bus, Cs cs, bool assert);

  private:
    SpiBus() = default;
};

} // namespace dev
