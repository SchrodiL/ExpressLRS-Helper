/*
 * Self-checking RV32IMC guest program for tools/rv32sim.
 *
 * Each exported function returns 0 on success, or a test id (>= 101) on the
 * first failed check.  Compiled bare-metal by build.mjs and called from Node
 * through RV32.callFunction(), so both the decoder and the ELF/ABI glue are
 * exercised without needing main() or any syscalls.
 */
    .macro CHECK_EQ reg, val, id
        li t6, \val
        beq \reg, t6, .Lchk_ok\@
        li a0, \id
        j fail_done
.Lchk_ok\@:
    .endm

    .macro FAIL id
        li a0, \id
        j fail_done
    .endm

    .section .text.init, "ax"
    .option norvc
    .global _start
_start:
    ebreak
    j _start

    .section .text
    .option norvc
    .global run_base_tests
    .type run_base_tests, @function
# RV32I + RV32M + unaligned memory.  Returns 0 or 100 + check id.
run_base_tests:
    addi sp, sp, -48
    sw ra, 44(sp)

    # --- LUI / AUIPC ---
    lui t0, 0x12345
    li t1, 0x12345000
    CHECK_EQ t0, 0x12345000, 101
1:  auipc t0, 0
    la t1, 1b
    beq t0, t1, 2f
    FAIL 102
2:

    # --- OP-IMM ---
    addi t0, zero, -5
    CHECK_EQ t0, -5, 103
    slti t0, t0, -4
    CHECK_EQ t0, 1, 104
    addi t0, zero, -5
    slti t0, t0, -5
    CHECK_EQ t0, 0, 105
    addi t0, zero, -5
    sltiu t0, t0, 1
    CHECK_EQ t0, 0, 106
    sltiu t0, zero, -1
    CHECK_EQ t0, 1, 107
    li t0, -5
    xori t0, t0, -1
    CHECK_EQ t0, 4, 108
    ori t0, zero, 0x5a5
    CHECK_EQ t0, 0x5a5, 109
    andi t0, t0, 0x50
    CHECK_EQ t0, 0, 110
    li t0, 0x12
    andi t0, t0, 0x15
    CHECK_EQ t0, 0x10, 111
    li t0, 1
    slli t0, t0, 31
    CHECK_EQ t0, 0x80000000, 112
    srli t0, t0, 31
    CHECK_EQ t0, 1, 113
    li t0, 0x80000000
    srai t0, t0, 31
    CHECK_EQ t0, -1, 114

    # --- OP ---
    li t0, 10
    li t1, 3
    add t2, t0, t1
    CHECK_EQ t2, 13, 115
    sub t2, t0, t1
    CHECK_EQ t2, 7, 116
    sll t2, t0, t1
    CHECK_EQ t2, 80, 117
    slt t2, t1, t0
    CHECK_EQ t2, 1, 118
    li t4, -1
    sltu t2, t4, t0
    CHECK_EQ t2, 0, 119
    sltu t2, t0, t4
    CHECK_EQ t2, 1, 120
    xor t2, t0, t1
    CHECK_EQ t2, 9, 121
    srl t2, t4, t1
    CHECK_EQ t2, 0x1fffffff, 122
    li t0, 0x80000000
    li t1, 31
    sra t2, t0, t1
    CHECK_EQ t2, -1, 123
    li t3, 1
    or t2, t0, t3
    CHECK_EQ t2, 0x80000001, 124
    and t2, t0, t3
    CHECK_EQ t2, 0, 125
    addi zero, zero, 123
    CHECK_EQ zero, 0, 126

    # --- all six branches, taken and not taken ---
    li t0, -1
    li t1, 1
    beq t0, t1, fail_127
    bne t0, t0, fail_128
    blt t0, t1, 2f
    j fail_129
2:  bge t1, t0, 3f
    j fail_130
3:  bltu t1, t0, 4f
    j fail_131
4:  bgeu t0, t1, 5f
    j fail_132
5:  blt t1, t0, fail_133
    bge t0, t1, fail_134
    bltu t0, t1, fail_135
    bgeu t1, t0, fail_136
    j 6f
fail_127: FAIL 127
fail_128: FAIL 128
fail_129: FAIL 129
fail_130: FAIL 130
fail_131: FAIL 131
fail_132: FAIL 132
fail_133: FAIL 133
fail_134: FAIL 134
fail_135: FAIL 135
fail_136: FAIL 136
6:
    # --- JAL / JALR (including clearing bit 0 of the JALR target) ---
    jal ra, jal_target
jal_back:
    la t0, jal_back
    beq s0, t0, 7f
    FAIL 137
7:  la t1, jalr_target
    addi t1, t1, 1
    jalr ra, 0(t1)
jalr_back:
    la t0, jalr_back
    beq s1, t0, 8f
    FAIL 138
8:

    # --- loads / stores: sizes, sign extension, unaligned ---
    la s0, scratch
    li t0, 0x80ff7f01
    sw t0, 0(s0)
    lw t1, 0(s0)
    CHECK_EQ t1, 0x80ff7f01, 139
    lb t1, 0(s0)
    CHECK_EQ t1, 1, 140
    lb t1, 1(s0)
    CHECK_EQ t1, 0x7f, 141
    lb t1, 2(s0)
    CHECK_EQ t1, -1, 142
    lb t1, 3(s0)
    CHECK_EQ t1, -128, 143
    lbu t1, 3(s0)
    CHECK_EQ t1, 128, 144
    lh t1, 0(s0)
    CHECK_EQ t1, 0x7f01, 145
    lh t1, 2(s0)
    CHECK_EQ t1, -32513, 146
    lhu t1, 2(s0)
    CHECK_EQ t1, 0x80ff, 147
    sw zero, 4(s0)
    lw t1, 1(s0)              # unaligned LW: bytes 7f ff 80 00
    CHECK_EQ t1, 0x0080ff7f, 148
    li t0, 0xa5
    sb t0, 5(s0)
    lbu t1, 5(s0)
    CHECK_EQ t1, 0xa5, 149
    li t0, 0xbeef
    sh t0, 6(s0)
    lhu t1, 6(s0)
    CHECK_EQ t1, 0xbeef, 150
    li t0, 0x11223344
    sw t0, 9(s0)              # unaligned SW
    lw t1, 9(s0)
    CHECK_EQ t1, 0x11223344, 151

    # --- M extension: low/high multiplies, signed/unsigned mixes, div-by-zero ---
    li t0, 1234567
    li t1, 7654321
    mul t2, t0, t1
    CHECK_EQ t2, 844062807, 152
    li t0, -3
    li t1, 5
    mul t2, t0, t1
    CHECK_EQ t2, -15, 153
    li t0, 0x80000000
    li t1, 2
    mulh t2, t0, t1
    CHECK_EQ t2, -1, 154
    mulhu t2, t0, t1
    CHECK_EQ t2, 1, 155
    li t0, -1
    li t1, -1
    mulh t2, t0, t1
    CHECK_EQ t2, 0, 156
    mulhu t2, t0, t0
    CHECK_EQ t2, 0xfffffffe, 157
    li t0, -1
    li t1, 2
    mulhsu t2, t0, t1
    CHECK_EQ t2, -1, 158
    li t0, 0x7fffffff
    li t1, -1
    mulhsu t2, t0, t1
    CHECK_EQ t2, 0x7ffffffe, 159
    li t0, -100
    li t1, 7
    div t2, t0, t1
    CHECK_EQ t2, -14, 160
    rem t2, t0, t1
    CHECK_EQ t2, -2, 161
    li t0, 100
    li t1, -7
    divu t2, t0, t1
    CHECK_EQ t2, 0, 162
    remu t2, t0, t1
    CHECK_EQ t2, 100, 163
    li t0, -100
    li t1, 7
    divu t2, t0, t1
    CHECK_EQ t2, 613566742, 164
    remu t2, t0, t1
    CHECK_EQ t2, 2, 165
    li t1, 0
    li t0, 42
    div t2, t0, t1
    CHECK_EQ t2, -1, 166
    divu t2, t0, t1
    CHECK_EQ t2, 0xffffffff, 167
    rem t2, t0, t1
    CHECK_EQ t2, 42, 168
    remu t2, t0, t1
    CHECK_EQ t2, 42, 169
    li t0, 0x80000000
    li t1, -1
    div t2, t0, t1
    CHECK_EQ t2, 0x80000000, 170
    rem t2, t0, t1
    CHECK_EQ t2, 0, 171

    lw ra, 44(sp)
    addi sp, sp, 48
    li a0, 0
    ret
jal_target:
    mv s0, ra
    ret
jalr_target:
    mv s1, ra
    ret
fail_done:
    lw ra, 44(sp)
    addi sp, sp, 48
    ret
    .size run_base_tests, .-run_base_tests

    .section .text
    .option rvc
    .purgem CHECK_EQ
    .purgem FAIL
    .macro CHECK_EQ reg, val, id
        li t6, \val
        beq \reg, t6, .Lchk_ok\@
        li a0, \id
        j cfail_done
.Lchk_ok\@:
    .endm
    .macro FAIL id
        li a0, \id
        j cfail_done
    .endm
    .global run_compressed_tests
    .type run_compressed_tests, @function
# Explicit RVC instructions (assembler is in RVC mode).  Returns 0 or 200 + id.
run_compressed_tests:
    c.addi16sp sp, -32
    c.swsp ra, 24(sp)

    # c.nop / c.li / c.addi / sign extension
    c.nop
    c.li a0, 15
    c.addi a0, -3
    CHECK_EQ a0, 12, 201
    c.li a0, -32
    CHECK_EQ a0, -32, 202
    c.addi a0, 31
    CHECK_EQ a0, -1, 203

    # c.addi16sp immediate layout: 16, 32, 160, 256, 496, -32, -160, -256, -512
    c.mv t0, sp
    c.addi16sp sp, -512
    sub t1, t0, sp
    CHECK_EQ t1, 512, 204
    c.addi16sp sp, 496
    sub t1, sp, t0
    CHECK_EQ t1, -16, 205
    c.addi16sp sp, 16
    c.mv t0, sp
    c.addi16sp sp, -160
    sub t1, t0, sp
    CHECK_EQ t1, 160, 206
    c.addi16sp sp, 160
    bne sp, t0, fail_207

    # c.addi4spn immediate layout (bits 5:4, 9:6, 2, 3)
    c.addi4spn a1, sp, 16
    sub t0, a1, sp
    CHECK_EQ t0, 16, 208
    c.addi4spn a1, sp, 256
    sub t0, a1, sp
    CHECK_EQ t0, 256, 209
    c.addi4spn a1, sp, 1020
    sub t0, a1, sp
    CHECK_EQ t0, 1020, 210

    # c.lui (positive and negative 6-bit immediate, shifted left 12)
    c.lui a2, 5
    CHECK_EQ a2, 0x5000, 211
    c.lui a2, 31
    CHECK_EQ a2, 0x1f000, 212
    c.lui a2, 0xfffff
    CHECK_EQ a2, 0xfffff000, 213

    # c.mv / c.add
    c.li a0, 12
    c.mv a3, a0
    c.add a3, a0
    CHECK_EQ a3, 24, 214

    # compressed ALU on x8..x15
    c.li s0, 9
    c.li s1, 4
    c.sub s0, s1
    CHECK_EQ s0, 5, 215
    c.li s0, 9
    c.xor s0, s1
    CHECK_EQ s0, 13, 216
    c.li s0, 9
    c.and s0, s1
    CHECK_EQ s0, 0, 217
    c.li s0, 9
    c.or s0, s1
    CHECK_EQ s0, 13, 218
    c.andi s0, 5
    CHECK_EQ s0, 5, 219
    c.srli s0, 1
    CHECK_EQ s0, 2, 220
    c.li s0, -5
    c.srai s0, 1
    CHECK_EQ s0, -3, 221
    c.li s0, 3
    c.slli s0, 5
    CHECK_EQ s0, 96, 222
    c.li a4, 7
    c.slli a4, 17
    CHECK_EQ a4, 0xe0000, 223

    # stack-pointer-relative memory: offsets 4 / 32 / 64 / 124 / 252
    c.addi16sp sp, -256
    li a0, 0x11111111
    c.swsp a0, 4(sp)
    li a0, 0x22222222
    c.swsp a0, 32(sp)
    li a0, 0x33333333
    c.swsp a0, 64(sp)
    li a0, 0x44444444
    c.swsp a0, 124(sp)
    li a0, 0x55555555
    c.swsp a0, 252(sp)
    c.lwsp a1, 4(sp)
    CHECK_EQ a1, 0x11111111, 224
    c.lwsp a1, 32(sp)
    CHECK_EQ a1, 0x22222222, 225
    c.lwsp a1, 64(sp)
    CHECK_EQ a1, 0x33333333, 226
    c.lwsp a1, 124(sp)
    CHECK_EQ a1, 0x44444444, 227
    c.lwsp a1, 252(sp)
    CHECK_EQ a1, 0x55555555, 228
    c.addi16sp sp, 256

    # x8..x15 base+offset LW/SW
    c.addi16sp sp, -160
    c.mv s0, sp
    li a0, 0x01020304
    c.sw a0, 4(s0)
    li a0, 0x12131415
    c.sw a0, 8(s0)
    li a0, 0x23242526
    c.sw a0, 32(s0)
    li a0, 0x34353637
    c.sw a0, 64(s0)
    li a0, 0x45464748
    c.sw a0, 124(s0)
    c.lw a1, 4(s0)
    CHECK_EQ a1, 0x01020304, 229
    c.lw a1, 8(s0)
    CHECK_EQ a1, 0x12131415, 230
    c.lw a1, 32(s0)
    CHECK_EQ a1, 0x23242526, 231
    c.lw a1, 64(s0)
    CHECK_EQ a1, 0x34353637, 232
    c.lw a1, 124(s0)
    CHECK_EQ a1, 0x45464748, 233
    c.addi16sp sp, 160

    # c.beqz / c.bnez: taken, not taken, and a backward branch loop
    c.li s0, 0
    c.li s1, 3
    c.beqz s0, 7f
    j fail_234
7:  c.bnez s0, fail_235
    c.beqz s1, fail_236
    c.bnez s1, 8f
    j fail_237
8:
    c.li s0, 0
    c.li s1, 6
9:  c.addi s0, 3
    c.addi s1, -1
    c.bnez s1, 9b
    CHECK_EQ s0, 18, 238

    # Far forward c.beqz skipping 200 bytes of filler + a failure jump
    c.li s0, 0
    c.beqz s0, 10f
    .rept 100
    c.nop
    .endr
    j fail_239
10:

    # c.j / c.jal and their link values; c.j backward
    c.j 11f
    j fail_240
cjal_back:
    la t0, cjal_back
    beq s2, t0, 28f
    FAIL 241
28: c.j 12f
11: c.li a0, 5
    c.beqz a0, fail_242
    c.jal cjal_target
cjal_ret:
    la t0, cjal_ret
    beq s2, t0, 29f
    FAIL 241
29: c.j 12f
cjal_target:
    c.mv s2, ra
    c.jr ra
12: c.j 13f
fail_243:
    j cfail_done
13:
    # c.j forward/backward round trip
    c.j 31f
30: c.li a0, 0
    c.j 32f
31: c.li a0, 1
    c.j 30b
fail_246:
    j cfail_done
32:
    # c.jr / c.jalr
    la t0, cjalr_target
    c.jalr t0
cjalr_ret:
    la t0, cjalr_ret
    beq s3, t0, 33f
    FAIL 244
33: la t0, cjr_target
    c.jr t0
    j fail_245
cjr_target:
    c.li a0, 0
    c.lwsp ra, 24(sp)
    c.addi16sp sp, 32
    ret
cjalr_target:
    c.mv s3, ra
    c.jr ra

fail_207: FAIL 207
fail_234: FAIL 234
fail_235: FAIL 235
fail_236: FAIL 236
fail_237: FAIL 237
fail_239: FAIL 239
fail_240: FAIL 240
fail_242: FAIL 242
fail_245: FAIL 245
cfail_done:
    lw ra, 24(sp)
    c.addi16sp sp, 32
    ret
    .size run_compressed_tests, .-run_compressed_tests

    .section .text
    .option norvc
    .purgem CHECK_EQ
    .purgem FAIL
    .macro CHECK_EQ reg, val, id
        li t6, \val
        beq \reg, t6, .Lchk_ok\@
        li a0, \id
        j tfail_done
.Lchk_ok\@:
    .endm
    .macro FAIL id
        li a0, \id
        j tfail_done
    .endm
    .global run_trap_test
    .type run_trap_test, @function
# Zicsr register/immediate forms, mtvec/ecall/mepc/mcause/mret, cycle/instret.
run_trap_test:
    addi sp, sp, -16
    sw ra, 12(sp)
    la t0, trap_handler
    csrw mtvec, t0
    csrwi mscratch, 0
    li t1, 0x1234
    csrw mscratch, t1
    csrr t2, mscratch
    CHECK_EQ t2, 0x1234, 201
    csrrwi t3, mscratch, 7
    csrr t2, mscratch
    CHECK_EQ t2, 7, 202
    csrsi mscratch, 8
    csrr t2, mscratch
    CHECK_EQ t2, 15, 203
    csrci mscratch, 3
    csrr t2, mscratch
    CHECK_EQ t2, 12, 204
    rdcycle t0
    bnez t0, 14f
    j fail_trap_205
14: rdinstret t0
    bnez t0, 15f
    j fail_trap_205
15:
    li s0, 0
    li s1, 0
    li s2, 0
    ecall
ecall_resume:
    CHECK_EQ s0, 0x55, 206
    la t0, ecall_resume
    beq s1, t0, 16f
    FAIL 207
16: CHECK_EQ s2, 11, 208
    csrw mtvec, zero
    lw ra, 12(sp)
    addi sp, sp, 16
    li a0, 0
    ret
fail_trap_205: FAIL 205
tfail_done:
    lw ra, 12(sp)
    addi sp, sp, 16
    ret
trap_handler:
    csrr s1, mepc
    csrr s2, mcause
    addi s1, s1, 4
    csrw mepc, s1
    li s0, 0x55
    mret
    .size run_trap_test, .-run_trap_test

    .section .data
    .balign 4
scratch:
    .space 64
