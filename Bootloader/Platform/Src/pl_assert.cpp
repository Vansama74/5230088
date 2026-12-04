/**
 * @file    pl_assert.c
 * @brief   断言记录与失败处理；契约见 pl_assert.h
 *
 * 本文件实现契约 ②③④⑤；详见 docs/02_HAL_BSP接口设计.md §9.2
 */

#include "pl_assert.h"

#include <stddef.h>
#include <stdio.h>

#include "board_config.h"
#include "pl_rtt.h"
#include "pl_sys.h"
#include "hal_tick.hpp"

#define ASSERT_RESET_DELAY_MS (10U) /**< 复位前给日志留发送窗口 */
#define ASSERT_RTT_LINE_MAX    (96U)

static pl_assert_info_t s_last = {};
static uint32_t s_count = 0U;

static void assert_record_internal(const char *file, uint16_t line)
{
    s_last.file = file;
    s_last.line = line;
    s_last.count++;
    s_count++;
}

/* ------ RTT begin: 崩溃现场写 noinit RTT 环；复位后主机 rtt start 仍可读。
   复位前 RTT 未初始化时 pl_rtt_write 返回 0，无副作用。 ------ */
static void assert_rtt_dump(const char *file, uint16_t line)
{
#if BOARD_RTT_ENABLE
    char buf[ASSERT_RTT_LINE_MAX];
    int len = 0;

    len = snprintf(buf, sizeof(buf), "assert %s:%u count=%lu t=%lu\r\n",
                   (file == NULL) ? "?" : file, (unsigned)line,
                   (unsigned long)s_last.count, (unsigned long)hal::Tick::ms());
    if ((len > 0) && ((size_t)len < sizeof(buf))) {
        (void)pl_rtt_write(buf, (uint32_t)len);
    }
#else
    (void)file;
    (void)line;
#endif
}
/* ------ RTT end ------ */

void pl_assert_record(const char *file, uint16_t line)
{
    assert_record_internal(file, line);
}

void pl_assert_fail(const char *file, uint16_t line)
{
    assert_record_internal(file, line);
    assert_rtt_dump(file, line);
    pl_log(PL_LOG_ERR, "assert", "%s:%u", (file == NULL) ? "?" : file, (unsigned)line);
    hal::Tick::delay_ms(ASSERT_RESET_DELAY_MS);
    pl_sys_reset();
}

const pl_assert_info_t *pl_assert_last(void)
{
    return &s_last;
}

uint32_t pl_assert_count(void)
{
    return s_count;
}
