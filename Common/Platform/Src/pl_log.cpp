/**
 * @file    pl_log.cpp
 * @brief   分级日志后端：按 PL_LOG_SINK 写 UART/RTT；契约见 pl_log.h
 *
 * 本文件实现契约 ①②③④；详见 docs/02_HAL_BSP接口设计.md §9.1
 */

#include "pl_log.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "board_config.h"
#include "initcall.h"
#include "pl_rtt.h"
#include "pl_uart.h"

#define LOG_PREFIX_CHARS    (3)         /**< "E[]" 固定 3 字符 */
#define LOG_TAG_CHARS       (8)         /**< 标签上限，超出截断 */
#define LOG_EOL             "\r\n"
#define LOG_EOL_LEN         (2U)
#define LOG_ISR_LINE_MAX    (32U)       /**< ISR 事件行 "W[xx] xxxxxxxx xxxxxxxx\r\n" */
#define LOG_ISR_RING_SIZE   (8U)        /**< ISR 事件环容量，UART 通道用 */

#if ((PL_LOG_SINK == 1) || (PL_LOG_SINK == 2)) && (!BOARD_RTT_ENABLE)
#error "PL_LOG_SINK includes RTT but BOARD_RTT_ENABLE is 0"
#endif

typedef struct {
    uint8_t tag_id;
    uint32_t v1;
    uint32_t v2;
} log_isr_evt_t;

static pl_log_level_t s_level = (pl_log_level_t)PL_LOG_LEVEL;
static uint32_t s_dropped = 0U;
static bool s_ready = false;
#if (PL_LOG_SINK == 0) || (PL_LOG_SINK == 2)
static log_isr_evt_t s_isr_ring[LOG_ISR_RING_SIZE];
static volatile uint32_t s_isr_head = 0U;   /* 只 ISR 写，任务读 */
static volatile uint32_t s_isr_tail = 0U;   /* 只任务写，ISR 读 */
#endif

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

/* 按 PL_LOG_SINK 输出一条完整行；UART 环满丢弃，RTT 截断丢弃并计数 */
static void sink_write(const char *buf, uint32_t len)
{
#if (PL_LOG_SINK == 0) || (PL_LOG_SINK == 2)
    if (pl_uart_write(pl_uart_get(PL_UART1), buf, len) != ERR_OK) {
        s_dropped++;
    }
#endif
#if (PL_LOG_SINK == 1) || (PL_LOG_SINK == 2)
    /* ------ RTT begin: 上行直写，截断计入丢弃 ------ */
    if (pl_rtt_write(buf, len) != len) {
        s_dropped++;
    }
    /* ------ RTT end ------ */
#endif
}

/* 手写十六进制格式化：ISR 内禁用 snprintf，输出 "W[xx] v1 v2\r\n" */
static uint32_t isr_line_build(char *dst, uint8_t tag_id, uint32_t v1, uint32_t v2)
{
    static const char k_hex[] = "0123456789abcdef";
    uint32_t pos = 0U;
    uint32_t i = 0U;

    dst[pos++] = 'W';
    dst[pos++] = '[';
    dst[pos++] = k_hex[tag_id >> 4];
    dst[pos++] = k_hex[tag_id & 0x0FU];
    dst[pos++] = ']';
    dst[pos++] = ' ';
    for (i = 0U; i < 8U; i++) {
        dst[pos++] = k_hex[(v1 >> ((7U - i) * 4U)) & 0x0FU];
    }
    dst[pos++] = ' ';
    for (i = 0U; i < 8U; i++) {
        dst[pos++] = k_hex[(v2 >> ((7U - i) * 4U)) & 0x0FU];
    }
    dst[pos++] = '\r';
    dst[pos++] = '\n';

    return pos;
}

void pl_log_init(void)
{
#if (PL_LOG_SINK == 0) || (PL_LOG_SINK == 2)
    pl_uart_init();
#endif
#if (PL_LOG_SINK == 1) || (PL_LOG_SINK == 2)
    /* ------ RTT begin: 控制块初始化（.noinit，软复位保留现场） ------ */
    pl_rtt_init();
    /* ------ RTT end ------ */
#endif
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

    sink_write(buf, (uint32_t)total_len);
}

void pl_log_isr(uint8_t tag_id, uint32_t v1, uint32_t v2)
{
#if (PL_LOG_SINK == 1) || (PL_LOG_SINK == 2)
    /* ------ RTT begin: ISR 直写；PFIC 不嵌套，静态行缓冲可安全复用 ------ */
    static char line[LOG_ISR_LINE_MAX];
    uint32_t len = isr_line_build(line, tag_id, v1, v2);

    /* RTT 通道 ISR 可写：直写，截断计入丢弃 */
    if (pl_rtt_write(line, len) != len) {
        s_dropped++;
    }
    /* ------ RTT end ------ */
#endif
#if (PL_LOG_SINK == 0) || (PL_LOG_SINK == 2)
    /* UART 通道不可 ISR 写：入环（单生产者/单消费者），由主循环 pl_log_poll 输出 */
    {
        uint32_t head = s_isr_head;
        uint32_t next = (head + 1U) % LOG_ISR_RING_SIZE;

        if (next != s_isr_tail) {
            s_isr_ring[head].tag_id = tag_id;
            s_isr_ring[head].v1 = v1;
            s_isr_ring[head].v2 = v2;
            s_isr_head = next;
        }
        else {
            s_dropped++;
        }
    }
#endif
}

void pl_log_poll(void)
{
#if (PL_LOG_SINK == 0) || (PL_LOG_SINK == 2)
    /* 出环直接写 UART（任务上下文）；sink=2 时 RTT 已在 ISR 直写，避免双发 */
    while (s_isr_tail != s_isr_head) {
        log_isr_evt_t evt = s_isr_ring[s_isr_tail];
        char line[LOG_ISR_LINE_MAX];
        uint32_t len = isr_line_build(line, evt.tag_id, evt.v1, evt.v2);

        if (pl_uart_write(pl_uart_get(PL_UART1), line, len) != ERR_OK) {
            s_dropped++;
        }
        s_isr_tail = (s_isr_tail + 1U) % LOG_ISR_RING_SIZE;
    }
#else
    /* RTT 单通道：ISR 事件已直写，无队可出 */
#endif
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
