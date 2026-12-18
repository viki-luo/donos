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
 *   BOARD_UART_BASE    DW_apb_uart 基址
 *   BOARD_UART_IO_WIDTH / BOARD_UART_REG_SHIFT
 *                      寄存器访问宽度与步长——D1 的 uart 节点声明
 *                      reg-io-width=4、reg-shift=2（32 位访问，偏移<<2）；
 *                      QEMU virt 是 1 字节、无移位
 *   BOARD_HAS_PCI      D1 无 PCIe ECAM：kmain 的 pci_discover 与 ECAM 映射
 *                      被编译期剔除
 *
 * 【已核实（mainline Linux DTS，torvalds/linux
 *   arch/riscv/boot/dts/allwinner/sunxi-d1s-t113.dtsi）】
 *   uart0 = serial@0x02500000（io-width 4、shift 2，16550 兼容 DW_apb_uart）；
 *   DRAM 经 mbus dma-ranges = 0x40000000 起（2 GB 窗口）；
 *   C906 mmu-type = "riscv,sv39"、isa = rv64imafdc；
 *   Nezha 控制台 serial0:115200n8（uart0 在 PB8/PB9）；
 *   I²C2 = 0x02502800（PB0/PB1，Nezha 已启用——AS5600 候选落点）。
 * 【仍未核实】PWM 控制器基址（mainline 暂无该节点）、
 *   fw_dynamic 与 BOOT0 的衔接、引脚复用表的 PWM 功能项。
 */
#ifndef DONOS_BOARD_D1_H
#define DONOS_BOARD_D1_H

#define BOARD_DRAM_BASE     0x40000000
#define BOARD_KERNEL_LOAD   0x40200000
#define BOARD_UART_BASE     0x02500000
#define BOARD_UART_IO_WIDTH 4
#define BOARD_UART_REG_SHIFT 2
#define BOARD_HAS_PCI       0
#define BOARD_PCI_ECAM_BASE 0

#endif /* DONOS_BOARD_D1_H */
