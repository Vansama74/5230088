/**
 * @file    hal_adc.cpp
 * @brief   hal::Adc 实现：4 路 ADC DMA 循环扫描；契约见 hal_adc.hpp
 *
 * M9-b（2026-12-05）：docs/②架构契约/②接口契约.md §7.1 纸面契约类化。
 * 通道映射 PC0..PC3 = ADC_IN10..IN13；DMA circular（P2M，外设→快照缓冲）
 * 经 hal::Dma（AdcScan 通道）。寄存器细节待板上验证校对（本轮验收不含板上验证）。
 */

#include "hal_adc.hpp"

#include "ch32v4x7.h"
#include "ch32v4x7_rcc.h"
#include "hal_dma.hpp"
#include "hal_gpio.hpp"
#include "initcall.h"

namespace hal {
namespace {

constexpr std::uint8_t k_ch_count = 4U;
constexpr std::uint32_t k_snapshot_bytes = 8U; /* 4 × 16bit */

} // namespace

Adc &Adc::instance()
{
    static Adc inst;
    return inst;
}

void Adc::init()
{
    /* GPIO 模拟输入：PC0..PC3（ADC_IN10..IN13） */
    RCC->PB2PCENR |= RCC_PB2Periph_ADC1 | RCC_PB2Periph_GPIOC;
    hal::gpio_detail::config(2U, 0U, hal::GpioMode::Analog, hal::GpioPull::None); /* PC0 */
    hal::gpio_detail::config(2U, 1U, hal::GpioMode::Analog, hal::GpioPull::None); /* PC1 */
    hal::gpio_detail::config(2U, 2U, hal::GpioMode::Analog, hal::GpioPull::None); /* PC2 */
    hal::gpio_detail::config(2U, 3U, hal::GpioMode::Analog, hal::GpioPull::None); /* PC3 */

    /* ADC1：扫描模式 + 外部触发 + DMA 使能 + 上电 */
    ADC1->CTLR1 |= ADC_SCAN;
    ADC1->CTLR2 |= ADC_EXTTRIG | ADC_EXTSEL | ADC_DMA | ADC_ADON;
    ADC1->RSQR1 = ((k_ch_count - 1U) << 20U); /* 4 转换 */
    ADC1->RSQR3 = (10U) | (11U << 5U) | (12U << 10U) | (13U << 15U); /* IN10..IN13 */
    ADC1->SAMPTR1 = 0x00000FFFU; /* 通道 0..3 采样时间置最大（SMPx=111） */

    /* DMA circular 绑定（P2M：ADC 数据寄存器 → 快照缓冲）并启动 */
    (void)Dma::instance().bind(Dma::Req::AdcScan, snapshot_, k_snapshot_bytes, Dma::Dir::P2M);
    (void)Dma::instance().start(Dma::Req::AdcScan);

    /* 软件启动首轮转换（此后 DMA circular 连续刷新快照） */
    ADC1->CTLR2 |= ADC_SWSTART;
}

std::uint32_t Adc::read_raw(std::uint8_t ch)
{
    if (ch >= k_ch_count) {
        return 0U;
    }
    return snapshot_[ch];
}

void Adc::set_done_cb(void (*cb)(void *ctx), void *ctx)
{
    (void)Dma::instance().set_irq(Dma::Req::AdcScan, cb, ctx);
}

} // namespace hal

static void hal_adc_initcall(void)
{
    hal::Adc::instance().init();
}

hw_pl_initcall(hal_adc_initcall);
