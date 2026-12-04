/**
 * @file    hal_assert.cpp
 * @brief   hal::Assert 实现：断言记录与失败处理；契约见 hal_assert.hpp
 *
 * 详见 docs/02_HAL_BSP接口设计.md §9.2
 */

#include "hal_assert.hpp"

#include <cstddef>
#include <cstdio>

#include "board_config.h"
#include "hal_log.hpp"
#include "hal_rtt.hpp"
#include "pl_sys.h"
#include "hal_tick.hpp"

namespace {

constexpr std::uint32_t k_assert_reset_delay_ms = 10U; /**< 复位前给日志留发送窗口 */
constexpr std::uint32_t k_assert_rtt_line_max = 96U;

hal::AssertInfo s_last = {};
std::uint32_t s_count = 0U;

void assert_record_internal(const char *file, std::uint16_t line)
{
    s_last.file = file;
    s_last.line = line;
    s_last.count++;
    s_count++;
}

/* ------ RTT begin: 崩溃现场写 noinit RTT 环；复位后主机 rtt start 仍可读。
   复位前 RTT 未初始化时 hal::Rtt::write 返回 0，无副作用。 ------ */
void assert_rtt_dump(const char *file, std::uint16_t line)
{
#if BOARD_RTT_ENABLE
    char buf[k_assert_rtt_line_max];
    int len = 0;

    len = snprintf(buf, sizeof(buf), "assert %s:%u count=%lu t=%lu\r\n",
                   (file == nullptr) ? "?" : file, (unsigned)line,
                   (unsigned long)s_last.count, (unsigned long)hal::Tick::ms());
    if ((len > 0) && (static_cast<size_t>(len) < sizeof(buf))) {
        (void)hal::Rtt::write(buf, static_cast<std::uint32_t>(len));
    }
#else
    (void)file;
    (void)line;
#endif
}
/* ------ RTT end ------ */

} // namespace

namespace hal {

void Assert::record(const char *file, std::uint16_t line)
{
    assert_record_internal(file, line);
}

void Assert::fail(const char *file, std::uint16_t line)
{
    assert_record_internal(file, line);
    assert_rtt_dump(file, line);
    Log::write(Log::Level::Err, "assert", "%s:%u", (file == nullptr) ? "?" : file, (unsigned)line);
    hal::Tick::delay_ms(k_assert_reset_delay_ms);
    pl_sys_reset();
}

const AssertInfo *Assert::last()
{
    return &s_last;
}

std::uint32_t Assert::count()
{
    return s_count;
}

} // namespace hal
