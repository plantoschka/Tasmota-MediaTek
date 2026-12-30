// SPDX-License-Identifier: GPL-3.0-or-later
// Specialized Thumb-2 SHA-1 compression + PBKDF2-HMAC-SHA1 inner loop in TCMRAM (.ramTEXT)
// for MT7697 (Cortex-M4 @ 192 MHz).
//
// Exploits the fixed 20-byte HMAC-SHA1 message block layout after precomputed ipad/opad midstates:
//   W[0..4]  = 20-byte digest (host-order uint32_t, zero byte swaps)
//   W[5]     = 0x80000000
//   W[6..14] = 0
//   W[15]    = 672 ((64 + 20) * 8 bits)
//
// Register plan inside sha1_compress_20_core:
//   r4..r8      : SHA-1 state (a, b, c, d, e), statically rotated
//   r9          : round constant K0/K1/K2/K3
//   r10,r11,r12 : sliding window W[i-3], W[i-2], W[i-1] (eliminates all W[i-3] loads;
//                 also holds m0..m2 during rounds 0..18)
//   r2, r3      : sliding window W[i-16], W[i-15] (eliminates all W[i-16] loads for i>=32;
//                 also holds m3..m4 during rounds 0..20)
//   r0, r1      : scratch
//   sp[0..63]   : 16-word circular schedule buffer (wiped before returning to C++)
//   sp[64..68]  : saved mid pointer and return lr
//
// Interrupts remain enabled throughout; no FPU registers, locks, or static state are used.

.syntax unified
.thumb
.section .ramTEXT,"ax",%progbits

.macro MT_R0 A, B, C, D, E, W
  eor r0, \C, \D
  and r0, r0, \B
  eor r0, r0, \D
  add \E, \E, \A, ror #27
  add \E, \E, r0
  add \E, \E, r9
  add \E, \E, \W
  ror \B, \B, #2
.endm

.macro MT_R0Z A, B, C, D, E
  eor r0, \C, \D
  and r0, r0, \B
  eor r0, r0, \D
  add \E, \E, \A, ror #27
  add \E, \E, r0
  add \E, \E, r9
  ror \B, \B, #2
.endm

.macro MT_R13 A, B, C, D, E, W
  eor r0, \B, \C
  eor r0, r0, \D
  add \E, \E, \A, ror #27
  add \E, \E, r0
  add \E, \E, r9
  add \E, \E, \W
  ror \B, \B, #2
.endm

.macro MT_R13_ROL1 A, B, C, D, E, W
  eor r0, \B, \C
  eor r0, r0, \D
  add \E, \E, \A, ror #27
  add \E, \E, r0
  add \E, \E, r9
  add \E, \E, \W, ror #31
  ror \B, \B, #2
.endm

.macro MT_R2 A, B, C, D, E, W
  orr r0, \B, \C
  and r0, r0, \D
  and r1, \B, \C
  orr r0, r0, r1
  add \E, \E, \A, ror #27
  add \E, \E, r0
  add \E, \E, r9
  add \E, \E, \W
  ror \B, \B, #2
.endm

// Rounds 24..28: W[i] = rol1(W[i-3] ^ W[i-8]); pairs previous round's str with ldr.
.macro MT_W24_28 X, XPREV, OFF_PREV, OFF8, A, B, C, D, E
  str \XPREV, [sp, #\OFF_PREV]
  ldr r0, [sp, #\OFF8]
  eor \X, \X, r0
  ror \X, \X, #31
  MT_R13 \A, \B, \C, \D, \E, \X
.endm

// Rounds 32..39 and 60..72: full 4-term schedule with pipelined str + ldr + ldr.
.macro MT_W_STEP_13 X, XPREV, Y, OFF_PREV, OFF8, OFF14, A, B, C, D, E
  eor \X, \X, \Y
  str \XPREV, [sp, #\OFF_PREV]
  ldr r0, [sp, #\OFF8]
  ldr \Y, [sp, #\OFF14]
  eor \X, \X, r0
  eor \X, \X, \Y
  ror \X, \X, #31
  MT_R13 \A, \B, \C, \D, \E, \X
.endm

// Rounds 40..59: full 4-term schedule + Maj round.
.macro MT_W_STEP_2 X, XPREV, Y, OFF_PREV, OFF8, OFF14, A, B, C, D, E
  eor \X, \X, \Y
  str \XPREV, [sp, #\OFF_PREV]
  ldr r0, [sp, #\OFF8]
  ldr \Y, [sp, #\OFF14]
  eor \X, \X, r0
  eor \X, \X, \Y
  ror \X, \X, #31
  MT_R2 \A, \B, \C, \D, \E, \X
.endm

// Rounds 73..76: W[72..75] are never read back from [sp], so no str is needed.
.macro MT_W_TAIL_13 X, Y, OFF8, OFF14, A, B, C, D, E
  eor \X, \X, \Y
  ldr r0, [sp, #\OFF8]
  ldr \Y, [sp, #\OFF14]
  eor \X, \X, r0
  eor \X, \X, \Y
  ror \X, \X, #31
  MT_R13 \A, \B, \C, \D, \E, \X
.endm

// Rounds 77..79: W[77..79] are never consumed by later W[i], so fold ror #31 into add.
.macro MT_W_LAST_13 X, Y, OFF8, OFF14, A, B, C, D, E
  eor \X, \X, \Y
  ldr r0, [sp, #\OFF8]
  ldr \Y, [sp, #\OFF14]
  eor \X, \X, r0
  eor \X, \X, \Y
  MT_R13_ROL1 \A, \B, \C, \D, \E, \X
.endm

// Internal core:
//   In:  r0 = mid[5], r4..r8 = msg[0..4], sp[0..63] = w[16], sp[64..68] = scratch
//   Out: r4..r8 = out[0..4]
.type sha1_compress_20_core, %function
.thumb_func
sha1_compress_20_core:
  str r0, [sp, #64]
  str lr, [sp, #68]
  mov r10, r4
  mov r11, r5
  mov r12, r6
  mov r2, r7
  mov r3, r8
  ldm r0, {r4-r8}
  ldr r9, =0x5A827999

  // Rounds 0..15 (m0..m4 live in r10, r11, r12, r2, r3; W[6..14] == 0).
  MT_R0  r4, r5, r6, r7, r8, r10
  MT_R0  r8, r4, r5, r6, r7, r11
  MT_R0  r7, r8, r4, r5, r6, r12
  MT_R0  r6, r7, r8, r4, r5, r2
  MT_R0  r5, r6, r7, r8, r4, r3
  MT_R0  r4, r5, r6, r7, r8, #0x80000000
  MT_R0Z r8, r4, r5, r6, r7
  MT_R0Z r7, r8, r4, r5, r6
  MT_R0Z r6, r7, r8, r4, r5
  MT_R0Z r5, r6, r7, r8, r4
  MT_R0Z r4, r5, r6, r7, r8
  MT_R0Z r8, r4, r5, r6, r7
  MT_R0Z r7, r8, r4, r5, r6
  MT_R0Z r6, r7, r8, r4, r5
  MT_R0Z r5, r6, r7, r8, r4
  MT_R0  r4, r5, r6, r7, r8, #672

  // Rounds 16..19: sparse schedule directly from register-resident m0..m4.
  eor r10, r10, r12
  ror r10, r10, #31
  str r10, [sp, #0]
  MT_R0 r8, r4, r5, r6, r7, r10

  eor r11, r11, r2
  ror r11, r11, #31
  str r11, [sp, #4]
  MT_R0 r7, r8, r4, r5, r6, r11

  eor r12, r12, r3
  eor r12, r12, #672
  ror r12, r12, #31
  str r12, [sp, #8]
  MT_R0 r6, r7, r8, r4, r5, r12

  eor r10, r10, r2
  eor r10, r10, #0x80000000
  ror r10, r10, #31
  str r10, [sp, #12]
  MT_R0 r5, r6, r7, r8, r4, r10

  // Rounds 20..31: K1 = 0x6ED9EBA1, remaining sparse expansions.
  ldr r9, =0x6ED9EBA1

  eor r11, r11, r3
  ror r11, r11, #31
  str r11, [sp, #16]
  MT_R13 r4, r5, r6, r7, r8, r11

  eor r12, r12, #0x80000000
  ror r12, r12, #31
  str r12, [sp, #20]
  MT_R13 r8, r4, r5, r6, r7, r12

  ror r10, r10, #31
  str r10, [sp, #24]
  MT_R13 r7, r8, r4, r5, r6, r10

  eor r11, r11, #672
  ror r11, r11, #31
  // Defer str r11 -> [sp, #28] to pair with round 24's ldr.
  MT_R13 r6, r7, r8, r4, r5, r11

  MT_W24_28 r12, r11, 28,  0, r5, r6, r7, r8, r4  // i=24
  MT_W24_28 r10, r12, 32,  4, r4, r5, r6, r7, r8  // i=25
  MT_W24_28 r11, r10, 36,  8, r8, r4, r5, r6, r7  // i=26
  MT_W24_28 r12, r11, 40, 12, r7, r8, r4, r5, r6  // i=27
  MT_W24_28 r10, r12, 44, 16, r6, r7, r8, r4, r5  // i=28

  // i=29: W[29] = rol1(W[26] ^ W[21] ^ 672)
  str r10, [sp, #48]
  ldr r0, [sp, #20]
  eor r11, r11, r0
  eor r11, r11, #672
  ror r11, r11, #31
  MT_R13 r5, r6, r7, r8, r4, r11

  // i=30: W[30] = rol1(W[27] ^ W[22] ^ W[16]); primes r2 = W[16] for i=32.
  str r11, [sp, #52]
  ldr r0, [sp, #24]
  ldr r2, [sp, #0]
  eor r12, r12, r0
  eor r12, r12, r2
  ror r12, r12, #31
  MT_R13 r4, r5, r6, r7, r8, r12

  // i=31: W[31] = rol1(W[28] ^ W[23] ^ W[17] ^ 672); primes r3 = W[17] for i=33.
  str r12, [sp, #56]
  ldr r0, [sp, #28]
  ldr r3, [sp, #4]
  eor r10, r10, r0
  eor r10, r10, r3
  eor r10, r10, #672
  ror r10, r10, #31
  MT_R13 r8, r4, r5, r6, r7, r10

  // Rounds 32..39: full 4-term schedule (Parity, K1).
  MT_W_STEP_13 r11, r10, r2, 60, 32,  8, r7, r8, r4, r5, r6  // i=32
  MT_W_STEP_13 r12, r11, r3,  0, 36, 12, r6, r7, r8, r4, r5  // i=33
  MT_W_STEP_13 r10, r12, r2,  4, 40, 16, r5, r6, r7, r8, r4  // i=34
  MT_W_STEP_13 r11, r10, r3,  8, 44, 20, r4, r5, r6, r7, r8  // i=35
  MT_W_STEP_13 r12, r11, r2, 12, 48, 24, r8, r4, r5, r6, r7  // i=36
  MT_W_STEP_13 r10, r12, r3, 16, 52, 28, r7, r8, r4, r5, r6  // i=37
  MT_W_STEP_13 r11, r10, r2, 20, 56, 32, r6, r7, r8, r4, r5  // i=38
  MT_W_STEP_13 r12, r11, r3, 24, 60, 36, r5, r6, r7, r8, r4  // i=39

  // Rounds 40..59: Maj, K2 = 0x8F1BBCDC.
  ldr r9, =0x8F1BBCDC
  MT_W_STEP_2  r10, r12, r2, 28,  0, 40, r4, r5, r6, r7, r8  // i=40
  MT_W_STEP_2  r11, r10, r3, 32,  4, 44, r8, r4, r5, r6, r7  // i=41
  MT_W_STEP_2  r12, r11, r2, 36,  8, 48, r7, r8, r4, r5, r6  // i=42
  MT_W_STEP_2  r10, r12, r3, 40, 12, 52, r6, r7, r8, r4, r5  // i=43
  MT_W_STEP_2  r11, r10, r2, 44, 16, 56, r5, r6, r7, r8, r4  // i=44
  MT_W_STEP_2  r12, r11, r3, 48, 20, 60, r4, r5, r6, r7, r8  // i=45
  MT_W_STEP_2  r10, r12, r2, 52, 24,  0, r8, r4, r5, r6, r7  // i=46
  MT_W_STEP_2  r11, r10, r3, 56, 28,  4, r7, r8, r4, r5, r6  // i=47
  MT_W_STEP_2  r12, r11, r2, 60, 32,  8, r6, r7, r8, r4, r5  // i=48
  MT_W_STEP_2  r10, r12, r3,  0, 36, 12, r5, r6, r7, r8, r4  // i=49
  MT_W_STEP_2  r11, r10, r2,  4, 40, 16, r4, r5, r6, r7, r8  // i=50
  MT_W_STEP_2  r12, r11, r3,  8, 44, 20, r8, r4, r5, r6, r7  // i=51
  MT_W_STEP_2  r10, r12, r2, 12, 48, 24, r7, r8, r4, r5, r6  // i=52
  MT_W_STEP_2  r11, r10, r3, 16, 52, 28, r6, r7, r8, r4, r5  // i=53
  MT_W_STEP_2  r12, r11, r2, 20, 56, 32, r5, r6, r7, r8, r4  // i=54
  MT_W_STEP_2  r10, r12, r3, 24, 60, 36, r4, r5, r6, r7, r8  // i=55
  MT_W_STEP_2  r11, r10, r2, 28,  0, 40, r8, r4, r5, r6, r7  // i=56
  MT_W_STEP_2  r12, r11, r3, 32,  4, 44, r7, r8, r4, r5, r6  // i=57
  MT_W_STEP_2  r10, r12, r2, 36,  8, 48, r6, r7, r8, r4, r5  // i=58
  MT_W_STEP_2  r11, r10, r3, 40, 12, 52, r5, r6, r7, r8, r4  // i=59

  // Rounds 60..79: Parity, K3 = 0xCA62C1D6.
  ldr r9, =0xCA62C1D6
  MT_W_STEP_13 r12, r11, r2, 44, 16, 56, r4, r5, r6, r7, r8  // i=60
  MT_W_STEP_13 r10, r12, r3, 48, 20, 60, r8, r4, r5, r6, r7  // i=61
  MT_W_STEP_13 r11, r10, r2, 52, 24,  0, r7, r8, r4, r5, r6  // i=62
  MT_W_STEP_13 r12, r11, r3, 56, 28,  4, r6, r7, r8, r4, r5  // i=63
  MT_W_STEP_13 r10, r12, r2, 60, 32,  8, r5, r6, r7, r8, r4  // i=64
  MT_W_STEP_13 r11, r10, r3,  0, 36, 12, r4, r5, r6, r7, r8  // i=65
  MT_W_STEP_13 r12, r11, r2,  4, 40, 16, r8, r4, r5, r6, r7  // i=66
  MT_W_STEP_13 r10, r12, r3,  8, 44, 20, r7, r8, r4, r5, r6  // i=67
  MT_W_STEP_13 r11, r10, r2, 12, 48, 24, r6, r7, r8, r4, r5  // i=68
  MT_W_STEP_13 r12, r11, r3, 16, 52, 28, r5, r6, r7, r8, r4  // i=69
  MT_W_STEP_13 r10, r12, r2, 20, 56, 32, r4, r5, r6, r7, r8  // i=70
  MT_W_STEP_13 r11, r10, r3, 24, 60, 36, r8, r4, r5, r6, r7  // i=71
  MT_W_STEP_13 r12, r11, r2, 28,  0, 40, r7, r8, r4, r5, r6  // i=72 (stores W[71], not W[72])
  MT_W_TAIL_13 r10,      r3,      4, 44, r6, r7, r8, r4, r5  // i=73
  MT_W_TAIL_13 r11,      r2,      8, 48, r5, r6, r7, r8, r4  // i=74
  MT_W_TAIL_13 r12,      r3,     12, 52, r4, r5, r6, r7, r8  // i=75
  MT_W_TAIL_13 r10,      r2,     16, 56, r8, r4, r5, r6, r7  // i=76
  MT_W_LAST_13 r11,      r3,     20, 60, r7, r8, r4, r5, r6  // i=77
  MT_W_LAST_13 r12,      r2,     24,  0, r6, r7, r8, r4, r5  // i=78
  MT_W_LAST_13 r10,      r3,     28,  4, r5, r6, r7, r8, r4  // i=79

  // Feed-forward add mid[0..4] -> r4..r8 and return.
  ldr r0, [sp, #64]
  ldr lr, [sp, #68]
  ldm r0, {r1, r2, r3, r9, r10}
  add r4, r4, r1
  add r5, r5, r2
  add r6, r6, r3
  add r7, r7, r9
  add r8, r8, r10
  bx lr
.pool
.size sha1_compress_20_core, .-sha1_compress_20_core

// void mt7697_sha1_compress_20(const uint32_t mid[5], const uint32_t msg[5], uint32_t out[5])
.global mt7697_sha1_compress_20
.type mt7697_sha1_compress_20, %function
.thumb_func
mt7697_sha1_compress_20:
  push {r4-r11, lr}         // 36 bytes
  sub sp, sp, #84           // +84 = 120 bytes (8-byte AAPCS aligned)
  str r2, [sp, #72]
  ldm r1, {r4-r8}
  bl sha1_compress_20_core
  ldr r2, [sp, #72]
  stm r2, {r4-r8}
  // Wipe entire local stack frame and caller-saved scratch registers.
  movs r0, #0
  mov r1, sp
  movs r2, #21
1:
  str r0, [r1], #4
  subs r2, r2, #1
  bne 1b
  movs r1, #0
  movs r3, #0
  mov r12, r0
  add sp, sp, #84
  pop {r4-r11, pc}
.size mt7697_sha1_compress_20, .-mt7697_sha1_compress_20

// void mt7697_sha1_pbkdf2_rounds(const uint32_t ipad[5], const uint32_t opad[5],
//                                uint32_t u[5], uint32_t acc[5], uint32_t rounds)
.global mt7697_sha1_pbkdf2_rounds
.type mt7697_sha1_pbkdf2_rounds, %function
.thumb_func
mt7697_sha1_pbkdf2_rounds:
  push {r4-r11, lr}         // 36 bytes
  ldr r12, [sp, #36]        // 5th argument: rounds
  sub sp, sp, #100          // +100 = 136 bytes (8-byte AAPCS aligned)
  str r0, [sp, #72]         // ipad
  str r1, [sp, #76]         // opad
  str r3, [sp, #80]         // acc
  str r12, [sp, #84]        // rounds
  ldm r2, {r4-r8}           // U_1
2:
  ldr r0, [sp, #72]         // ipad
  bl sha1_compress_20_core
  ldr r0, [sp, #76]         // opad
  bl sha1_compress_20_core
  ldr r0, [sp, #80]         // acc[0..4] ^= U_i
  ldm r0, {r1, r2, r3, r9, r10}
  eor r1, r1, r4
  eor r2, r2, r5
  eor r3, r3, r6
  eor r9, r9, r7
  eor r10, r10, r8
  stm r0, {r1, r2, r3, r9, r10}
  ldr r1, [sp, #84]
  subs r1, r1, #1
  str r1, [sp, #84]
  bne 2b
  // Wipe entire local stack frame and caller-saved scratch registers.
  movs r0, #0
  mov r1, sp
  movs r2, #25
3:
  str r0, [r1], #4
  subs r2, r2, #1
  bne 3b
  movs r1, #0
  movs r3, #0
  mov r12, r0
  add sp, sp, #100
  pop {r4-r11, pc}
.size mt7697_sha1_pbkdf2_rounds, .-mt7697_sha1_pbkdf2_rounds
