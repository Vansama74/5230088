/**
 * @file    hal_adc.hpp
 * @brief   4 路 ADC DMA 循环扫描类（docs/②架构契约/①架构与总规划.md §4.2）
 *
 * 契约（改错静默致现场故障）：① PC0..PC3（ADC_IN10..IN13）编译期映射；
 * ② 循环扫描经 hal::Dma（AdcScan）；③ set_done_cb 回调在 ISR 内执行，只投事件；
 * ④ 高阻源例外条款（docs/②架构契约/②接口契约.md §7.1）：ADC2/CN5.4 ≤250kΩ 需外部
 * ≥1µF 电荷库 + 8 次平均 + 通道切换 ≥1ms 建立。
 * 详见 docs/②架构契约/②接口契约.md §7.1
 */

#pragma once

#include <cstdint>

#include "err_code.h"

namespace hal {

/** @brief 4 路 ADC 循环扫描：DMA 快照 + 原始码读取。 */
class Adc final {
public:
    static Adc &instance();

    /** @brief hw_pl：PC0..PC3 模拟配置 + Dma::AdcScan 循环扫描绑定启动。 */
    void init();

    /** @brief 最近快照原始码（0..3 通道）。 */
    std::uint32_t read_raw(std::uint8_t ch);

    /** @brief 注册扫描完成回调（ISR：只投事件/置标志）。 */
    void set_done_cb(void (*cb)(void *ctx), void *ctx);

private:
    Adc() = default;

    std::uint16_t snapshot_[4] = {0U, 0U, 0U, 0U};
};

} // namespace hal
