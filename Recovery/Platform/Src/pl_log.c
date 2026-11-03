/**
 * @file    pl_log.c
 * @brief   USART1 分级日志后端；契约见 pl_log.h
 *
 * 详见 docs/02_HAL_BSP接口设计.md §9.1
 */

#include "pl_log.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "board_config.h"
#include "initcall.h"
#include "pl_uart.h"

#define LOG_PREFIX_CHARS    (3)         /**< "E[]" 固定 3 字符 */
#define LOG_TAG_CHARS       (8)         /**< 标签上限，超出截断 */
#define LOG_EOL             "\r\n"
#define LOG_EOL_LEN         (2U)

static pl_log_level_t s_level = PL_LOG_LEVEL;
static uint32_t s_dropped = 0U;
static bool s_ready = false;

static char level_char(pl_log_level_t lvl)
{
    switch (lvl) {
        case PL_LOG_ERR:
            return 'E';
        case PL_LOG_WARN:
            return 'W';
        case PL_LOG_INFO:
            return 'I';
        case PL_LOG_DBG:
            return 'D';
        default:
            return '?';
    }
}

void pl_log_init(void)
{
    pl_uart_init();
    s_ready = true;
}

void pl_log(pl_log_level_t lvl, const char *tag, const char *fmt, ...)
{
    char buf[PL_LOG_BUF_SIZE];
    const char *name = (tag == NULL) ? "?" : tag;
    va_list ap;
    int prefix_len = 0;
    int body_len = 0;
    int total_len = 0;
    uint32_t name_len = 0U;

    if ((lvl == PL_LOG_NONE) || (lvl > s_level) || (fmt == NULL) || (!s_ready)) {
        return;
    }

    name_len = (uint32_t)strlen(name);
    if (name_len > LOG_TAG_CHARS) {
        name_len = LOG_TAG_CHARS;
    }

    prefix_len = snprintf(buf, sizeof(buf), "%c[%.*s] ", level_char(lvl), (int)name_len, name);
    if ((prefix_len < 0) || (prefix_len >= (int)sizeof(buf))) {
        s_dropped++;
        return;
    }

    va_start(ap, fmt);
    body_len = vsnprintf(&buf[prefix_len], sizeof(buf) - (size_t)prefix_len, fmt, ap);
    va_end(ap);
    if (body_len < 0) {
        s_dropped++;
        return;
    }

    total_len = prefix_len + body_len;
    if (total_len > ((int)sizeof(buf) - (int)LOG_EOL_LEN - 1)) {
        total_len = (int)sizeof(buf) - (int)LOG_EOL_LEN - 1;
    }
    (void)memcpy(&buf[total_len], LOG_EOL, LOG_EOL_LEN);
    total_len += (int)LOG_EOL_LEN;

    if (pl_uart_write(pl_uart_get(PL_UART1), buf, (uint32_t)total_len) != ERR_OK) {
        s_dropped++;
    }
}

void pl_log_set_level(pl_log_level_t lvl)
{
    if (lvl > PL_LOG_DBG) {
        lvl = PL_LOG_DBG;
    }

    s_level = lvl;
}

pl_log_level_t pl_log_get_level(void)
{
    return s_level;
}

uint32_t pl_log_dropped(void)
{
    return s_dropped;
}

hw_pl_initcall(pl_log_init);
