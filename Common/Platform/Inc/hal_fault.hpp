/**
 * @file    hal_fault.hpp
 * @brief   跨复位故障现场记录类：HardFault / QP 断言现场（.noinit / 固定地址）
 *
 * 契约（改错静默致现场故障）：① record_* 只做纯内存操作，禁止日志/阻塞，
 * 可在 ISR 与内核临界区调用；② 记录跨软复位保留，magic 区分「本固件写过」
 * 与随机内容；③ report_on_boot 在 hal::Log 可用后调用一次，打印并清除；
 * ④ 存储 ABI：App/Recovery 用 .noinit 段变量，Boot 用固定地址 0x20022000
 * （RAM 空白带，App 启动清零/使用均不覆盖——跨固件场景下 Boot 阶段现场仅
 * 调试器事后可读），详见 docs/②架构契约/①架构与总规划.md §3.2。
 */

#pragma once

#include <cstdint>

namespace hal {

/** @brief 故障现场记录：HardFault 与 QP 断言共用一份跨复位存储。 */
class Fault final {
public:
    /** @brief 故障来源。 */
    enum class Kind : std::uint32_t { Hardfault = 1U, QpAssert = 2U };

    /** @brief 现场快照（32 字节，固定地址 / .noinit 布局一致）。 */
    struct Info {
        std::uint32_t magic;    /**< 0xDEADF00D = 本固件写过的有效现场 */
        std::uint32_t kind;     /**< Kind 枚举值 */
        std::uint32_t mepc;     /**< 仅 Hardfault：异常 PC */
        std::uint32_t mcause;   /**< 仅 Hardfault：异常原因 */
        std::uint32_t mtval;    /**< 仅 Hardfault：异常附加信息 */
        std::uint32_t count;    /**< 累计故障次数 */
        const char *mod;        /**< QP 断言模块名；Hardfault 为 nullptr */
        std::uint32_t id;       /**< QP 断言编号 */
    };

    /** @brief HardFault ISR：读 mepc/mcause/mtval 落记录 + 计数；
     *  复位由调用方执行（各工程 HardFault_Handler）。 */
    static void record_hardfault();

    /** @brief QP 断言路径（Q_onError）：记录模块/id + 计数。 */
    static void record_qp_assert(const char *module, std::uint32_t id);

    /** @brief 启动上报：magic 有效则打印现场并清除；幂等。 */
    static void report_on_boot();

    /** @brief 只读快照（调试器/诊断用）；记录本体为 volatile。 */
    static const volatile Info *info();
};

} // namespace hal
