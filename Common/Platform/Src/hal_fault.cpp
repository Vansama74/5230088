/**
 * @file    hal_fault.cpp
 * @brief   hal::Fault 实现：跨复位故障现场记录；契约见 hal_fault.hpp
 *
 * 存储 ABI（docs/②架构契约/①架构与总规划.md §3.2）：
 *  - App/Recovery：.noinit 段静态变量（链接器分配，软复位保留）；
 *  - Boot：固定地址 0x20022000（RAM 200KB 内、App .bss 之上、栈水位之下
 *    的空白带——Boot 阶段现场跨固件仅调试器事后可读，维持原设计语义）。
 * 详见 docs/②架构契约/①架构与总规划.md §3.2
 */

#include "hal_fault.hpp"

#include "board_config.h"
#include "hal_log.hpp"

namespace {

constexpr std::uint32_t k_fault_magic = 0xDEADF00DU;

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

namespace hal {

void Fault::record_hardfault()
{
    volatile Info *rec = fault_rec();

    rec->magic = k_fault_magic;
    rec->kind = static_cast<std::uint32_t>(Kind::Hardfault);
    __asm__ volatile("csrr %0, mepc" : "=r"(rec->mepc));
    __asm__ volatile("csrr %0, mcause" : "=r"(rec->mcause));
    __asm__ volatile("csrr %0, mtval" : "=r"(rec->mtval));
    rec->mod = nullptr;
    rec->id = 0U;
    rec->count = rec->count + 1U;
}

void Fault::record_qp_assert(const char *module, std::uint32_t id)
{
    volatile Info *rec = fault_rec();

    rec->magic = k_fault_magic;
    rec->kind = static_cast<std::uint32_t>(Kind::QpAssert);
    rec->mepc = 0U;
    rec->mcause = 0U;
    rec->mtval = 0U;
    rec->mod = module;
    rec->id = id;
    rec->count = rec->count + 1U;
}

void Fault::report_on_boot()
{
    volatile Info *rec = fault_rec();

    if ((rec->magic != k_fault_magic) || (rec->count == 0U)) {
        return;
    }

    if (rec->kind == static_cast<std::uint32_t>(Kind::QpAssert)) {
        Log::write(Log::Level::Warn, "fault", "prev qp assert %s:%lu count %lu",
                   (rec->mod != nullptr) ? rec->mod : "?",
                   (unsigned long)rec->id, (unsigned long)rec->count);
    }
    else {
        Log::write(Log::Level::Err, "fault", "prev trap mepc=%08lx mcause=%lu mtval=%08lx n=%lu",
                   (unsigned long)rec->mepc, (unsigned long)rec->mcause,
                   (unsigned long)rec->mtval, (unsigned long)rec->count);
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
