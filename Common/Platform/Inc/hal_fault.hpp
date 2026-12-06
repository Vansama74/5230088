/**
 * @file    hal_fault.hpp
 * @brief   跨复位故障现场记录类：HardFault / QP 断言现场（.noinit / 固定地址）
 *
 * 契约（改错静默致现场故障）：① record_* 纯内存操作 + 软件 CRC（Kernel
 * crc_utils 纯计算可重入），允许 ISR/内核临界区调用，禁止日志/阻塞；
 * ② 校验语义：magic/version/CRC 任一不符视为无效现场，report_on_boot 跳过并清 magic/count（幂等）；
 * ③ 存储 ABI：App/Recovery 用 .noinit 段，Boot 固定地址 0x20022000 起 68B（RAM 空白带，App 启动清零/使用均不覆盖）。
 * 详见 docs/②架构契约/②接口契约.md §2.7
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace hal
{

/** @brief 故障现场记录：HardFault 与 QP 断言共用一份跨复位存储。 */
class Fault final
{
  public:
    /** @brief 故障来源。 */
    enum class Kind : std::uint32_t
    {
        Hardfault = 1U,
        QpAssert = 2U
    };

    /** @brief 现场快照（M13 布局 68B；字段注释与断言同源，§2.7）。 */
    struct Info
    {
        std::uint32_t magic;   /**< 0xDEADF00E = 本固件写过的有效现场；M13 起换新值。
                                     旧值 0xDEADF00D 的旧布局记录整体作废——旧 kind 值（1/2）
                                     会落在新布局 version 位上造成字段错位解释，换 magic 是唯一干净切割 */
        std::uint16_t version; /**< 布局版本 = 1；!= 1 视为无效现场 */
        std::uint16_t pad0;    /**< 对齐，写 0 */
        std::uint32_t kind;    /**< Kind 枚举值 */
        std::uint32_t count;   /**< 累计故障次数 */
        std::uint32_t crc;     /**< 软件 CRC32-MPEG2（Kernel crc_utils），覆盖 mepc..id 48B；
                                     不依赖硬件 CRC 单元（record_* 可在 ISR 调用，硬件 CRC 与主循环并发不安全） */
        std::uint32_t mepc;    /**< 仅 Hardfault */
        std::uint32_t mcause;  /**< 仅 Hardfault */
        std::uint32_t mtval;   /**< 仅 Hardfault */
        char mod[32];          /**< QP 断言模块名（记录时拷贝，超长截断，NUL 结尾）；Hardfault 为空串 */
        std::uint32_t id;      /**< QP 断言编号 */
    }; /**< sizeof = 68 */

    /* POD/ABI 断言（§2.7 约束⑥、docs/③工程历史/①工程规范与构建.md §5 第 15 条） */
    static_assert(sizeof(Info) == 68U, "hal::Fault::Info layout must be 68B");
    static_assert(offsetof(Info, crc) == 16U, "hal::Fault::Info crc offset 16");
    static_assert(offsetof(Info, mod) == 32U, "hal::Fault::Info mod offset 32");
    static_assert(offsetof(Info, id) == 64U, "hal::Fault::Info id offset 64");
    static_assert(std::is_trivially_copyable<Info>::value, "hal::Fault::Info must be trivially copyable");
    static_assert(std::is_standard_layout<Info>::value, "hal::Fault::Info must be standard layout");

    /** @brief HardFault ISR：读 mepc/mcause/mtval 落记录 + 计数；
     *  复位由调用方执行（各工程 HardFault_Handler）。 */
    static void record_hardfault();

    /** @brief QP 断言路径（Q_onError）：记录模块/id + 计数。 */
    static void record_qp_assert(const char *module, std::uint32_t id);

    /** @brief 启动上报：校验通过则打印现场并清除；幂等。 */
    static void report_on_boot();

    /** @brief 只读快照（调试器/诊断用）；记录本体为 volatile。 */
    static const volatile Info *info();
};

} // namespace hal
