/**
 * @file    hal_fault.cpp
 * @brief   hal::Fault 实现：跨复位故障现场记录；契约见 hal_fault.hpp
 * 存储 ABI（docs/②架构契约/②接口契约.md §2.7）：App/Recovery 用 .noinit 段
 * 变量（链接器分配，软复位保留）；Boot 用固定地址 0x20022000 起 68B（范围
 * 0x20022000~0x20022043，RAM 空白带，App 启动清零/使用均不覆盖——跨固件场景
 * 下 Boot 阶段现场仅调试器事后可读）。record_* 纯内存操作 + 软件 CRC
 * （crc32_words_be 纯计算可重入），允许 ISR/内核临界区调用；校验语义
 * （magic/version/CRC 不符视为无效现场）见 report_on_boot，复位由调用方执行。
 */

#include "hal_fault.hpp"

#include <cstddef>

#include "board_config.h"
#include "crc_utils.h"
#include "hal_log.hpp"

namespace
{

constexpr std::uint32_t k_fault_magic = 0xDEADF00EU; /**< §2.7：M13 起换新值 */
constexpr std::uint16_t k_layout_version = 1U;       /**< §2.7：布局版本 = 1 */
constexpr std::uint32_t k_mod_copy_max = 31U;        /**< §2.7：mod[32] 拷贝上限，末字节留给 NUL */
/* CRC 覆盖 mepc..id 48B = 12 word（§2.7 布局：crc@16 之后的全部字段）；
   由 offsetof 派生，与头文件静态断言同源（工程规范 §5 第 15 条） */
constexpr std::uint32_t k_crc_words =
    static_cast<std::uint32_t>((sizeof(hal::Fault::Info) - offsetof(hal::Fault::Info, mepc)) / 4U);

/** @brief 对 volatile 记录算 CRC：先局部拷贝再喂 crc32_words_be——
 *  volatile 记录不得 reinterpret_cast 去掉 volatile（未定义行为），
 *  局部拷贝同时隔离与 ISR 写入的并发交错。 */
std::uint32_t fault_crc(const volatile hal::Fault::Info *rec)
{
    std::uint32_t words[k_crc_words];
    const volatile std::uint32_t *src = &rec->mepc;

    for (std::uint32_t i = 0U; i < k_crc_words; i++)
    {
        words[i] = src[i];
    }
    return crc32_words_be(words, k_crc_words);
}

#if defined(BUILD_BOOT) && (BUILD_BOOT)
/* Boot：固定地址存储（App .bss 之上、栈水位之下，启动不清、不被 App 覆盖） */
volatile hal::Fault::Info *fault_rec()
{
    return reinterpret_cast<volatile hal::Fault::Info *>(0x20022000U);
}
#else
/* App/Recovery：.noinit 段（软复位保留，不在 .bss 清零范围） */
__attribute__((section(".noinit"))) hal::Fault::Info s_fault;
volatile hal::Fault::Info *fault_rec()
{
    return &s_fault;
}
#endif

} // namespace

namespace hal
{

void Fault::record_hardfault()
{
    volatile Info *rec = fault_rec();

    rec->magic = k_fault_magic;
    rec->version = k_layout_version;
    rec->pad0 = 0U;
    rec->kind = static_cast<std::uint32_t>(Kind::Hardfault);
    __asm__ volatile("csrr %0, mepc" : "=r"(rec->mepc));
    __asm__ volatile("csrr %0, mcause" : "=r"(rec->mcause));
    __asm__ volatile("csrr %0, mtval" : "=r"(rec->mtval));
    for (std::uint32_t i = 0U; i < sizeof(rec->mod); i++)
    {
        rec->mod[i] = '\0'; /* 空串 */
    }
    rec->id = 0U;
    rec->count = rec->count + 1U;
    /* CRC 最后写：半截记录复算必不通过，启动时按无效现场清掉 */
    rec->crc = fault_crc(rec);
}

void Fault::record_qp_assert(const char *module, std::uint32_t id)
{
    volatile Info *rec = fault_rec();

    rec->magic = k_fault_magic;
    rec->version = k_layout_version;
    rec->pad0 = 0U;
    rec->kind = static_cast<std::uint32_t>(Kind::QpAssert);
    rec->mepc = 0U;
    rec->mcause = 0U;
    rec->mtval = 0U;
    /* 拷贝截断：至多 31 字符 + 末字节恒定 NUL（§2.7）；逐字节写避免
       volatile 数组的 reinterpret_cast */
    std::uint32_t i = 0U;
    if (module != nullptr)
    {
        while ((i < k_mod_copy_max) && (module[i] != '\0'))
        {
            rec->mod[i] = module[i];
            i++;
        }
    }
    rec->mod[i] = '\0'; /* 空指针或截断位：空串 */
    rec->id = id;
    rec->count = rec->count + 1U;
    rec->crc = fault_crc(rec);
}

void Fault::report_on_boot()
{
    volatile Info *rec = fault_rec();

    /* 校验语义（§2.7 约束③）：magic/version/CRC 任一不符视为无效现场，
       清 magic/count 后返回（幂等）；旧布局（32B，magic 0xDEADF00D）记录
       因 magic 不符自动作废，无迁移代码。 */
    if ((rec->magic != k_fault_magic) || (rec->version != k_layout_version) || (rec->crc != fault_crc(rec)))
    {
        rec->magic = 0U;
        rec->count = 0U;
        return;
    }

    switch (static_cast<Kind>(rec->kind))
    {
    case Kind::QpAssert:
    {
        /* 局部拷贝后打印：volatile 数组不得直接作 %s 实参（去 volatile 未定义） */
        char mod[sizeof(rec->mod)];
        for (std::uint32_t i = 0U; i < sizeof(rec->mod); i++)
        {
            mod[i] = rec->mod[i];
        }
        mod[sizeof(rec->mod) - 1U] = '\0';
        Log::write(Log::Level::Warn, "fault", "prev qp assert %s:%lu count %lu", mod, (unsigned long)rec->id,
                   (unsigned long)rec->count);
        break;
    }
    case Kind::Hardfault:
        Log::write(Log::Level::Err, "fault", "prev trap mepc=%08lx mcause=%lu mtval=%08lx n=%lu",
                   (unsigned long)rec->mepc, (unsigned long)rec->mcause, (unsigned long)rec->mtval,
                   (unsigned long)rec->count);
        break;
    }

    /* 清除现场：同一次复位只上报一遍 */
    rec->magic = 0U;
    rec->count = 0U;
}

const volatile Fault::Info *Fault::info()
{
    return fault_rec();
}

} // namespace hal
