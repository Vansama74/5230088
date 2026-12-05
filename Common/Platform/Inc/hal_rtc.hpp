/**
 * @file    hal_rtc.hpp
 * @brief   RTC 备份域寄存器对象：0x06 强制恢复标志 / 未确认启动日志镜像
 *
 * 契约（改错静默致现场故障）：① 本板 VBAT 接 VCC，备份域**掉电即丢失**，
 * 只跨复位不跨电源周期——强制恢复的权威依据在 BOOTMETA（docs/②架构契约/②接口契约.md §1.7）；
 * ② 只使用 DR0~DR2，与 DATAR1 起连续映射；③ 写前必须 init 完成（ready() 为 true）。
 * 详见 docs/②架构契约/②接口契约.md §1.7、docs/②架构契约/③Flash分区与Bootloader.md §6.2
 */

#pragma once

#include <cstdint>

#include "err_code.h"

namespace hal
{

/** @brief RTC 备份寄存器：无状态纯操作，静态方法类（M12-a 吸收 pl_rtc_bkp）。 */
class Rtc final
{
  public:
    /** @brief 本设计占用的寄存器窗口，不是芯片上限（扩用须评审）。 */
    static constexpr std::uint8_t kRegCount = 3U;

    /** @brief DR0 强制恢复标志值：Bootloader 读到后清 0 并进 Recovery。 */
    static constexpr std::uint32_t kDead = 0x0000DEADU;

    /** @brief DR1 未确认启动镜像值（仅日志，不参与回滚判定）。 */
    static constexpr std::uint32_t kCode = 0x0000C0DEU;

    /** @brief hw initcall；幂等：时钟使能（PWR 与 BKP 同在 PB1 总线）+ DBP 解开备份域写保护。 */
    static void init();

    /** @brief false = 备份域不可写。 */
    static bool ready();

    static err_t write(std::uint8_t idx, std::uint32_t val);
    static err_t read(std::uint8_t idx, std::uint32_t &val);
};

} // namespace hal
