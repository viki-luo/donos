/* SPDX-License-Identifier: GPL-2.0-only */
/* Compile-only on both target architectures; assertions live in the header. */
#include <donos/abi_v1.h>
_Static_assert(sizeof(void *) == 8, "v1 requires 64-bit pointers");
_Static_assert(sizeof(((donos_motion_v1 *)0)->wire) == 8, "wire must be 64 bits");
#if __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error ABI v1 requires little endian
#endif
int donos_abi_layout_probe(void) { return DONOS_ABI_VERSION; }
