#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# size.sh - reproducible image and static-memory budget gate
#
# Uses ELF allocated sections rather than host objcopy output. The installed
# GNU objcopy handles x86_64 but cannot strip the riscv64 ELF, so comparing
# stripped files would silently use two different definitions of "size".
set -euo pipefail

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$ROOT"

if [ -d /ucrt64/bin ]; then
        export PATH=/usr/bin:/bin:/ucrt64/bin:$PATH
fi

# Budgets are deliberately above the measured baseline but close enough to
# catch accidental growth. All values are bytes.
#
# 两套预算：发布镜像（SELFTEST=0）不含任何证据代码，因此限额明显更紧。
# 证据构建保留更松的额度 —— 它是工具，不是产品。
SELFTEST="${SELFTEST:-0}"

if [ "$SELFTEST" = "1" ]; then
        # 自检构建是工具不是产品：C-01 的自检与测试栈涨约 32 KiB；
        # C-02 的用户态机制（上下文/页表/TSS/用户程序与断言）再涨；
        # R4 的故障注入与协议恢复测试继续增加证据代码：
        # x86_64 load 352,276、static 245,760；riscv64 load 276,640、
        # static 245,760（CI 实测）。
        # 预算按页对齐上调，仍保留余量捕捉意外膨胀。
        # 注意：两个引导路径都把 .bss 并进文件承载的 .data（x86 PVH 只
        # 映射 FileSiz>0 的段），用户帧池因此计入 load/static_ram 口径。
        # C-04 endpoint wait park/wake（context state + dual-arch syscall/trap
        # wiring + C-04c/d probes）按 CI 实测再上调：x86 load 401,428 /
        # static 266,240；rv load 321,696 / static 262,144。预算按页对齐
        # 上调，仍保留余量捕捉意外膨胀。
        # C-04e/C-04f（two-waiter wake + endpoint-loss resolution，12+5 项断言）
        # 再上调：本地 clang 23 实测 x86 load 413,716 / rv load 334,008；
        # CI 基线值（401,428 / 321,696）来自 clang 18，故本地增量略高于 CI，
        # 注释保留本地实测值。预算按页对齐上调并保留余量。
        X86_LOAD_MAX=$((412 * 1024))
        X86_STATIC_MAX=$((268 * 1024))
        X86_STACK_MAX=$((64 * 1024))
        RV_LOAD_MAX=$((330 * 1024))
        RV_STATIC_MAX=$((256 * 1024))
        RV_STACK_MAX=$((72 * 1024))
        BUILD_SUBDIR="selftest"
else
        # 发布镜像：证据代码已剥离，超出下面这些数字就说明有东西又混进来了。
        # C-02 把用户态机制（user.o text ≈1.5 KiB + 每上下文用户页表/帧池
        # 48-52 KiB）编入发布镜像——它是机制不是证据。两个引导路径都把
        # .bss 并进文件承载的 .data（x86 PVH 只映射 FileSiz>0 的段；rv
        # 的链接脚本合并输出段），因此帧池计入 load 与 static_ram。
        # R3/R4 评审后，位置任务引擎（kernel/task.c）与外部大脑链路
        # （kernel/brainlink.c）作为产品机制同样编入发布镜像（约 4 KiB/架），
        # 预算按实测上调：x86 load 241,684 / static 204,800；
        # rv load 163,856 / static 204,816。
        # C-04 端点机制在发布镜像同样编入（4 槽 × 16 条 × 144 B FIFO +
        # 几条断言）而非测试代码，按实测再上调：x86 load 253,972 / static
        # 217,088；rv load 176,144 / static 210,944。
        # C-04 WAITING park/wake 同样是产品机制（context 状态/等待字段 +
        # endpoint ready/peek/consume + 双架构 syscall/trap 接线）编入发布
        # 镜像，x86 load 实测 258,068，仅超 252 KiB 预算 20 字节，按页对齐
        # 上调到 256 KiB 并保留余量。rv release 未超预算，不动。
        X86_LOAD_MAX=$((256 * 1024))
        X86_STATIC_MAX=$((216 * 1024))
        X86_STACK_MAX=$((64 * 1024))
        RV_LOAD_MAX=$((176 * 1024))
        RV_STATIC_MAX=$((208 * 1024))
        RV_STACK_MAX=$((72 * 1024))
        BUILD_SUBDIR=""
fi

num_section() {
        size -A "$1" | awk -v name="$2" '$1 == name { print $2; found=1 } END { if (!found) print 0 }'
}

sym_hex() {
        # Drain nm even after a match; an early exit can trip pipefail via SIGPIPE.
        nm -n "$1" | awk -v name="$2" '$3 == name && !found { print $1; found=1 }'
}

hex_to_dec() {
        printf '%d' "$((16#$1))"
}

check_le() {
        local arch="$1" label="$2" value="$3" limit="$4"
        if [ "$value" -le "$limit" ]; then
                printf '  ok   %s %s = %s bytes <= %s\n' "$arch" "$label" "$value" "$limit"
        else
                printf '  FAIL %s %s = %s bytes > %s\n' "$arch" "$label" "$value" "$limit"
                failures=$((failures + 1))
        fi
}

measure() {
        local arch="$1"
        local image="${IMAGE_ROOT:-build}/$1${BUILD_SUBDIR:+/$BUILD_SUBDIR}/donos.bin"
        local text rodata data note load bss_start bss_end bss stack_bottom stack_top stack page_tables static_ram

        test -s "$image" || { echo "missing image: $image" >&2; exit 1; }

        text=$(num_section "$image" .text)
        rodata=$(num_section "$image" .rodata)
        data=$(num_section "$image" .data)
        note=$(num_section "$image" .note.xen)
        load=$((text + rodata + data + note))

        bss_start=$(sym_hex "$image" __bss_start)
        bss_end=$(sym_hex "$image" __bss_end)
        bss=$(( $(hex_to_dec "$bss_end") - $(hex_to_dec "$bss_start") ))

        stack_bottom=$(sym_hex "$image" stack_bottom)
        stack_top=$(sym_hex "$image" stack_top)
        if [ -z "$stack_bottom" ]; then
                stack_bottom=$(sym_hex "$image" __stack_bottom)
                stack_top=$(sym_hex "$image" __stack_top)
        fi
        stack=$(( $(hex_to_dec "$stack_top") - $(hex_to_dec "$stack_bottom") ))

        if [ "$arch" = x86_64 ]; then
                # PML4 + PDPT + PD at fixed physical addresses 0x70000..0x72fff.
                page_tables=$((3 * 4096))
                # x86 .data is file-backed and already contains .bss + stack.
                static_ram=$((data + page_tables))
                check_le "$arch" load_image "$load" "$X86_LOAD_MAX"
                check_le "$arch" static_ram "$static_ram" "$X86_STATIC_MAX"
                check_le "$arch" stack_reservation "$stack" "$X86_STACK_MAX"
        else
                # Sv39 tables are linker-allocated inside .bss and therefore
                # already counted in data. The stack follows .data separately.
                page_tables=$((4 * 4096))
                static_ram=$((data + stack))
                check_le "$arch" load_image "$load" "$RV_LOAD_MAX"
                check_le "$arch" static_ram "$static_ram" "$RV_STATIC_MAX"
                check_le "$arch" stack_reservation "$stack" "$RV_STACK_MAX"
        fi

        printf '  size %s: text=%s rodata=%s data=%s bss=%s stack=%s page_tables=%s load=%s static_ram=%s\n' \
               "$arch" "$text" "$rodata" "$data" "$bss" "$stack" "$page_tables" "$load" "$static_ram"
}

failures=0
if [ "$SELFTEST" = "1" ]; then
        echo '=== image and static-memory budgets (SELFTEST=1, evidence build) ==='
else
        echo '=== image and static-memory budgets (release, no evidence code) ==='
fi
measure x86_64
measure riscv64
printf '  size failures = %s\n' "$failures"
exit "$failures"
