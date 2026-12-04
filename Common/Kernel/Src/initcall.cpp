/**
 * @file    initcall.cpp
 * @brief   初始化表遍历（C++ 实现，C 链接边界）；契约见 initcall.h
 *
 * 详见 docs/02_HAL_BSP接口设计.md §0.5
 */

#include "initcall.h"

#include <stddef.h>

void initcall_run(const initcall_entry_t *start, const initcall_entry_t *end)
{
    const initcall_entry_t *entry = start;

    if ((start == NULL) || (end == NULL)) {
        return;
    }

    for (; entry < end; entry++) {
        if (entry->fn != NULL) {
            entry->fn();
        }
    }
}
