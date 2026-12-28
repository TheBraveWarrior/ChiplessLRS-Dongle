/* Sums over 20 raw samples for lora_c3.c, with the vector unit (PIE) of the ESP32-S3. */
#pragma once
#include <stdint.h>

/* Constants in q6 and q7 for s3_chip. The compiler itself never uses q registers. */
static inline void s3_chips_begin(void) {
    const uint32_t flip = 0x80200, mask = 0x3ff;
    __asm__ volatile("ee.movi.32.q q7, %[f], 0\n ee.movi.32.q q7, %[f], 1\n"
                     "ee.movi.32.q q7, %[f], 2\n ee.movi.32.q q7, %[f], 3\n"
                     "ee.movi.32.q q6, %[m], 0\n ee.movi.32.q q6, %[m], 1\n"
                     "ee.movi.32.q q6, %[m], 2\n ee.movi.32.q q6, %[m], 3\n"
                     : : [f] "a"(flip), [m] "a"(mask));
}

/* One group of four samples: q4 += I and q5 += Q, both with the sign bit flipped. */
#define S3_GROUP_BEGIN(a, b)     \
    "ee.src.q q2, " a ", " b "\n" \
    "ee.xorq q2, q2, q7\n"       \
    "ee.andq q3, q2, q6\n"       \
    "ee.vsr.32 q2, q2\n"         \
    "ee.andq q2, q2, q6\n"
#define S3_ADD      "ee.vadds.s32 q5, q5, q2\n ee.vadds.s32 q4, q4, q3\n"
#define S3_ADD_LOAD(next) "ee.vadds.s32.ld.incp " next ", %[w], q5, q5, q2\n ee.vadds.s32 q4, q4, q3\n"
#define S3_CHIP(more)                                                     \
    int32_t *o = lanes;                                                   \
    __asm__ volatile("ssai 10\n"                                          \
                     "ee.zero.q q4\n"                                     \
                     "ee.zero.q q5\n"                                     \
                     "ee.ld.128.usar.ip q0, %[w], 16\n"                   \
                     "ee.vld.128.ip q1, %[w], 16\n"                       \
                     S3_GROUP_BEGIN("q0", "q1") S3_ADD_LOAD("q0")         \
                     S3_GROUP_BEGIN("q1", "q0") more S3_ADD_LOAD("q1")    \
                     S3_GROUP_BEGIN("q0", "q1") more S3_ADD_LOAD("q0")    \
                     S3_GROUP_BEGIN("q1", "q0") more S3_ADD_LOAD("q1")    \
                     S3_GROUP_BEGIN("q0", "q1") S3_ADD                    \
                     "ee.vst.128.ip q4, %[o], 16\n"                       \
                     "ee.vst.128.ip q5, %[o], 16\n"                       \
                     : [w] "+a"(w), [o] "+a"(o) : : "memory")

/* lanes[0..3]: sums of I over the samples w[k], w[k + 4], ... w[k + 16] with weights 1 2 2 2 1. lanes[4..7]: of Q. The
 * flipped signs cancel in the differences that the caller takes. Reads up to 16 bytes past w[19]. */
static inline void s3_chip(const uint32_t *w, int32_t lanes[8]) { S3_CHIP(S3_ADD); }
