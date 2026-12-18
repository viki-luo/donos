/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * board/qemu_virt/board.h — QEMU virt 板级参数（riscv64 默认板卡）
 *
 * 这些值与 QEMU virt 机器模型一致，是 DONos riscv64 全部门禁
 * 实际验证过的配置。换板 = 新建一个 board/<name>/board.h 并以
 * BOARD=<name> 构建；地址语义见 board/d1/board.h 的注释。
 */
#ifndef DONOS_BOARD_QEMU_VIRT_H
#define DONOS_BOARD_QEMU_VIRT_H

#define BOARD_DRAM_BASE     0x80000000   /* DRAM 起点：C 代码映射与页表用 */
#define BOARD_KERNEL_LOAD   0x80200000   /* 内核装载地址：DRAM_BASE + 2 MiB
                                          * （OpenSBI fw_dynamic 的跳转偏移，
                                          * 链接脚本用，无后缀整数） */
#define BOARD_UART_BASE     0x10000000   /* 16550 兼容 UART */
#define BOARD_UART_IO_WIDTH 1            /* 寄存器访问宽度（字节） */
#define BOARD_UART_REG_SHIFT 0           /* 寄存器步长：offset << SHIFT */
#define BOARD_HAS_PCI       1            /* QEMU virt 有 PCIe ECAM */
#define BOARD_PCI_ECAM_BASE 0x30000000

#endif /* DONOS_BOARD_QEMU_VIRT_H */
