/**
 * @file    hal_dma.hpp
 * @brief   通用 DMA 固定通道绑定表类（pl_dma 纸面契约类化，docs/②架构契约/①架构与总规划.md §4.1）
 *
 * 契约（改错静默致现场故障）：① 通道-请求映射固定在实现内 constexpr 表，运行期不得改绑；
 * ② 缓冲区必须在 SRAM 静态数组、4 字节对齐，DMA 占用期调用方不得复用；
 * ③ set_irq 回调在 ISR 内执行，只清标志/置位，不做数据解析；
 * ④ EthRx/EthTx 为 ETH MAC 专用 DMA，不在通用绑定表内，一律 ERR_UNSUPPORTED。
 * M13 ① 类壳收归：s_slots 收归私有静态成员；ISR 锁存豁免清单见 hal_dma.cpp 文件头。详见 docs/②架构契约/②接口契约.md §2.13。
 */

#pragma once

#include <cstdint>

#include "err_code.h"

namespace hal
{

/** @brief 通用 DMA：固定请求表 + 静态绑定；首期消费者 hal::Adc（AdcScan）。 */
class Dma final
{
  public:
    /** @brief 固定请求表（docs/②架构契约/②接口契约.md §1.5 平移）。 */
    enum class Req : std::uint8_t
    {
        Uart1Rx = 0U,
        Uart3Rx,
        Uart7Rx,
        Uart8Rx,
        Spi2Tx,
        Spi2Rx,
        Spi3Tx,
        Spi3Rx,
        AdcScan,
        EthRx, /* ETH MAC 专用 DMA，不支持 */
        EthTx, /* 同上 */
        Max
    };

    /** @brief 传输方向。 */
    enum class Dir : std::uint8_t
    {
        M2P = 0U,
        P2M = 1U
    };

    static Dma &instance();

    /** @brief hw_pl：登记映射表（幂等，无硬件配置）。 */
    void init();

    /** @brief 绑定缓冲与方向；缓冲区 4 字节对齐、SRAM 静态。 */
    err_t bind(Req req, void *buf, std::uint32_t len, Dir dir);

    /** @brief 启动一次传输。 */
    err_t start(Req req);

    /** @brief 剩余未搬运字节数。 */
    std::uint32_t remaining(Req req) const;

    /** @brief 注册通道完成回调（ISR 上下文：只清标志/置位）。 */
    err_t set_irq(Req req, void (*cb)(void *ctx), void *ctx);

  private:
    Dma() = default;

    /** @brief 单通道运行期绑定（ISR 只读 cb/ctx，见文件头豁免清单）。 */
    struct Slot
    {
        void *buf = nullptr;
        std::uint32_t len = 0U;
        Dir dir = Dir::M2P;
        void (*cb)(void *ctx) = nullptr;
        void *ctx = nullptr;
        bool bound = false;
    };

    static Slot s_slots[static_cast<std::uint8_t>(Req::Max)];

    friend void dma_irq_handler(std::uint8_t idx);
};

} // namespace hal
