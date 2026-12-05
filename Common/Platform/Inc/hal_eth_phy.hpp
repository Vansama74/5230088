/**
 * @file    hal_eth_phy.hpp
 * @brief   hal::EthPhy：内置 PHY 的 SMI 访问、上电/软复位/自协商（M12-b 本体类化）
 *
 * 契约（改错静默致现场故障）：① 内置 PHY 经 MAC SMI 访问（PHY 地址 0x01）；
 * ② SMI 写必须先写 MACMIIDR 再写 MACMIIAR，反序会写残值；③ 软复位后盲等
 * 50ms，以 PHY ID 可读为复位完成判据（复位位读回长期为 1 的假象）；
 * ④ PHY 状态轮询节流到 5Hz，高频 SMI 读会阻断自协商推进。
 * 详见 docs/②架构契约/②接口契约.md §6.1
 */

#pragma once

#include <cstdint>

#include "err_code.h"

namespace hal
{

class EthMac;
enum class LinkState : std::uint8_t;

/**
 * @brief L3：PHY 寄存器/软复位/自协商。内部接口只对 hal::EthMac 开放
 *        （friend：EthMac 需要 5Hz 节流、SMI 健康与分段复位推进）。
 */
class EthPhy
{
  public:
    static EthPhy &instance();

    /** @brief 占位：无操作（与 EthMac::init 同形，无独立 initcall）。 */
    void init();

    /**
     * @brief  上电两相写入 → 软复位（盲等 50ms）→ ID 校验 → page7 LED/中断
     *         配置 → 清中断；阻塞（约 60ms），不做自协商等待。
     * @return ERR_OK / ERR_IO（PHY ID 不可读，PHY 无响应）。
     */
    err_t reset();

    /**
     * @brief  等待自协商完成：按 200ms 节流轮询 BSR，最多 timeout_ms。
     * @return ERR_OK 恒成功；超时不视为失败（无网线时正常），链路交给周期轮询。
     */
    err_t negotiate(std::uint32_t timeout_ms);

    /** @brief 读 PHY 链路状态；SMI 无响应按链路断开处理。 */
    bool read_link();

  private:
    EthPhy() = default;
    friend class EthMac;

    struct LinkStatus
    {
        LinkState state; /**< Down/Up10/Up100 */
        bool full_duplex;
    };

    static void config_smi_clock(); /* MACMIIAR = HCLK/102（SMI 时钟） */
    static void reset_begin();      /* 分段复位：开始（不阻塞，不等待自协商） */
    static int reset_step();        /* 分段复位：推进一步；1=完成，0=进行中，-1=失败 */
    static bool poll_due();         /* 5Hz 轮询节流 */
    static bool smi_ok();           /* SMI 连续有效（连续 3 次 0xFFFF 判失效） */
    static void clear_irq();        /* 写 page0 → 读 0x1E 清 PHY 中断状态 */
    static LinkStatus read_link_status();

    enum class ResetState : std::uint8_t
    {
        Idle = 0,
        PowerDown,
        PowerUp,
        ResetAssert,
        ResetSettle,
        CheckId,
        LedCfg,
        IrqClear,
        Done,
        Error,
    };

    static std::uint32_t last_poll_ms_;  /* 上次 PHY 状态轮询时刻（节流用） */
    static std::uint32_t invalid_count_; /* 连续 SMI 0xFFFF 次数（健康检查用） */
    static ResetState reset_state_;
    static std::uint32_t reset_deadline_ms_;
};

} // namespace hal
