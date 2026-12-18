# SPDX-License-Identifier: GPL-2.0-only
# DONos — 构建系统
#
# 工具链：clang + lld（能输出裸机 ELF），nasm，qemu
# 用法：
#   make              # 构建
#   make DRIVERS=wheel # 构建带车轮适配器的固件（none / wheel / joint / wheel,joint）
#   make run          # 在 QEMU 中运行
#   make debug        # 启动 QEMU 等待 gdb
#   make clean

ARCH      ?= x86_64
# 默认目标必须显式声明：配置文件里出现的第一条规则会成为默认目标，
# 而配置戳规则排在 all 之前 —— 一旦忘记这一点，裸 `make` 只会生成戳，
# 不编译任何东西，而子 make 的 `>/dev/null` 会让这个失败完全静默。
.DEFAULT_GOAL := all
# SELFTEST=1：把自检与基准编进镜像（用于验证）；默认 0 构建发布镜像。
# 两者输出到不同目录，互不覆盖，因此 make check 与发布构建可以先后共存。
SELFTEST  ?= 0
# BOARD：riscv64 的板级配置（arch/riscv64/board/<name>/board.h）。
# 默认 qemu_virt —— 全部门禁验证过的配置；换板只换 board.h 的数值。
# 地址清单与未核实项见 docs/hardware-bench.md「待核实」。
BOARD     ?= qemu_virt
BUILD     ?= build/$(ARCH)$(if $(filter 1,$(SELFTEST)),/selftest,)
OUT       := donos.bin

# ---------------------------------------------------------------------
# 目标三元组：裸机，无宿主 ABI
# ---------------------------------------------------------------------
TARGET_TRIPLE := $(ARCH)-unknown-none-elf

CC        := clang
LD        := clang
AS        := nasm

# 工具名在不同宿主间不一致：MSYS2 只有 GNU binutils（nm/size），
# Linux CI 装了 llvm 包才有 llvm-nm/llvm-size。优先 llvm-*，缺失时
# 退回 GNU 同名工具，保证两个环境都能跑 make size 与 make check。
# Tool names differ across hosts: MSYS2 has only GNU binutils (nm/size),
# while Linux CI installs the llvm package (llvm-nm/llvm-size). Prefer
# llvm-*, fall back to GNU so both environments work.
NM   := $(shell command -v llvm-nm 2>/dev/null || command -v nm 2>/dev/null || echo nm)
SIZE := $(shell command -v llvm-size 2>/dev/null || command -v size 2>/dev/null || echo size)

# ---------------------------------------------------------------------
# 架构相关参数。base/ 的编译选项与架构无关，只有这一段随 ARCH 变化。
# ---------------------------------------------------------------------
ifeq ($(ARCH),x86_64)
# `-mcmodel=kernel` 的语义是「代码与数据都在高半区 0xFFFF8000_00000000 附近」，
# 它用 R_X86_64_32S 表达绝对地址。但本内核由链接脚本放在 1 MiB 低地址，
# 而发行版 lld 会拒绝「32S 落在可合并段（.rodata.str1.1，SHF_MERGE）里的
# 局部符号」—— 报 "relocation R_X86_64_32S cannot be used against local
# symbol; recompile with -fPIC"。MSYS2 的 lld 23 恰好接受，于是同一棵树
# 在本机能链、在 CI 上不能链。
#
# medium 模型：代码仍用 PC 相对，数据引用改为 64 位绝对，段名不变
# （.rodata/.bss 仍被链接脚本按名字收集），任何地址都能链。
ARCH_CFLAGS := -mcmodel=medium -mno-red-zone -mno-sse -mno-sse2 -mno-mmx \
               -mgeneral-regs-only
QEMU        := qemu-system-x86_64
QEMUFLAGS   := -m 256M -serial stdio -display none -no-reboot -no-shutdown
LDSCRIPT    := arch/$(ARCH)/linker.ld
else ifeq ($(ARCH),riscv64)
# rv64imac：无浮点扩展，基座本就不碰浮点
ARCH_CFLAGS := -march=rv64imac -mabi=lp64 -mcmodel=medany -mno-relax
QEMU        := qemu-system-riscv64
QEMUFLAGS   := -machine virt -bios default -m 256M -serial stdio \
               -display none -no-reboot
# 链接脚本由模板经预处理器生成（板级装载地址），见 linker.ld.in。
LDSCRIPT    := $(BUILD)/linker.ld
else
$(error 不支持的 ARCH=$(ARCH)，可选 x86_64 / riscv64)
endif

CFLAGS    := --target=$(TARGET_TRIPLE) \
             -std=gnu11 -O2 -g \
             -ffreestanding -fno-stack-protector \
             -fno-pic -fno-pie \
             $(ARCH_CFLAGS) \
             -Wall -Wextra -Werror \
             -Ibase/include -Ibrain/include -Imonitor/include -Idrivers/include \
             -Ikernel/include -Iarch/$(ARCH)/include

# 用 clang 驱动链接，它会按 --target 选择 ELF 模式并使用 lld。
# 直接调 ld.lld 在 MSYS2 上会误用 PE 驱动。
#
# `-no-pie` 不能省：发行版（Ubuntu 的 clang/gcc）默认把可执行文件链成 PIE，
# 而 PIE 里 `-mcmodel=kernel` 产生的 R_X86_64_32S 绝对重定位是非法的 ——
# lld 会报 "relocation R_X86_64_32S cannot be used against local symbol;
# recompile with -fPIC"。编译期的 -fno-pie 只影响代码生成，不改变链接器
# 对输出类型的默认选择，所以必须在链接命令里再明确一次。
# `-no-pie` 与 `-Wl,--no-pie` 同时给：前者是驱动层开关，后者直接落到 ld.lld。
#
# 为什么两个都要：发行版 clang（Ubuntu）默认把可执行文件链成 PIE，而
# `-mcmodel=kernel/medium` 产生的 R_X86_64_32(S) 绝对重定位在 PIE 里是
# 非法的，lld 报 "cannot be used against local symbol; recompile with -fPIC"。
# 实测本机 clang 23 会把 `-no-pie` 转给 lld（产物是 EXEC），但 CI 的
# clang 18 没转，于是同一棵树在 CI 上失败。把标志同时写进 `-Wl,`，
# 无论驱动怎么处理，链接器一定看得到。
LDFLAGS   := --target=$(TARGET_TRIPLE) -nostdlib -fuse-ld=lld -no-pie \
             -Wl,--no-pie \
             -Wl,-T,$(LDSCRIPT) -Wl,--no-rosegment \
             -Wl,-Map,$(BUILD)/kernel.map

ASFLAGS   := -f elf64 -g -F dwarf

# make BOOT_TRACE=1 打开引导阶段单字母标记（A/B/C/D），用于定位卡在哪一步
ifdef BOOT_TRACE
ASFLAGS   += -DBOOT_TRACE
endif

# make FAULT_TEST=1 在自检之后故意触发一次页错误，验证异常处理器。
# 这是唯一一件「故意让内核崩」的开关，默认关闭。
ifdef FAULT_TEST
CFLAGS    += -DFAULT_TEST
endif

# ---------------------------------------------------------------------
# 源文件
#
# 证据代码（自检、基准、故障探针）只在 SELFTEST=1 时编入。
# 理由：自检是证明手段，不是产品的一部分。把它无条件链进发布镜像，
# 会让每个部署都背着几十 KB 的测试代码 —— 而微内核的价值恰恰是「小」。
# ---------------------------------------------------------------------
# 大脑分两层：
#   minimal  只含 live 演示真正用到的那一个大脑（brain.c）
#   robot    再加上控制律、运动学、轨迹、步态、四足
#
# 为什么要有这个开关：发布镜像曾经无条件链入整套参考大脑 ——
# 一个只想要基座的用户，烧进去的固件里带着四足步态。
# 与「证据不随固件出货」是同一类错误：未经选择的代码进了产品。
# 目标固件默认不带任何设备适配器：一台没有轮子的板子不应凭空获得
# 轮子代码，默认更不能要求存在某个具体设备驱动。
# DRIVERS=wheel|joint|wheel,joint 才把对应适配器编进镜像。
DRIVERS ?= none
DRIVER_SRCS :=
ifeq ($(DRIVERS),wheel)
DRIVER_SRCS := drivers/motion/wheel_adapter.c
else ifeq ($(DRIVERS),joint)
DRIVER_SRCS := drivers/motion/joint_adapter.c
else ifeq ($(DRIVERS),wheel,joint)
DRIVER_SRCS := drivers/motion/wheel_adapter.c drivers/motion/joint_adapter.c
else ifneq ($(DRIVERS),none)
$(error 不支持的 DRIVERS=$(DRIVERS)，可选 none / wheel / joint / wheel,joint)
endif

BRAIN ?= minimal
BRAIN_MINIMAL := brain/brain.c
BRAIN_ROBOT   := brain/control.c brain/handover.c brain/kinematics.c \
                 brain/trajectory.c brain/gait.c brain/quadruped.c

ifeq ($(BRAIN),robot)
BRAIN_SRCS := $(BRAIN_MINIMAL) $(BRAIN_ROBOT)
else ifeq ($(BRAIN),minimal)
BRAIN_SRCS := $(BRAIN_MINIMAL)
else
$(error 不支持的 BRAIN=$(BRAIN)，可选 minimal / robot)
endif

# 每个架构的「仅自检」文件不同：riscv64 的 mmu.c 是真正的建表代码
# （无条件需要），而 x86_64 的 mmu.c 只是探测辅助。
ifeq ($(ARCH),x86_64)
# kernel/task.c 与 kernel/brainlink.c 是产品机制（R3/R4），已从自检专用
# 列表拆出：SELFTEST=0 的发布镜像同样编入。见 check-brainlink-release。
SELFTEST_ONLY_C := base/verify.c base/bench.c brain/brain_verify.c \
                   monitor/monitor_verify.c \
                   arch/x86_64/mmu.c arch/x86_64/mmu_verify.c \
                   kernel/kernel_verify.c
SELFTEST_ONLY_PROBE := arch/x86_64/mmu_probe.asm arch/x86_64/syscall_probe.asm
else
SELFTEST_ONLY_C := base/verify.c base/bench.c brain/brain_verify.c \
                   monitor/monitor_verify.c arch/riscv64/mmu_verify.c \
                   kernel/kernel_verify.c
SELFTEST_ONLY_PROBE := arch/riscv64/mmu_probe.S
endif

C_SRCS := $(filter-out $(SELFTEST_ONLY_C), \
            $(wildcard base/*.c) \
            $(wildcard kernel/*.c) \
            $(BRAIN_SRCS) \
            $(wildcard monitor/*.c) \
            $(wildcard drivers/*.c) \
            $(DRIVER_SRCS) \
            $(wildcard arch/$(ARCH)/*.c))

# x86_64 用 nasm（.asm）；riscv64 用 clang 汇编（.S）
ASM_SRCS := $(filter-out arch/$(ARCH)/mmu_probe.asm arch/$(ARCH)/syscall_probe.asm, \
              $(wildcard arch/$(ARCH)/*.asm))
S_SRCS   := $(filter-out arch/$(ARCH)/mmu_probe.S, \
              $(wildcard arch/$(ARCH)/*.S))

# 故障注入探针只在自检构建里链接：它们的存在本身就是为了故意违约。
ifeq ($(SELFTEST),1)
CFLAGS   += -DDONOS_SELFTEST=1
C_SRCS   += $(SELFTEST_ONLY_C)
ifneq ($(filter %.asm,$(SELFTEST_ONLY_PROBE)),)
ASM_SRCS += $(SELFTEST_ONLY_PROBE)
else
S_SRCS   += $(SELFTEST_ONLY_PROBE)
endif
endif

# ---------------------------------------------------------------------
# 配置戳：ARCH / SELFTEST / BRAIN 任一变化都让已有对象失效。
#
# 这三个变量决定**哪些源文件参与编译**，却不改变输出目录。早先构件的
# 时间戳都比新源文件新，于是 `BRAIN=robot` 编出的对象在切回 `minimal`
# 之后仍被复用，链接出的镜像继续带着 leg_ik / quad_step ——
# 门禁测到的配置与实际镜像不是同一件事。
#
# 内容不变时不重写这个文件：否则每次 make 都会刷新它，触发无谓的全量重编。
# ---------------------------------------------------------------------
CONFIG_STAMP := $(BUILD)/.build-config

CONFIG_TEXT := ARCH=$(ARCH) SELFTEST=$(SELFTEST) BRAIN=$(BRAIN) DRIVERS=$(DRIVERS) BOARD=$(BOARD)

# 用具名规则而不是解析期 $(shell)：$(shell) 一旦在别的宿主上失败，
# 戳文件就不会存在，而所有目标文件都把它列为前置依赖，make 会立刻以
# 「没有规则可制作目标」退出 —— 那种「几秒内 exit 2」正是不可诊断的失败。
# 规则永远可用，且只在内容真的变化时重写文件。
$(CONFIG_STAMP): FORCE
	@mkdir -p $(BUILD)
	@prev=$$(cat '$@' 2>/dev/null); \
	if [ "$$prev" != '$(CONFIG_TEXT)' ]; then \
		printf '%s\n' '$(CONFIG_TEXT)' > '$@'; \
	fi

FORCE:

C_OBJS   := $(patsubst %.c,$(BUILD)/%.o,$(C_SRCS))
ASM_OBJS := $(patsubst %.asm,$(BUILD)/%.o,$(ASM_SRCS))
S_OBJS   := $(patsubst %.S,$(BUILD)/%.o,$(S_SRCS))

OBJS := $(ASM_OBJS) $(S_OBJS) $(C_OBJS)

# 头文件依赖由编译器自己写出（-MMD -MP），不再手工维护。
# 没有它，改一个头文件（例如往枚举里加值）不会让包含它的 .o 失效：
# 本地增量构建继续用旧对象而通过，CI 干净构建才暴露 -Wswitch。
# 两处跑的其实不是同一棵树 —— 这正是本文件反复要避免的那类错误。
DEPFILES := $(patsubst %.o,%.d,$(C_OBJS))
ifeq ($(ARCH),riscv64)
CFLAGS   += -Iarch/riscv64/board/$(BOARD)
endif
CFLAGS   += -MMD -MP
-include $(DEPFILES)

# ---------------------------------------------------------------------
.PHONY: all run debug clean size dirs check FORCE

all: $(BUILD)/$(OUT)

dirs:
	@mkdir -p $(BUILD)/base $(BUILD)/arch/$(ARCH)

$(BUILD)/%.o: %.c $(CONFIG_STAMP) | dirs
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/%.o: %.asm $(CONFIG_STAMP) | dirs
	@mkdir -p $(dir $@)
	$(AS) $(ASFLAGS) $< -o $@

$(BUILD)/%.o: %.S $(CONFIG_STAMP) | dirs
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/$(OUT): $(OBJS) $(CONFIG_STAMP) $(LDSCRIPT)
	$(LD) $(LDFLAGS) -o $@ $(OBJS)
	@echo "=== 构建完成: $@ ==="

# riscv64：链接脚本由模板经预处理器生成（板级 BOARD_KERNEL_LOAD）。
# board.h 变化会让脚本重生成，进而重链。
ifeq ($(ARCH),riscv64)
$(BUILD)/linker.ld: arch/riscv64/linker.ld.in \
                    arch/riscv64/board/$(BOARD)/board.h $(CONFIG_STAMP) | dirs
	$(CC) -E -P -x c -Iarch/riscv64/board/$(BOARD) $< -o $@
endif

run: $(BUILD)/$(OUT)
	$(QEMU) -kernel $< $(QEMUFLAGS)

debug: $(BUILD)/$(OUT)
	$(QEMU) -kernel $< $(QEMUFLAGS) -s -S

size: $(BUILD)/$(OUT)
	$(SIZE) $<

# ---------------------------------------------------------------------
# make check —— 本地跑与 CI 相同的门禁
#
# 存在的理由：如果本地和 CI 跑的不是同一件事，CI 就会变成意外而不是保障。
# 这里检查的是「跨架构一致性」，不是绝对性能数字 —— 后者依赖宿主，
# 写进门禁会把偶发波动变成假失败。
#
# 运行时符号那条断言的是事实而不是猜测：裸机链接没有合成运行时库，
# 所以镜像里任何 undefined 符号都会在运行时跳进空地址。早先写的
# 「变量除数会产生 __udivdi3」在两个目标上都不成立（rv64imac 有 M
# 扩展、x86_64 有 divq），那条检查因此从未触发过，是空跑。真正会
# 拉进 libgcc 的是 __int128 运算缺硬件支持时（例如 rv64iac 上的
# __multi3）以及将来的软浮点。
#
# make check —— the same gate CI runs
#
# Why it exists: if local and CI run different things, CI becomes a surprise
# instead of a guarantee. It asserts cross-architecture consistency, never
# absolute performance — those depend on the host, and asserting them would
# turn jitter into false failures.
#
# The undefined-symbol assertion states a fact rather than a guess: a bare
# link has no synthetic runtime library, so any undefined symbol left in the
# image is a jump to address zero. The earlier rule ("a variable divisor emits
# __udivdi3") is false on both targets — rv64imac has the M extension and
# x86_64 has divq — so it never fired and had silently been a no-op.
# What actually drags libgcc in is __int128 arithmetic without hardware
# support (e.g. __multi3 on rv64iac), and soft float later on.
# ---------------------------------------------------------------------
bench-latency:
	@set -e; \
	$(MAKE) ARCH=x86_64 SELFTEST=1 >/dev/null; \
	$(MAKE) ARCH=riscv64 SELFTEST=1 >/dev/null; \
	rm -f build/bench-x86_64.log build/bench-riscv64.log; \
	SELFTEST=1 tools/bench.sh >/dev/null; \
	for arch in x86_64 riscv64; do \
		log=build/bench-$$arch.log; \
		grep -q '^  latency p50     :' $$log || { echo "$$arch 缺少 p50"; exit 1; }; \
		grep -q '^  latency p99     :' $$log || { echo "$$arch 缺少 p99"; exit 1; }; \
		grep -q '^  latency p99.9   :' $$log || { echo "$$arch 缺少 p99.9"; exit 1; }; \
		grep -q '^  latency max     :' $$log || { echo "$$arch 缺少 max"; exit 1; }; \
		grep -q '^  latency histogram ' $$log || { echo "$$arch 缺少直方图"; exit 1; }; \
		grep -q '^  ok   latency budget: p99.9 is below 50% of one tick$$' $$log || { echo "$$arch p99.9 超预算"; exit 1; }; \
		grep -q '^  ok   latency budget: max is below 75% of one tick$$' $$log || { echo "$$arch max 超预算"; exit 1; }; \
		echo "  ok   $$arch latency distribution"; \
	done

check:
	@set -e; \
	echo "=== 构建两个架构 / building both architectures ==="; \
	$(MAKE) ARCH=x86_64 SELFTEST=1 >/dev/null; \
	$(MAKE) ARCH=riscv64 SELFTEST=1 >/dev/null; \
	echo "=== 运行测量与压力测试 / running measurements ==="; \
	rm -f build/bench-x86_64.log build/bench-riscv64.log; \
	SELFTEST=1 tools/bench.sh >/dev/null; \
	for arch in x86_64 riscv64; do \
		log=build/bench-$$arch.log; \
		test -s $$log || { echo "缺少日志 $$log"; exit 1; }; \
		if grep -qE '^  FAIL ' $$log; then \
			echo "$$arch 自检有明确失败行"; grep -E '^  FAIL ' $$log; exit 1; \
		fi; \
		grep -qE '^  failures = 0$$' $$log || { echo "$$arch 自检失败"; grep -E '^  (FAIL|failures)' $$log; exit 1; }; \
		grep -qE '^  bench failures = 0$$' $$log || { echo "$$arch 压力测试失败"; grep -E 'bench failures' $$log; exit 1; }; \
		grep -q '^  endurance ticks = ' $$log || { echo "$$arch 缺少长期运行证据"; exit 1; }; \
		grep -q '^  storm ticks = ' $$log || { echo "$$arch 缺少中断风暴证据"; exit 1; }; \
		if [ "$$arch" = riscv64 ]; then \
			grep -q '^  ok   \.data initializer survived boot$$' $$log || { echo "riscv64 静态初值在引导清零中丢失"; exit 1; }; \
		fi; \
		grep -qE '^  monitor failures = 0$$' $$log || { echo "$$arch 监视器自检失败"; grep -E 'monitor failures' $$log; exit 1; }; \
		grep -qE '^  brain failures = 0$$' $$log || { echo "$$arch 大脑热切换自检失败"; grep -E 'brain failures' $$log; exit 1; }; \
		grep -qE '^  kernel failures = 0$$' $$log || { echo "$$arch C-01 系统调用/上下文自检失败"; grep -E 'kernel failures' $$log; exit 1; }; \
		grep -qE '^  mmu failures = 0$$' $$log || { echo "$$arch MMU 自检失败"; grep -E 'mmu failures' $$log; exit 1; }; \
		grep -q 'protection: what the MMU actually enforces' $$log || { echo "$$arch 未自报保护状态"; exit 1; }; \
		if logs=$$($(NM) build/$$arch/selftest/donos.bin 2>/dev/null | grep ' U ' | awk '{print $$2}'); \
		   [ -n "$$logs" ]; then \
			echo "$$arch 仍有未定义的运行时符号（裸机没有库可链接）:"; \
			echo "$$logs"; exit 1; \
		fi; \
		echo "  ok   $$arch"; \
	done; \
	echo "=== 全部通过 / all checks passed ==="

clean:
	rm -rf build

# ---------------------------------------------------------------------
# 独立门禁：每一项都只断言一个可证伪的事实。
# ---------------------------------------------------------------------

# 符号门禁：镜像必须存在、非空，且不含任何未定义符号。
# 裸机没有运行时库可链接，所以任何 ' U ' 符号都是运行时跳向地址零。
.PHONY: check-symbols check-docs check-release check-all check-purity \
        check-single-core check-spdx check-size check-slim check-drivers \
        check-brain-variants bench-latency fuzz check-timed-motion check-bench-log \
        check-audit-fixes check-kernel-boundary check-abi kernel-size \
        host-test sanitize
check-symbols:
	@set -e; \
	for arch in x86_64 riscv64; do \
		bin=build/$$arch/donos.bin; \
		test -s $$bin || { echo "缺少镜像 $$bin"; exit 1; }; \
		out=$$($(NM) $$bin 2>/dev/null | grep ' U ' || true); \
		if [ -n "$$out" ]; then \
			echo "$$arch 仍有未定义符号:"; echo "$$out"; exit 1; \
		fi; \
		echo "  ok   $$arch 无未定义符号"; \
	done

# 文档门禁：中英文必须成对存在，且不得残留发布占位符
check-docs:
	@set -e; \
	for pair in design conformance assessment boot device-feedback hardware-bench \
		kernel-architecture syscall-abi fault-matrix kernel-baseline \
		executor-contract; do \
		test -f docs/$$pair.md || { echo "缺少 docs/$$pair.md"; exit 1; }; \
		test -f docs/$$pair.en.md || { echo "缺少 docs/$$pair.en.md"; exit 1; }; \
	done; \
	echo "  ok   中英文文档成对"; \
	if grep -Rn 'OWNER/REPO\|@OWNER' --include='*.md' --include='*.yml' --include='*.cff' . ; then \
		echo "  仍有 OWNER/REPO 占位符（发布前必须替换）"; exit 1; \
	fi; \
	echo "  ok   无发布占位符"

# 纯净性门禁：基座只做运动控制，因此 base/base.c 里不得出现能力、行程、
# 姿态、质量这些「世界信息」的名字 —— 一旦出现，基座就开始理解世界了，
# 而「基座无状态」这条不变量正是靠「它无从理解」来成立的。
# 这条可被证伪的静态断言，不是口号：符号名一旦写进去，门禁立刻失败。
#
# brain 也在名单里（设计决定 13）：基座若能说出「大脑」这个词，
# 它就有了「谁在思考」这个概念，也就有了特权层的雏形。大脑只能是
# 基座之外的一段代码，靠普通接线与基座发生关系。
check-purity:
	@set -e; \
	if grep -nE 'cap|limit_min|limit_max|max_rate|mass|orientation|position|described|still|brain' \
		base/base.c; then \
		echo "base/base.c 出现了非运动控制的名字（基座不应理解世界）"; exit 1; \
	fi; \
	echo "  ok   base/base.c 只提到接线与原语"

# 微内核机制与运动基座的依赖边界：禁止 kernel 头文件、进程/IPC 类型和
# 系统调用表面进入 base。变异脚本逐项证明每种违规都会被拒绝。
check-abi:
	@bash tools/check-abi.sh

check-kernel-boundary:
	@bash tools/check-kernel-boundary.sh
	@bash tools/falsify-kernel-boundary.sh

# 基线测量：分别报告运动基座、微内核机制、用户服务与发布镜像，避免
# 用剥离必要 OS 机制的方式维持一个看似很小的数字。
kernel-size:
	@bash tools/kernel-size.sh

HOST_CC     ?= clang
PYTHON      ?= python3
HOST_CFLAGS := -std=gnu11 -O1 -g -Wall -Wextra -Werror \
               -Ibase/include
HOST_TEST   := build/host/test_fixed.exe

$(HOST_TEST): tests/host/test_fixed.c base/fixed.c base/include/fixed.h \
              base/include/base.h base/include/types.h
	@mkdir -p build/host
	$(HOST_CC) $(HOST_CFLAGS) tests/host/test_fixed.c base/fixed.c -o $@

# 白盒测试：整体包含 base/base.c 才能把接线表推到世代耗尽的边界。
# 四十亿次热插拔不是测试，是等；而边界行为与真跑到底读的是同一张表。
WIRE_TEST    := build/host/test_wire.exe
MONITOR_TEST := build/host/test_monitor.exe

$(WIRE_TEST): tests/host/test_wire.c base/base.c base/include/base.h \
              base/include/types.h
	@mkdir -p build/host
	$(HOST_CC) $(HOST_CFLAGS) tests/host/test_wire.c -o $@

$(MONITOR_TEST): tests/host/test_monitor.c monitor/monitor.c base/quat.c \
                 monitor/include/monitor.h base/base.c base/object.c base/fixed.c \
                 base/include/base.h base/include/object.h base/include/fixed.h \
                 base/include/quat.h
	@mkdir -p build/host
	$(HOST_CC) $(HOST_CFLAGS) -Imonitor/include tests/host/test_monitor.c base/quat.c -o $@

# 姿态积分与行程限位的宿主边界：期望值全部手算，不回读实现。
QUAT_TEST := build/host/test_quat.exe

# 真实设备挂接：证明实测来自设备而不是命令的副本。
DEVICE_TEST := build/host/test_device.exe

# 定时运动：到期、零速请求、驱动接受与反馈确认停止分别验证。
TIMED_TEST := build/host/test_timed.exe

# 长程不变量浸泡：序号不回绕、成功时间不倒退、任务不跨命令继承。
SOAK_TEST := build/host/test_soak.exe

$(SOAK_TEST): tests/host/test_soak.c base/base.c base/fixed.c base/quat.c \
              base/object.c base/include/object.h base/include/motion_device.h
	@mkdir -p build/host
	$(HOST_CC) $(HOST_CFLAGS) tests/host/test_soak.c -o $@

# 审查修复回归：非法姿态、INT64_MIN 溢出、设备更换后旧停止确认。
AUDIT_TEST := build/host/test_audit.exe

$(AUDIT_TEST): tests/host/test_audit.c base/base.c base/fixed.c base/quat.c \
               base/object.c drivers/motion/wheel_adapter.c \
               drivers/motion/joint_adapter.c base/include/object.h \
               base/include/fixed.h base/include/motion_device.h \
               drivers/include/wheel_adapter.h drivers/include/joint_adapter.h
	@mkdir -p build/host
	$(HOST_CC) $(HOST_CFLAGS) -Idrivers/include tests/host/test_audit.c -o $@

$(TIMED_TEST): tests/host/test_timed.c base/base.c base/fixed.c base/quat.c \
               base/object.c base/include/object.h base/include/motion_device.h
	@mkdir -p build/host
	$(HOST_CC) $(HOST_CFLAGS) tests/host/test_timed.c -o $@

# 车轮适配器：轮径/减速比/编码器换算只在适配器里，物件侧仍是 m/s。
WHEEL_TEST := build/host/test_wheel.exe

# 关节适配器与串联链：一条接线一个关节，链条由参照系表达。
JOINT_TEST := build/host/test_joint.exe

# 定点正余弦：关节角写成姿态四元数需要它。
SINCOS_TEST := build/host/test_sincos.exe

$(SINCOS_TEST): tests/host/test_sincos.c base/fixed.c
	@mkdir -p build/host
	$(HOST_CC) $(HOST_CFLAGS) tests/host/test_sincos.c -o $@

# 控制回路：只读实测、只发原语。
CONTROL_TEST := build/host/test_control.exe

# 控制律热插拔：换命令来源，不搬状态。
HANDOVER_TEST := build/host/test_handover.exe

# 多关节协调：一条腿是两条接线，足端位置由大脑用实测角度算出。
GAIT_TEST := build/host/test_gait.exe

# 逆运动学与足端轨迹：说「足端去这里」，系统到达那里。
FOOT_TEST := build/host/test_foot.exe

# 连续足端轨迹：目标在动，误差界由 v/K 推出。
TRACK_TEST := build/host/test_track.exe

# 形态无关控制探针：同一份代码驱动两种互不相干的形态。
# 它证明的是基座 + 标准的下界，不是大脑的写法示范（见文件头注释）。
FORMBLIND_PROBE := build/host/probe_formblind.exe

# 四足步态：八条接线、支撑相不滑行、对角小跑。
QUAD_TEST := build/host/test_quad.exe

$(QUAD_TEST): tests/host/test_quad.c brain/quadruped.c brain/kinematics.c \
              brain/control.c brain/handover.c brain/include/quadruped.h
	@mkdir -p build/host
	$(HOST_CC) $(HOST_CFLAGS) -Ibrain/include tests/host/test_quad.c -o $@

$(FORMBLIND_PROBE): tests/host/probe_formblind.c base/base.c base/fixed.c \
                    base/quat.c base/object.c
	@mkdir -p build/host
	$(HOST_CC) $(HOST_CFLAGS) tests/host/probe_formblind.c -o $@

$(TRACK_TEST): tests/host/test_track.c brain/trajectory.c brain/kinematics.c \
               brain/control.c brain/handover.c brain/include/trajectory.h
	@mkdir -p build/host
	$(HOST_CC) $(HOST_CFLAGS) -Ibrain/include tests/host/test_track.c -o $@

$(FOOT_TEST): tests/host/test_foot.c brain/kinematics.c brain/control.c \
              brain/handover.c brain/include/kinematics.h
	@mkdir -p build/host
	$(HOST_CC) $(HOST_CFLAGS) -Ibrain/include tests/host/test_foot.c -o $@

$(GAIT_TEST): tests/host/test_gait.c brain/gait.c brain/kinematics.c \
              brain/handover.c brain/include/gait.h brain/include/kinematics.h
	@mkdir -p build/host
	$(HOST_CC) $(HOST_CFLAGS) -Ibrain/include tests/host/test_gait.c -o $@

$(HANDOVER_TEST): tests/host/test_handover.c brain/handover.c brain/control.c \
                  base/base.c base/fixed.c base/quat.c base/object.c \
                  brain/include/handover.h brain/include/control.h \
                  $(wildcard base/include/*.h)
	@mkdir -p build/host
	$(HOST_CC) $(HOST_CFLAGS) -Ibrain/include tests/host/test_handover.c -o $@

$(CONTROL_TEST): tests/host/test_control.c brain/control.c \
                 brain/include/control.h base/include/motion_device.h
	@mkdir -p build/host
	$(HOST_CC) $(HOST_CFLAGS) -Ibrain/include tests/host/test_control.c -o $@

# DONOS-MO-1 一致性套件：同一个设备无关套件必须让不同实现都通过。
MO_CONF := build/host/conformance_mo.exe

$(MO_CONF): tests/host/conformance_mo.c drivers/motion/mo_standard.c \
            drivers/include/mo_standard.h drivers/include/wheel_adapter.h
	@mkdir -p build/host
	$(HOST_CC) $(HOST_CFLAGS) -Idrivers/include tests/host/conformance_mo.c -o $@

# MO-1 条款再跑一遍，但这次被测的是**实际发布的车轮与关节适配器**，
# 不是 conformance_mo.c 里为测试现写的假设备。真正做换算的代码必须被
# 同一组条款约束，否则「标准通过」与「适配器可用」是两件事。
ADAPTER_CONF := build/host/conformance_adapters.exe

$(ADAPTER_CONF): tests/host/conformance_adapters.c \
                 drivers/motion/wheel_adapter.c drivers/motion/joint_adapter.c \
                 drivers/include/wheel_adapter.h drivers/include/joint_adapter.h \
                 drivers/include/mo_standard.h base/include/motion_device.h
	@mkdir -p build/host
	$(HOST_CC) $(HOST_CFLAGS) -Idrivers/include \
		tests/host/conformance_adapters.c -o $@

$(JOINT_TEST): tests/host/test_joint.c drivers/motion/joint_adapter.c \
               drivers/include/joint_adapter.h base/include/motion_device.h
	@mkdir -p build/host
	$(HOST_CC) $(HOST_CFLAGS) -Idrivers/include tests/host/test_joint.c -o $@

$(WHEEL_TEST): tests/host/test_wheel.c drivers/motion/wheel_adapter.c \
               drivers/include/wheel_adapter.h base/include/motion_device.h
	@mkdir -p build/host
	$(HOST_CC) $(HOST_CFLAGS) -Idrivers/include tests/host/test_wheel.c -o $@

$(DEVICE_TEST): tests/host/test_device.c base/quat.c base/base.c base/object.c \
                base/fixed.c monitor/monitor.c base/include/base.h \
                base/include/object.h base/include/fixed.h base/include/quat.h \
                base/include/motion_device.h monitor/include/monitor.h
	@mkdir -p build/host
	$(HOST_CC) $(HOST_CFLAGS) -Imonitor/include tests/host/test_device.c -o $@

$(QUAT_TEST): tests/host/test_quat.c base/base.c base/fixed.c base/quat.c \
              base/object.c base/include/base.h base/include/types.h \
              base/include/fixed.h base/include/quat.h base/include/object.h
	@mkdir -p build/host
	$(HOST_CC) $(HOST_CFLAGS) tests/host/test_quat.c -o $@ -lm

# 确定性模糊：固定种子 → 可复现。语料覆盖 8 类操作（含专门核对 dof
# 尾部的 apply_tail），不变量由影子表独立对账。
# 注意它抓不到什么：object_plug() 的发布顺序窗口在单线程下是**等价
# 变异体** —— 函数返回前状态已一致，只有并发读者才看得见那个窗口。
# 那条纪律靠顺序论证与复用槽位测试（verify.c 第十三部分）保证，不靠这里。
FUZZ_TEST   := build/host/fuzz_base.exe
FUZZ_ITERS  ?= 200000

$(FUZZ_TEST): tests/host/fuzz_base.c base/quat.c base/base.c base/object.c base/fixed.c \
              base/include/base.h base/include/object.h base/include/fixed.h base/include/quat.h
	@mkdir -p build/host
	$(HOST_CC) $(HOST_CFLAGS) tests/host/fuzz_base.c base/quat.c -o $@

fuzz: $(FUZZ_TEST)
	@$(FUZZ_TEST) $(FUZZ_ITERS) | tee build/host/fuzz.log
	@set -e; \
	if grep -q '^  fuzz failures = 0$$' build/host/fuzz.log; then \
		echo "  ok   确定性模糊 0 失败"; \
	else \
		echo "  确定性模糊出现失败"; exit 1; \
	fi

check-bench-log:
	@$(PYTHON) tools/bench_log.py --self-test

host-test: $(HOST_TEST) $(WIRE_TEST) $(MONITOR_TEST) $(QUAT_TEST) $(DEVICE_TEST) $(TIMED_TEST) $(SOAK_TEST) $(AUDIT_TEST) $(WHEEL_TEST) $(JOINT_TEST) $(MO_CONF) $(ADAPTER_CONF) $(SINCOS_TEST) $(CONTROL_TEST) $(HANDOVER_TEST) $(GAIT_TEST) $(FOOT_TEST) $(TRACK_TEST) $(FORMBLIND_PROBE) $(QUAD_TEST) check-bench-log
	@$(HOST_TEST)
	@$(WIRE_TEST)
	@$(MONITOR_TEST)
	@$(QUAT_TEST)
	@$(DEVICE_TEST)
	@$(TIMED_TEST)
	@$(SOAK_TEST)
	@$(AUDIT_TEST)
	@$(WHEEL_TEST)
	@$(JOINT_TEST)
	@$(MO_CONF)
	@$(ADAPTER_CONF)
	@$(SINCOS_TEST)
	@$(CONTROL_TEST)
	@$(HANDOVER_TEST)
	@$(GAIT_TEST)
	@$(FOOT_TEST)
	@$(TRACK_TEST)
	@$(FORMBLIND_PROBE)
	@$(QUAD_TEST)

# MinGW 的 UBSan 运行库并非所有发行包都完整，因此使用 trap-on-error：
# 编译器在任何 UB 点直接发出陷阱指令，不需要链接 sanitizer runtime。
sanitize:
	@mkdir -p build/host
	$(HOST_CC) $(HOST_CFLAGS) -fsanitize=undefined \
		-fsanitize-trap=undefined \
		tests/host/test_fixed.c base/fixed.c \
		-o build/host/test_fixed_ubsan.exe
	@build/host/test_fixed_ubsan.exe
	$(HOST_CC) $(HOST_CFLAGS) -fsanitize=undefined \
		-fsanitize-trap=undefined \
		tests/host/test_wire.c \
		-o build/host/test_wire_ubsan.exe
	@build/host/test_wire_ubsan.exe
	$(HOST_CC) $(HOST_CFLAGS) -Imonitor/include -fsanitize=undefined \
		-fsanitize-trap=undefined \
		tests/host/test_monitor.c base/quat.c \
		-o build/host/test_monitor_ubsan.exe
	@build/host/test_monitor_ubsan.exe
	$(HOST_CC) $(HOST_CFLAGS) -fsanitize=undefined \
		-fsanitize-trap=undefined \
		tests/host/test_quat.c \
		-o build/host/test_quat_ubsan.exe -lm
	@build/host/test_quat_ubsan.exe
	$(HOST_CC) $(HOST_CFLAGS) -Imonitor/include -fsanitize=undefined \
		-fsanitize-trap=undefined \
		tests/host/test_device.c \
		-o build/host/test_device_ubsan.exe
	@build/host/test_device_ubsan.exe
	$(HOST_CC) $(HOST_CFLAGS) -fsanitize=undefined \
		-fsanitize-trap=undefined \
		tests/host/test_timed.c \
		-o build/host/test_timed_ubsan.exe
	@build/host/test_timed_ubsan.exe
	$(HOST_CC) $(HOST_CFLAGS) -fsanitize=undefined \
		-fsanitize-trap=undefined \
		tests/host/test_soak.c \
		-o build/host/test_soak_ubsan.exe
	@build/host/test_soak_ubsan.exe
	$(HOST_CC) $(HOST_CFLAGS) -Idrivers/include -fsanitize=undefined \
		-fsanitize-trap=undefined \
		tests/host/test_audit.c \
		-o build/host/test_audit_ubsan.exe
	@build/host/test_audit_ubsan.exe
	$(HOST_CC) $(HOST_CFLAGS) -Imonitor/include -Idrivers/include -fsanitize=undefined \
		-fsanitize-trap=undefined \
		tests/host/test_wheel.c \
		-o build/host/test_wheel_ubsan.exe
	@build/host/test_wheel_ubsan.exe
	$(HOST_CC) $(HOST_CFLAGS) -Imonitor/include -Idrivers/include -fsanitize=undefined \
		-fsanitize-trap=undefined \
		tests/host/test_joint.c \
		-o build/host/test_joint_ubsan.exe
	@build/host/test_joint_ubsan.exe
	$(HOST_CC) $(HOST_CFLAGS) -Idrivers/include -fsanitize=undefined \
		-fsanitize-trap=undefined \
		tests/host/conformance_mo.c \
		-o build/host/conformance_mo_ubsan.exe
	@build/host/conformance_mo_ubsan.exe
	$(HOST_CC) $(HOST_CFLAGS) -fsanitize=undefined \
		-fsanitize-trap=undefined \
		tests/host/test_sincos.c \
		-o build/host/test_sincos_ubsan.exe
	@build/host/test_sincos_ubsan.exe
	$(HOST_CC) $(HOST_CFLAGS) -Ibrain/include -fsanitize=undefined \
		-fsanitize-trap=undefined \
		tests/host/test_control.c \
		-o build/host/test_control_ubsan.exe
	@build/host/test_control_ubsan.exe
	$(HOST_CC) $(HOST_CFLAGS) -Ibrain/include -fsanitize=undefined \
		-fsanitize-trap=undefined \
		tests/host/test_handover.c \
		-o build/host/test_handover_ubsan.exe
	@build/host/test_handover_ubsan.exe
	$(HOST_CC) $(HOST_CFLAGS) -Ibrain/include -fsanitize=undefined \
		-fsanitize-trap=undefined \
		tests/host/test_gait.c \
		-o build/host/test_gait_ubsan.exe
	@build/host/test_gait_ubsan.exe
	$(HOST_CC) $(HOST_CFLAGS) -Ibrain/include -fsanitize=undefined \
		-fsanitize-trap=undefined \
		tests/host/test_foot.c \
		-o build/host/test_foot_ubsan.exe
	@build/host/test_foot_ubsan.exe
	$(HOST_CC) $(HOST_CFLAGS) -Ibrain/include -fsanitize=undefined \
		-fsanitize-trap=undefined \
		tests/host/test_track.c \
		-o build/host/test_track_ubsan.exe
	@build/host/test_track_ubsan.exe
	$(HOST_CC) $(HOST_CFLAGS) -fsanitize=undefined \
		-fsanitize-trap=undefined \
		tests/host/probe_formblind.c \
		-o build/host/probe_formblind_ubsan.exe
	@build/host/probe_formblind_ubsan.exe
	$(HOST_CC) $(HOST_CFLAGS) -Ibrain/include -fsanitize=undefined \
		-fsanitize-trap=undefined \
		tests/host/test_quad.c \
		-o build/host/test_quad_ubsan.exe
	@build/host/test_quad_ubsan.exe
	$(HOST_CC) $(HOST_CFLAGS) -fsanitize=undefined \
		-fsanitize-trap=undefined \
		tests/host/fuzz_base.c base/quat.c \
		-o build/host/fuzz_base_ubsan.exe
	@build/host/fuzz_base_ubsan.exe 50000

check-size:
	@set -e; \
	$(MAKE) ARCH=x86_64 SELFTEST=1 >/dev/null; \
	$(MAKE) ARCH=riscv64 SELFTEST=1 >/dev/null; \
	SELFTEST=1 tools/size.sh | tee build/size.log; \
	grep -q '^  size failures = 0$$' build/size.log || { echo "自检镜像体积或静态内存超出预算"; exit 1; }

# 发布镜像门禁：证据代码必须不在里面，且镜像真的能跑。
#
# 这条门禁存在的理由很具体：自检曾被无条件链进内核，于是每次部署都
# 背着几十 KB 测试代码，而 `make check` 全程绿灯。现在断言三件事：
#   (a) 发布镜像里不存在任何自检/基准/故障探针符号；
#   (b) 发布镜像体积落在更紧的预算内；
#   (c) 发布镜像能启动、跑完 live 演示并报告「物件仍在运动」。
# 大脑变体门禁：默认镜像不得携带机器人应用层的符号。
#
# 这条断言的是「未经选择的代码没有进产品」，与 check-slim 断言的
# 「证据代码没有进产品」是同一类纪律的两个面。
#
# 关键：在**同一个输出目录**里依次做 minimal → robot → minimal。
# 早先这条门禁把两个变体编到 build/$arch-min 与 build/$arch-robot，
# 目录不同，于是永远看不到真正的缺陷：切换 BRAIN 时输出目录不变，
# 目标文件不重编，切回 minimal 后链接出的镜像仍带着 robot 符号。
# 配置戳（CONFIG_STAMP）修的就是这件事，这条门禁必须能把它测出来。
#
# 两个架构都要查：早先只查 x86_64 时，BRAIN 块一度被错放进
# `ifeq ($(ARCH),x86_64)` 分支内，riscv64 上 BRAIN_SRCS 为空、
# 链接失败 —— 只测一半架构就会漏掉这种错。
#
# 结束时留在 minimal，正是 check-slim 期望看到的状态。
ROBOT_SYMS := leg_ik gait_step path_step_circle quad_step control_install

check-brain-variants:
	@set -e; \
	has_sym() { $(NM) "$$1" 2>/dev/null | grep -q " $$2$$"; }; \
	for arch in x86_64 riscv64; do \
		img=build/$$arch/donos.bin; \
		$(MAKE) ARCH=$$arch SELFTEST=0 BRAIN=minimal >/dev/null; \
		test -s $$img || { echo "$$arch 缺少 minimal 镜像"; exit 1; }; \
		for sym in $$ROBOT_SYMS; do \
			if has_sym $$img $$sym; then \
				echo "$$arch BRAIN=minimal 的镜像里出现了机器人层符号 $$sym"; \
				exit 1; \
			fi; \
		done; \
		$(MAKE) ARCH=$$arch SELFTEST=0 BRAIN=robot >/dev/null; \
		for sym in $$ROBOT_SYMS; do \
			if ! has_sym $$img $$sym; then \
				echo "$$arch BRAIN=robot 的镜像里缺少 $$sym（说明开关没生效）"; \
				exit 1; \
			fi; \
		done; \
		$(MAKE) ARCH=$$arch SELFTEST=0 BRAIN=minimal >/dev/null; \
		for sym in $$ROBOT_SYMS; do \
			if has_sym $$img $$sym; then \
				echo "$$arch 切回 BRAIN=minimal 后仍带着 $$sym（配置变化没有触发重编）"; \
				exit 1; \
			fi; \
		done; \
		echo "  ok   $$arch 配置切换 minimal→robot→minimal 符号集正确"; \
	done

check-slim:
	@set -e; \
	$(MAKE) ARCH=x86_64 SELFTEST=0 >/dev/null; \
	$(MAKE) ARCH=riscv64 SELFTEST=0 >/dev/null; \
	for arch in x86_64 riscv64; do \
		bin=build/$$arch/donos.bin; \
		test -s $$bin || { echo "缺少发布镜像 $$bin"; exit 1; }; \
		if hits=$$($(NM) $$bin 2>/dev/null | grep -E ' (base_verify|bench_run|monitor_verify|brain_verify|arch_mmu_verify)$$'); then \
			echo "$$arch 发布镜像残留自检符号（证据不应随固件出货）:"; \
			echo "$$hits"; exit 1; \
		fi; \
	done; \
	SELFTEST=0 tools/size.sh | tee build/size-release.log; \
	grep -q '^  size failures = 0$$' build/size-release.log || { echo "发布镜像体积超出预算"; exit 1; }; \
	for arch in x86_64 riscv64; do \
		log=build/release-$$arch.log; \
		rm -f $$log; \
		if [ "$$arch" = x86_64 ]; then \
			timeout 40 qemu-system-x86_64 -icount shift=0,align=off,sleep=off \
				-kernel build/x86_64/donos.bin -m 256M \
				-serial file:$$log -display none -no-reboot -no-shutdown >/dev/null 2>&1 || true; \
		else \
			timeout 70 qemu-system-riscv64 -icount shift=0,align=off,sleep=off \
				-machine virt -bios default -m 256M \
				-kernel build/riscv64/donos.bin -device e1000 \
				-serial file:$$log -display none -no-reboot >/dev/null 2>&1 || true; \
		fi; \
		tr -d '\r' < $$log | grep -q 'objects keep moving' || { \
			echo "$$arch 发布镜像没有跑到 live 演示"; tail -20 $$log; exit 1; }; \
		echo "  ok   $$arch release image boots and runs"; \
	done

# 单核门禁：把「目前只支持单核」从形容词变成可证伪的事实。
#   (a) 源码里不得出现并发原语 —— 出现即说明有人开始做 SMP，而表还没有锁；
#   (b) 中断入口不得执行运动环 —— 否则主循环与 ISR 会在无锁表上重入；
#   (c) 设计文档必须同时存在中英文的并发模型章节，声明不能只活在代码注释里。
# 许可证门禁：每个源文件都必须带 SPDX 标识，且与 LICENSE 一致。
#
# SPDX 头是机器可读的许可证声明。没有它，代码一旦被拆走一个文件，
# 那个文件就没有任何许可证信息 —— 这在实际分发里是真实的法律风险。
# 因此这里逐文件断言，而不是只在 README 里写一句。
check-spdx:
	@set -e; \
	if grep -q 'SPDX-License-Identifier' LICENSE && \
	   ! grep -q 'GPL-2.0-only' LICENSE; then \
		echo "LICENSE 里的 SPDX 标识不是 GPL-2.0-only"; exit 1; \
	fi; \
	missing=$$(find . -path ./build -prune -o -path ./.git -prune -o -type f \
		\( -name '*.c' -o -name '*.h' -o -name '*.asm' -o -name '*.S' \
		   -o -name '*.ld' -o -name '*.sh' -o -name 'Makefile' \) -print \
		| xargs grep -L 'SPDX-License-Identifier: GPL-2.0-only' 2>/dev/null || true); \
	if [ -n "$$missing" ]; then \
		echo "以下源文件缺少 SPDX-License-Identifier: GPL-2.0-only"; \
		echo "$$missing"; exit 1; \
	fi; \
	echo "  ok   所有源文件都带 GPL-2.0-only 的 SPDX 标识"

check-single-core:
	@set -e; \
	if hits=$$(grep -rInE '__atomic|_Atomic|spinlock|spin_lock|mutex|memory_order|__sync_' \
		base brain monitor drivers arch kernel base/include kernel/include 2>/dev/null); then \
		echo "源码出现并发原语，但接线表与物件表尚未加锁（见 docs/design.md 并发模型）:"; \
		echo "$$hits"; exit 1; \
	fi; \
	for f in arch/x86_64/idt.c arch/x86_64/isr.asm arch/riscv64/trap.c arch/riscv64/traps.S; do \
		if hits=$$(grep -nE 'object_run|base_apply|object_step' $$f); then \
			echo "$$f 在中断路径里执行运动环（会造成无锁重入）:"; \
			echo "$$hits"; exit 1; \
		fi; \
	done; \
	for d in docs/design.md docs/design.en.md; do \
		grep -qE '^## (9|10)\. (并发模型|Concurrency model)' $$d || { \
			echo "$$d 缺少并发模型章节"; exit 1; }; \
	done; \
	echo "  ok   单核、不可重入：无并发原语，中断不跑运动环，模型已声明"

check-release: check-symbols check-docs check-purity check-single-core check-spdx check-kernel-boundary check-abi
	@echo "=== 发布前门禁通过 / release gate passed ==="

# 驱动选项门禁：默认镜像不得带车轮/关节驱动符号；显式 DRIVERS=wheel/joint
# 才应使对应适配器进入镜像。证明「可选固件」确实按选择链接，而不是只写在文档里。
check-drivers:
	@set -e; \
	$(MAKE) ARCH=x86_64 SELFTEST=0 DRIVERS=none >/dev/null; \
	img=build/x86_64/donos.bin; \
	if $(NM) $$img | grep -qE ' (wheel_attach|wheel_speed_to_counts|joint_attach|joint_counts_to_angle)$$'; then \
		echo "DRIVERS=none 的镜像里出现了适配器符号"; exit 1; \
	fi; \
	$(MAKE) ARCH=x86_64 SELFTEST=0 DRIVERS=wheel >/dev/null; \
	if ! $(NM) $$img | grep -q ' wheel_attach'; then \
		echo "DRIVERS=wheel 未把适配器编进镜像"; exit 1; \
	fi; \
	$(MAKE) ARCH=x86_64 SELFTEST=0 DRIVERS=none >/dev/null; \
	if $(NM) $$img | grep -qE ' (wheel_attach|wheel_speed_to_counts|joint_attach|joint_counts_to_angle)$$'; then \
		echo "切回 DRIVERS=none 后镜像恢复不了不带驱动的状态（配置戳缺失）"; exit 1; \
	fi; \
	echo "  ok   默认镜像不带适配器；DRIVERS=wheel 链接进镜像；可回切"

check-timed-motion:
	@bash tools/falsify-timed-motion.sh

# 发布镜像行为门禁：验收过的位置任务引擎与外部大脑链路必须真的在
# SELFTEST=0 的产品固件里运行，而不是只活在证据构建中。两架构各自
# 启动发布镜像，受理目标、断开、验证自主完成、去重与半包恢复。
check-brainlink-release:
	@set -e; \
	$(MAKE) ARCH=x86_64 SELFTEST=0 >/dev/null; \
	$(MAKE) ARCH=riscv64 SELFTEST=0 >/dev/null; \
	python3 tools/brain_link.py --arch x86_64 --kernel build/x86_64/donos.bin --port 45461; \
	python3 tools/brain_link.py --arch riscv64 --kernel build/riscv64/donos.bin --port 45462; \
	echo "  ok   release images run the external brain link"

# 审查修复的回归必须能分别拒绝每一种被修复的缺陷实现。
# PowerShell 版：不需要 MSYS2 bash，也不依赖 UBSan runtime。
check-audit-fixes:
	@bash tools/falsify-audit-fixes.sh

# 全量门禁包含独立基线测量：kernel-size 以固定配置在临时目录重建两个
# 发布镜像并记录产物 SHA-256，CI 里可核对「同一提交确实重新构建」，
# 构建失败或镜像缺失都会让门禁失败，不会静默复用旧产物。
check-all: check bench-latency check-size check-slim check-brain-variants check-drivers \
           host-test fuzz sanitize check-release check-timed-motion check-audit-fixes \
           check-brainlink-release kernel-size
	@echo "=== 全部门禁通过 / all gates passed ==="
