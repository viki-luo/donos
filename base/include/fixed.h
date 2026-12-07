/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * fixed.h — checked Q32.32 arithmetic for the object side
 *
 * Every operation reports overflow instead of relying on signed wraparound.
 * The base itself does not use this layer: world arithmetic belongs to objects.
 */
#ifndef DONOS_FIXED_H
#define DONOS_FIXED_H

#include "base.h"

typedef enum {
        FIXED_OK = 0,
        FIXED_E_INVAL = -1,
        FIXED_E_OVERFLOW = -2,
} fixed_status_t;

fixed_status_t fixed_add_checked(motion_fixed_t a, motion_fixed_t b,
                                 motion_fixed_t *out);
fixed_status_t fixed_sub_checked(motion_fixed_t a, motion_fixed_t b,
                                 motion_fixed_t *out);
fixed_status_t fixed_mul2_checked(motion_fixed_t value,
                                  motion_fixed_t *out);
fixed_status_t fixed_mul_checked(motion_fixed_t a, motion_fixed_t b,
                                 motion_fixed_t *out);

/*
 * Negation that refuses INT64_MIN.
 *
 * -INT64_MIN is not representable and the C standard leaves the resulting
 * overflow undefined; a compiler may fold it, trap it, or emit a wrong
 * constant. Every "invert this direction" conversion in the adapters routes
 * through here so the boundary is refused instead of wrapped.
 */
fixed_status_t fixed_neg_checked(motion_fixed_t value,
                                motion_fixed_t *out);

/*
 * Q32.32 除法：out = a / b，带溢出检查。
 *
 * 为什么不用 (a << 32) / b：a 稍大就会溢出 int64，而改用 __int128
 * 分子会让编译器调用 __divti3 —— 裸机链接里没有这个运行时符号。
 * 实现用 64 轮移位相减的长除法，只做比较与减法，不产生任何除法调用。
 *
 * b == 0 返回 FIXED_E_INVAL；商超出 int64 返回 FIXED_E_OVERFLOW。
 */
fixed_status_t fixed_div_checked(motion_fixed_t a, motion_fixed_t b,
                                 motion_fixed_t *out);

/*
 * Q32.32 角度常量。π 取到 32 位小数位。
 *
 * 放在头文件里而不是 .c 里：控制律要用 π/2，而它只包含 fixed.h。
 * 原先放在 fixed.c 里时，宿主机测试因为先包含了 fixed.c 而通过，
 * 真正的内核构建却会失败 —— 正是「测试里能过」掩盖的那类裂缝。
 */
/* Q32.32 的 1.0：三角函数与归一化都要用，放在这里统一来源。 */
#define Q_ONE         ((motion_fixed_t)4294967296LL)

#define FIXED_PI      ((motion_fixed_t)13493037705LL)   /* 3.1415926535 */
#define FIXED_PI_2    ((motion_fixed_t)6746518852LL)    /* 1.5707963267 */
#define FIXED_PI_4    ((motion_fixed_t)3373259426LL)    /* 0.7853981633 */
#define FIXED_2PI     ((motion_fixed_t)26986075410LL)   /* 6.2831853071 */

/*
 * Q32.32 atan2(y, x)，CORDIC 向量模式。位移、加法与一张 16 项的
 * atan(2^-i) 表，无除法调用；残差约 3e-5 rad。
 * x == y == 0（原点）无定义，返回 FIXED_E_INVAL。
 */
fixed_status_t fixed_atan2(motion_fixed_t y, motion_fixed_t x,
                           motion_fixed_t *out);

/* 整数平方根（向下取整，u64）。 */
u64 fixed_isqrt_u64(u64 v);

/* Q32.32 平方根；负数返回 FIXED_E_INVAL。 */
fixed_status_t fixed_sqrt(motion_fixed_t v, motion_fixed_t *out);

/*
 * Q32.32 正余弦：sin(x) 与 cos(x)，x 为弧度。
 *
 * 用泰勒展开加象限归约：先把角度折到 [-π/4, π/4]，再算
 *   sin = x - x³/6 + x⁵/120 - x⁷/5040
 *   cos = 1 - x²/2 + x⁴/24 - x⁶/720
 * 截断误差约 1e-8，在 Q32.32 上约 40 个最低位。
 *
 * 存在的理由：关节的绝对角度必须表达成姿态四元数
 * q = (cos(θ/2), 0, 0, sin(θ/2))，而姿态是 object_state 规定的旋转表示
 * —— 把弧度塞进 position[]（那里按标准是**米**）是单位违规。
 */
fixed_status_t fixed_sin_cos(motion_fixed_t radians,
                             motion_fixed_t *sin_out,
                             motion_fixed_t *cos_out);

/*
 * Integrate one Q32.32 velocity component over period_ns.
 *
 * Exact integer model:
 *   numerator = velocity * period_ns + carry
 *   delta     = numerator / 1,000,000,000
 *   new_carry = numerator % 1,000,000,000
 *
 * The implementation avoids both signed-overflow UB and compiler 128-bit
 * division helpers. carry must remain strictly inside (-1e9, 1e9).
 */
fixed_status_t fixed_velocity_step_checked(motion_fixed_t velocity,
                                           u64 period_ns,
                                           motion_fixed_t carry,
                                           motion_fixed_t *delta,
                                           motion_fixed_t *new_carry);

#endif /* DONOS_FIXED_H */
