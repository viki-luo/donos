#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
#
# falsify-p0-config.sh — 证明「配置戳」不是装饰
#
# 做法：从当前 Makefile 生成一个**去掉配置戳**的变异副本，用它在同一个
# 输出目录里先编 BRAIN=robot、再编 BRAIN=minimal，然后数镜像里的机器人层
# 符号。
#
#   有配置戳 → 切回 minimal 后符号为 0（检查通过）
#   无配置戳 → 切回 minimal 后符号仍为 5（缺陷复现，正是 v0.7.0 的样子）
#
# 只有第二种结果出现过，`check-brain-variants` 才不是一条永远为真的门禁。
#
# 自包含：变异副本在临时目录里生成，不依赖任何预先存在的文件。
set -u

export PATH=/usr/bin:/bin:/ucrt64/bin:$PATH

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$ROOT" || exit 1

ARCH=${ARCH:-x86_64}
MUTANT=build/Makefile-nostamp

mkdir -p build

# 去掉 .o 规则里的配置戳前置依赖，并让戳本身恒定不变。
sed -e 's/ $(CONFIG_STAMP) | dirs/ | dirs/g' \
    -e 's/^CONFIG_TEXT :=.*/CONFIG_TEXT := mutant-disabled/' \
    -e 's/^CONFIG_STAMP := .*/CONFIG_STAMP := build\/mutant-stamp/' \
    Makefile > "$MUTANT" || exit 1

if grep -q '$(CONFIG_STAMP) | dirs' "$MUTANT"; then
        echo "变异失败：配置戳仍在规则里"; exit 1
fi

rm -rf "build/$ARCH"

make -f "$MUTANT" ARCH="$ARCH" SELFTEST=0 BRAIN=robot >/dev/null 2>&1 || {
        echo "变异构建失败（robot）"; exit 1; }
robot_syms=$(nm "build/$ARCH/donos.bin" 2>/dev/null |
             grep -Ec ' T (leg_ik|gait_step|path_step_circle|quad_step|control_install)$')

make -f "$MUTANT" ARCH="$ARCH" SELFTEST=0 BRAIN=minimal >/dev/null 2>&1 || {
        echo "变异构建失败（minimal）"; exit 1; }
after_syms=$(nm "build/$ARCH/donos.bin" 2>/dev/null |
             grep -Ec ' T (leg_ik|gait_step|path_step_circle|quad_step|control_install)$')

printf '无配置戳: robot=%s 切回minimal=%s\n' "$robot_syms" "$after_syms"

# 缺陷是否复现：切回 minimal 后**仍**带 robot 符号。
if [ "$after_syms" -eq 0 ]; then
        echo "FAIL 变异体没有复现缺陷 —— 这条门禁测不到配置切换"
        exit 1
fi

echo "  ok   无配置戳时缺陷复现（切回 minimal 仍带 $after_syms 个 robot 符号）"

rm -f "$MUTANT" build/mutant-stamp
