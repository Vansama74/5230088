/**
 * @file    cc.h
 * @brief   LwIP 编译器抽象：CH32V407 + riscv-wch-elf-gcc（RV32 小端）
 *
 * 本文件是 LwIP 移植的一部分，只定义编译器/平台相关宏，不包含任何
 * 业务代码或项目头文件（docs/②架构契约/②接口契约.md §6.2 的边界约束：lwip 头文件只在
 * svc_net_lwip.cpp 出现，arch 头属于 LwIP 自身）。
 */

#ifndef LWIP_ARCH_CC_H
#define LWIP_ARCH_CC_H

/* 字节序：RISC-V 小端 */
#ifndef BYTE_ORDER
#define BYTE_ORDER LITTLE_ENDIAN
#endif

/*
 * 诊断输出：本阶段 LWIP_DEBUG 关闭，LWIP_PLATFORM_DIAG 不会被调用；
 * 置空避免把 printf/stdio 拉进镜像。需要联调时改为 pl_log 或 printf。
 */
#ifndef LWIP_PLATFORM_DIAG
#define LWIP_PLATFORM_DIAG(x)
#endif

/*
 * 断言：编程错误死循环（Default_Handler 语义），等待 IWDG 复位；
 * 后续接入 pl_assert 时再替换。不要引 printf/abort。
 */
#ifndef LWIP_PLATFORM_ASSERT
#define LWIP_PLATFORM_ASSERT(x) \
    do {                        \
        for (;;) {              \
        }                       \
    } while (0)
#endif

/* 使用 C 标准 stdint/stddef 类型，不需要自定义基本类型 */
#define LWIP_NO_STDDEF_H 0
#define LWIP_NO_STDINT_H 0
#define LWIP_NO_INTTYPES_H 0
#define LWIP_NO_LIMITS_H 0
#define LWIP_NO_CTYPE_H 0

/* errno 由 lwip 提供（LWIP_PROVIDE_ERRNO），无需 <errno.h> */

#endif /* LWIP_ARCH_CC_H */
