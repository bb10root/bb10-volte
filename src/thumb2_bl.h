/* SPDX-License-Identifier: MIT */
#ifndef THUMB2_BL_H
#define THUMB2_BL_H

#include <stdint.h>

/* ARMv7-A/R Thumb-2 BL (encoding T1, ARMv7 ARM §A8.8.18).
 * Encodes a branch-with-link from instruction address `pc` to `target`.
 * Both addresses must be halfword-aligned, and `target - (pc + 4)` must fit
 * in the signed 25-bit even range [-0x1000000, +0x0fffffe]. */
static inline int thumb2_bl_encode(uint32_t pc, uint32_t target, uint8_t out[4])
{
    int64_t diff;
    uint32_t u, s, i1, i2, j1, j2, imm10, imm11;
    uint16_t hw1, hw2;

    if (!out || (pc & 1U) || (target & 1U))
        return -1;

    diff = (int64_t)target - ((int64_t)pc + 4LL);
    if (diff < -16777216LL || diff > 16777214LL)
        return -1;

    u = (uint32_t)(int32_t)diff;
    s = (u >> 24) & 1U;
    i1 = (u >> 23) & 1U;
    i2 = (u >> 22) & 1U;
    j1 = (~(i1 ^ s)) & 1U;
    j2 = (~(i2 ^ s)) & 1U;
    imm10 = (u >> 12) & 0x3ffU;
    imm11 = (u >> 1) & 0x7ffU;

    hw1 = (uint16_t)(0xf000U | (s << 10) | imm10);
    hw2 = (uint16_t)(0xd000U | (j1 << 13) | (j2 << 11) | imm11);

    out[0] = (uint8_t)(hw1 & 0xffU);
    out[1] = (uint8_t)(hw1 >> 8);
    out[2] = (uint8_t)(hw2 & 0xffU);
    out[3] = (uint8_t)(hw2 >> 8);
    return 0;
}

static inline int thumb2_bl_decode(uint32_t pc, const uint8_t in[4], uint32_t *target)
{
    uint16_t hw1, hw2;
    uint32_t s, j1, j2, i1, i2, imm10, imm11, u;

    if (!in || !target || (pc & 1U))
        return -1;

    hw1 = (uint16_t)((uint16_t)in[0] | ((uint16_t)in[1] << 8));
    hw2 = (uint16_t)((uint16_t)in[2] | ((uint16_t)in[3] << 8));

    if ((hw1 & 0xf800U) != 0xf000U || (hw2 & 0xd000U) != 0xd000U)
        return -1;

    s = (hw1 >> 10) & 1U;
    imm10 = hw1 & 0x3ffU;
    j1 = (hw2 >> 13) & 1U;
    j2 = (hw2 >> 11) & 1U;
    imm11 = hw2 & 0x7ffU;

    i1 = (~(j1 ^ s)) & 1U;
    i2 = (~(j2 ^ s)) & 1U;

    u = (s << 24) | (i1 << 23) | (i2 << 22) | (imm10 << 12) | (imm11 << 1);
    if (s)
        u |= 0xfe000000U;

    *target = (uint32_t)((pc + 4U) + u);
    return 0;
}

#endif /* THUMB2_BL_H */
