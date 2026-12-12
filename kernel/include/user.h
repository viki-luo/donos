/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * kernel/user.h — 用户上下文（C-02）架构无关接口与用户地址布局
 *
 * 每个用户上下文拥有一块私有用户地址空间：
 *   code @ KERNEL_USER_CODE_VA   0x400000   U+RX（一页，用户代码）
 *   stack @ KERNEL_USER_STACK_VA 0x401000   U+RW+NX（一页，向下增长）
 * 内核 VA 不落这两页；内核保留恒等映射并以 supervisor 权限访问。
 * 每个用户上下文的页表私有：A 上下文看不到 B 上下文的页。
 */
#ifndef DONOS_KERNEL_USER_H
#define DONOS_KERNEL_USER_H

#include <stdint.h>

#define KERNEL_USER_CODE_VA   0x0000000000400000ULL
#define KERNEL_USER_STACK_VA  0x0000000000401000ULL
#define KERNEL_USER_STACK_TOP (KERNEL_USER_STACK_VA + 0x1000ULL)

/* 返回 frame 的恒等映射地址（内核写用户镜像用）；which: 0=code, 1=stack */
void *arch_user_frame(unsigned slot, unsigned which);

#endif
