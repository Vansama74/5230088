/**
 * @file    new_delete.cpp
 * @brief   全局 operator delete 空桩：仅满足删除析构函数的链接需求
 *
 * 背景：App 以 gcc 驱动 + nano libc 链接（无 libsupc++，docs/②架构契约/①架构与总规划.md §4.13（原 docs/09 §6.1 D2），
 * 接口类虚析构（svc::Iap 的 Parser/Transport 等）会让编译器为删除析构函数发出对
 * operator delete 的引用。工程禁用 new/delete（docs/③工程历史/①工程规范与构建.md §5）：本文件只定义
 * 释放桩（空操作），**不定义 operator new**——误用 new 保持链接失败，
 * 编译期强制纪律。对象生命期全部静态，无实际堆分配。
 * 仅 App 工程编入；Boot/Recovery 经 g++ 驱动链接 libsupc++，重复定义会冲突。
 */

#include <cstddef>
#include <new>

void operator delete(void *p) noexcept
{
    (void)p;
}

void operator delete(void *p, std::size_t sz) noexcept
{
    (void)p;
    (void)sz;
}

void operator delete(void *p, std::align_val_t al) noexcept
{
    (void)p;
    (void)al;
}

void operator delete(void *p, std::size_t sz, std::align_val_t al) noexcept
{
    (void)p;
    (void)sz;
    (void)al;
}
