/*
 * PSP Debug Bridge: default exception handler (crash log), entry in assembly.
 *
 * Adapted from PSPLINK psplink/exception_asm.S
 * (https://github.com/pspdev/psplinkusb), "exception_asm.S - Asm code for
 * PSPLINK user exceptions, Copyright (c) 2005 James F <tyranid@gmail.com>",
 * under the PSPLINK license (BSD-3-Clause):
 *
 *   Copyright (c) 2005-2007 James F
 *   Copyright (c) 2005/2006 Julian T
 *   Copyright (c) 2006 Rasmus B
 *   Copyright (c) 2005 John Kelley
 *   Copyright (c) 2010-2020 pspdev
 *
 *   All rights reserved.
 *
 *   Redistribution and use in source and binary forms, with or without
 *   modification, are permitted provided that the following conditions are met:
 *
 *   1. Redistributions of source code must retain the above copyright notice, this
 *      list of conditions and the following disclaimer.
 *
 *   2. Redistributions in binary form must reproduce the above copyright notice,
 *      this list of conditions and the following disclaimer in the documentation
 *      and/or other materials provided with the distribution.
 *
 *   3. Neither the name of the copyright holder nor the names of its
 *      contributors may be used to endorse or promote products derived from
 *      this software without specific prior written permission.
 *
 *   THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
 *   AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 *   IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
 *   DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
 *   FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 *   DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
 *   SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
 *   CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
 *   OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 *   OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 *
 * Changes: only the integer registers are saved (no FPU / VFPU), the context
 * layout is our own (crash.h), and when pspdbCrashTrap returns the registers
 * are put back and the exception goes on to the handler registered before
 * ours (the kernel's or another debugger's).
 *
 * On entry (exception level, interrupts off) the kernel's dispatcher has put
 * the original v0 / v1 in COP0 control registers 4 / 5, EPC in 0, Status in 2
 * and Cause in 3; v0 holds our entry address.
 */
	.set noreorder
	.set noat

#include "crash.h"

#define BadVAddr $8
#define EPC      $14

	.extern g_crash_ctx
	.extern pspdbCrashTrap

	.global pspdbExHandler
	.ent    pspdbExHandler
pspdbExHandler:
	/* two words for the exception manager: link to the next handler */
	nop
	nop

	/* find a free context; none: straight on to the next handler */
	la		$v0, g_crash_ctx
1:
	beq		$v0, $0, chain
	nop
	lw		$v1, CTX_USED($v0)
	bnel	$v1, $0, 1b
	lw		$v0, CTX_NEXT($v0)

	addiu	$v1, $0, 1
	sw		$v1, CTX_USED($v0)

	sw		$0, CTX_R(0)($v0)
	sw		$1, CTX_R(1)($v0)
	cfc0	$1, $4					# original v0
	sw		$1, CTX_R(2)($v0)
	cfc0	$1, $5					# original v1
	sw		$1, CTX_R(3)($v0)
	sw		$4, CTX_R(4)($v0)
	sw		$5, CTX_R(5)($v0)
	sw		$6, CTX_R(6)($v0)
	sw		$7, CTX_R(7)($v0)
	sw		$8, CTX_R(8)($v0)
	sw		$9, CTX_R(9)($v0)
	sw		$10, CTX_R(10)($v0)
	sw		$11, CTX_R(11)($v0)
	sw		$12, CTX_R(12)($v0)
	sw		$13, CTX_R(13)($v0)
	sw		$14, CTX_R(14)($v0)
	sw		$15, CTX_R(15)($v0)
	sw		$16, CTX_R(16)($v0)
	sw		$17, CTX_R(17)($v0)
	sw		$18, CTX_R(18)($v0)
	sw		$19, CTX_R(19)($v0)
	sw		$20, CTX_R(20)($v0)
	sw		$21, CTX_R(21)($v0)
	sw		$22, CTX_R(22)($v0)
	sw		$23, CTX_R(23)($v0)
	sw		$24, CTX_R(24)($v0)
	sw		$25, CTX_R(25)($v0)
	sw		$26, CTX_R(26)($v0)
	sw		$27, CTX_R(27)($v0)
	sw		$28, CTX_R(28)($v0)
	sw		$29, CTX_R(29)($v0)
	sw		$30, CTX_R(30)($v0)
	sw		$31, CTX_R(31)($v0)

	mflo	$v1
	sw		$v1, CTX_LO($v0)
	mfhi	$v1
	sw		$v1, CTX_HI($v0)
	mfc0	$v1, BadVAddr
	sw		$v1, CTX_BADVADDR($v0)
	cfc0	$v1, $3					# Cause
	sw		$v1, CTX_CAUSE($v0)
	cfc0	$v1, $0					# EPC
	sw		$v1, CTX_EPC($v0)
	cfc0	$v1, $2					# Status
	sw		$v1, CTX_STATUS($v0)

/* As in PSPLINK: move the thread into kernel mode on its kernel stack */
	cfc0	$t0, $2
	cfc0	$t3, $15
	andi	$t2, $t0, 0x18
	movz	$t3, $sp, $t2			# from kernel mode: stay on this stack

	addiu	$t3, $t3, -32			# a stand-in SCCONTEXT
	sw		$t0, 0($t3)
	cfc0	$t0, $0
	sw		$t0, 4($t3)
	sw		$sp, 8($t3)
	sw		$ra, 0xC($t3)
	sw		$k1, 0x10($t3)
	sw		$zero, 0x14($t3)
	sw		$zero, 0x18($t3)
	sw		$zero, 0x1C($t3)

	cfc0	$t0, $16				# TCB
	beqz	$t0, 5f
	move	$sp, $t3
	lw		$t1, 0($t0)
	sw		$t1, 0x1C($sp)
	sw		$sp, 0($t0)
5:
	cfc0	$t0, $2
	li		$t1, 0xFFFFFFE4			# kernel mode, not exception level, interrupts still off
	and		$t0, $t0, $t1
	nop
	nop
	mtc0	$t0, $12
	nop
	move	$k1, $0

	jal		pspdbCrashTrap
	move	$a0, $v0

/* pspdbCrashTrap returned (interrupts were never turned on): put everything
 * back as it was on entry and go on to the next handler */
	lw		$v1, CTX_STATUS($v0)
	mtc0	$v1, $12				# exception level again, interrupts off
	nop

	cfc0	$t0, $16
	beqz	$t0, 6f
	nop
	lw		$t1, 0x1C($sp)
	sw		$t1, 0($t0)
6:
	sw		$0, CTX_USED($v0)		# free the context

	lw		$3, CTX_R(3)($v0)
	lw		$4, CTX_R(4)($v0)
	lw		$5, CTX_R(5)($v0)
	lw		$6, CTX_R(6)($v0)
	lw		$7, CTX_R(7)($v0)
	lw		$8, CTX_R(8)($v0)
	lw		$9, CTX_R(9)($v0)
	lw		$10, CTX_R(10)($v0)
	lw		$11, CTX_R(11)($v0)
	lw		$12, CTX_R(12)($v0)
	lw		$13, CTX_R(13)($v0)
	lw		$14, CTX_R(14)($v0)
	lw		$15, CTX_R(15)($v0)
	lw		$16, CTX_R(16)($v0)
	lw		$17, CTX_R(17)($v0)
	lw		$18, CTX_R(18)($v0)
	lw		$19, CTX_R(19)($v0)
	lw		$20, CTX_R(20)($v0)
	lw		$21, CTX_R(21)($v0)
	lw		$22, CTX_R(22)($v0)
	lw		$23, CTX_R(23)($v0)
	lw		$24, CTX_R(24)($v0)
	lw		$25, CTX_R(25)($v0)
	lw		$26, CTX_R(26)($v0)
	lw		$27, CTX_R(27)($v0)
	lw		$28, CTX_R(28)($v0)
	lw		$29, CTX_R(29)($v0)
	lw		$30, CTX_R(30)($v0)
	lw		$31, CTX_R(31)($v0)
	lw		$1, CTX_LO($v0)
	mtlo	$1
	lw		$1, CTX_HI($v0)
	mthi	$1
	lw		$1, CTX_R(1)($v0)
	/* v0 / v1 stay in COP0 control 4 / 5 for the next handler */

chain:
	la		$v0, pspdbExHandler
	lw		$v0, 0($v0)				# the next handler's entry (the exception manager wrote it)
	jr		$v0
	nop

	.end    pspdbExHandler
