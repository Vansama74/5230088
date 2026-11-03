/**
 * @file    sys_arch.h
 * @brief   LwIP 系统抽象：NO_SYS=1 轮询模式，无 OS 层
 *
 * NO_SYS=1 时 lwip 不使用互斥量/邮箱/线程，本文件只需存在占位。
 * sys_now() 由 pl_net_adapt.c 提供（唯一允许包含 lwip 头与调用 pl_tick 的文件）。
 */

#ifndef LWIP_ARCH_SYS_ARCH_H
#define LWIP_ARCH_SYS_ARCH_H

/* NO_SYS=1：无 sys_sem/sys_mbox/sys_thread 类型 */

#endif /* LWIP_ARCH_SYS_ARCH_H */
