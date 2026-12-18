/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * board/d1/board.h — 全志 D1（Lichee RV Nezha CM）板级参数
 *
 * 【参数化占位——当前不得用于真实构建】
 *
 * 下面的数值是社区一致说法（见 docs/hardware-bench.md「待核实」清单），
 * D1 手册原文尚未直接核对（linux-sunxi.org 宕机期间无法引用）。
 * 按手册核对并升级为已核实之前，BOARD=d1 只用来证明地址参数化
 * 能够通过编译，绝不用于烧录或运行。
 *
 * 地址语义：
 *   BOARD_DRAM_BASE    DRAM 起点——mmu.c/user.c 的内核映射与页表从此起算
 *   BOARD_KERNEL_LOAD  内核装载地址——链接脚本用（OpenSBI 之后留 2 MiB，
 *                      与 qemu_virt 的偏移约定一致，最终值以实际 BSP 为准）
 *   BOARD_UART_BASE    16550 兼容 UART 基址（sunxi 系列在 0x0250_0000 一带）
 *   BOARD_HAS_PCI      D1 无 PCIe ECAM：kmain 的 pci_discover 与 ECAM 映射
 *                      被编译期剔除
 */
#ifndef DONOS_BOARD_D1_H
#define DONOS_BOARD_D1_H

#define BOARD_DRAM_BASE     0x40000000
#define BOARD_KERNEL_LOAD   0x40200000
#define BOARD_UART_BASE     0x02500000
#define BOARD_HAS_PCI       0
#define BOARD_PCI_ECAM_BASE 0

#endif /* DONOS_BOARD_D1_H */
