// SPDX-License-Identifier: GPL-2.0
// Position-independent EL1 kexec trampoline & ABI stubs for Honor X9d (GKI 6.1.157).

	.section .init.text, "ax"
	.align 2
	.word 0x36b1c5a6
	.global init_module
	.type init_module, %function
init_module:
	paciasp
	stp	x29, x30, [sp, #-16]!
	mov	x29, sp
	bl	kexec_mtn_init
	ldp	x29, x30, [sp], #16
	autiasp
	ret
	.size init_module, . - init_module

	.section .exit.text, "ax"
	.align 2
	.word 0xa540670c
	.global cleanup_module
	.type cleanup_module, %function
cleanup_module:
	paciasp
	autiasp
	ret
	.size cleanup_module, . - cleanup_module

	.text
	.align 2

// uint64_t kexec_va_to_pa(uint64_t va)
	.global kexec_va_to_pa
	.type kexec_va_to_pa, %function
kexec_va_to_pa:
	at	s1e1r, x0
	isb
	mrs	x0, par_el1
	ret
	.size kexec_va_to_pa, . - kexec_va_to_pa

// void kexec_read_sysregs(uint64_t out[6])
	.global kexec_read_sysregs
	.type kexec_read_sysregs, %function
kexec_read_sysregs:
	mrs	x1, CurrentEL
	mrs	x2, sctlr_el1
	stp	x1, x2, [x0, #0]
	mrs	x1, tcr_el1
	mrs	x2, mair_el1
	stp	x1, x2, [x0, #16]
	mrs	x1, ttbr0_el1
	mrs	x2, ttbr1_el1
	stp	x1, x2, [x0, #32]
	ret
	.size kexec_read_sysregs, . - kexec_read_sysregs

// void kexec_dcache_clean_poc(uint64_t start, uint64_t len)
	.global kexec_dcache_clean_poc
	.type kexec_dcache_clean_poc, %function
kexec_dcache_clean_poc:
	cbz	x1, .Ldc_done
	mrs	x2, ctr_el0
	ubfx	x2, x2, #16, #4
	mov	x3, #4
	lsl	x3, x3, x2		// line size bytes
	sub	x4, x3, #1
	add	x1, x0, x1		// end
	bic	x0, x0, x4		// align start down
.Ldc_loop:
	dc	cvac, x0
	add	x0, x0, x3
	cmp	x0, x1
	b.lo	.Ldc_loop
.Ldc_done:
	dsb	sy
	ret
	.size kexec_dcache_clean_poc, . - kexec_dcache_clean_poc

// void kexec_icache_inval_all(void)
	.global kexec_icache_inval_all
	.type kexec_icache_inval_all, %function
kexec_icache_inval_all:
	ic	iallu
	dsb	sy
	isb
	ret
	.size kexec_icache_inval_all, . - kexec_icache_inval_all

// void kexec_call_void(void *fn)
	.global kexec_call_void
	.type kexec_call_void, %function
kexec_call_void:
	paciasp
	stp	x29, x30, [sp, #-16]!
	mov	x29, sp
	blr	x0
	ldp	x29, x30, [sp], #16
	autiasp
	ret
	.size kexec_call_void, . - kexec_call_void

// Position-independent physical-mode trampoline (< 4096 bytes).
// Args: x0=sg_head_phys, x1=entry_phys, x2=dtb_phys, x3=tramp_phys, x4=l1_phys, x5=mode
//       mode: 0=full jump, 2=halt after MMU off, 3=halt after copy before br x20.
// Invoked directly in .text (PXN=0) so TTBR0 identity map (PXN=0) is live before branching to tramp_phys.
	.align 3
	.global kexec_trampoline_start
	.type kexec_trampoline_start, %function
kexec_trampoline_start:
	mov	x19, x0			// sg_head_phys
	mov	x20, x1			// entry_phys (0xA8000000)
	mov	x21, x2			// dtb_phys   (0xB1000000)
	mov	x22, x3			// tramp_phys
	mov	x23, x4			// l1_phys
	mov	x24, x5			// mode

	// Mask all interrupts and disable GICv3 Group-1 CPU signaling.
	msr	daifset, #0xf
	msr	S3_0_C12_C12_7, xzr	// ICC_IGRPEN1_EL1 = 0
	isb

	// Configure TCR_EL1 low half: EPD0=0, T0SZ=25 (39-bit), TG0=4K, SH0=IS, ORGN0/IRGN0=WB-RWA.
	mrs	x8, tcr_el1
	movz	x9, #0xffbf
	bic	x8, x8, x9
	movz	x9, #0x3519
	orr	x8, x8, x9
	msr	tcr_el1, x8
	isb

	// Install identity-map TTBR0 and flush TLB.
	msr	ttbr0_el1, x23
	isb
	tlbi	vmalle1
	dsb	sy
	isb

	// Jump to the identity-mapped VA == PA copy of .Lphys.
	adr	x8, kexec_trampoline_start
	adr	x9, .Lphys
	sub	x9, x9, x8
	add	x9, x22, x9
	br	x9

.Lphys:
	// Turn off MMU, caches, alignment, WXN, PAC, MTE, and tag checks at EL1.
	mrs	x8, sctlr_el1
	movz	x9, #0x301f
	movk	x9, #0xc808, lsl #16
	movk	x9, #0x0fc0, lsl #32
	bic	x8, x8, x9
	msr	sctlr_el1, x8
	isb
	tlbi	vmalle1
	dsb	sy
	isb

	cmp	x24, #2
	b.eq	.Lhalt

	// Wait for pending UFS transfer/task-mgmt doorbells to drain without resetting UFS or ICE.
	movz	x10, #0x1d8, lsl #16
	movk	x10, #0x4000
	movz	x13, #0x20, lsl #16
.Lufs_wait:
	ldr	w11, [x10, #0x58]	// UTRLDBR
	ldr	w12, [x10, #0x78]	// UTMRLDBR
	orr	w11, w11, w12
	cbz	w11, .Lufs_idle
	subs	x13, x13, #1
	b.ne	.Lufs_wait
.Lufs_idle:

	// Clear stale Linux apps_smmu SMR entry for UFS stream 0x60 so next OS can claim it cleanly.
	movz	x10, #0x1500, lsl #16
	ldr	w11, [x10, #0x20]	// IDR0
	and	w11, w11, #0xff		// NUMSMRG
	cmp	w11, #128
	b.ls	.Lsmr_cap_ok
	mov	w11, #128
.Lsmr_cap_ok:
	mov	x12, xzr
	add	x13, x10, #0x800	// SMR[0]
	movz	w14, #0x0060
	movk	w14, #0x8000, lsl #16	// valid=1, sid=0x0060
	movz	w8, #0xffff
	movk	w8, #0x8000, lsl #16	// mask valid bit + sid
.Lsmr_loop:
	cmp	x12, x11
	b.hs	.Lsmr_done
	ldr	w9, [x13, x12, lsl #2]
	and	w9, w9, w8
	cmp	w9, w14
	b.ne	.Lsmr_next
	str	wzr, [x13, x12, lsl #2]
	dsb	sy
.Lsmr_next:
	add	x12, x12, #1
	b	.Lsmr_loop
.Lsmr_done:

	// Read data cache line size (bytes) into x15, mask into x16.
	mrs	x14, ctr_el0
	ubfx	x14, x14, #16, #4
	mov	x15, #4
	lsl	x15, x15, x14
	sub	x16, x15, #1

	// Invalidate stale cache lines covering UEFI FD region [0xA7000000, 0xA7600000).
	movz	x10, #0xa700, lsl #16
	movz	x11, #0xa760, lsl #16
.Lfd_ivac:
	dc	ivac, x10
	add	x10, x10, x15
	cmp	x10, x11
	b.lo	.Lfd_ivac
	dsb	sy

	// Walk linked 4 KiB scatter-gather pages starting at x19.
	// Layout: 170 entries of { u64 src_phys; u64 dst_phys; u64 len; } [0..4079],
	//         u64 next_sg_phys at offset 4080.
.Lsg_page:
	cbz	x19, .Lcopy_done
	mov	x17, x19		// cursor
	mov	x18, #170		// entries left in page

.Lsg_entry:
	cbz	x18, .Lsg_next
	ldp	x10, x11, [x17, #0]	// x10 = src_phys, x11 = dst_phys
	ldr	x12, [x17, #16]		// x12 = len
	cbz	x12, .Lsg_next

	// Invalidate destination lines so dirty Linux lines cannot overwrite new bytes.
	bic	x13, x11, x16
	add	x14, x11, x12
.Ldst_ivac:
	dc	ivac, x13
	add	x13, x13, x15
	cmp	x13, x14
	b.lo	.Ldst_ivac
	dsb	sy

	// Copy 16-byte chunks.
.Lcp16:
	cmp	x12, #16
	b.lo	.Lcp1
	ldp	x8, x9, [x10], #16
	stp	x8, x9, [x11], #16
	sub	x12, x12, #16
	b	.Lcp16

	// Copy remaining tail bytes.
.Lcp1:
	cbz	x12, .Lcp_done
	ldrb	w8, [x10], #1
	strb	w8, [x11], #1
	sub	x12, x12, #1
	b	.Lcp1

.Lcp_done:
	add	x17, x17, #24
	sub	x18, x18, #1
	b	.Lsg_entry

.Lsg_next:
	ldr	x19, [x19, #4080]
	b	.Lsg_page

.Lcopy_done:
	dsb	sy
	ic	iallu
	dsb	sy
	isb

	cmp	x24, #3
	b.eq	.Lhalt

	// Standard ARM64 boot protocol entry: x0 = dtb_phys, x1..x3 = 0.
	mov	x0, x21
	mov	x1, xzr
	mov	x2, xzr
	mov	x3, xzr
	br	x20

.Lhalt:
	wfi
	b	.Lhalt

	.align 3
	.global kexec_trampoline_end
kexec_trampoline_end:

	.section .note.gnu.property, "a", @note
	.align 3
	.long 4, 16, 5
	.asciz "GNU"
	.long 0xc0000000, 4, 2, 0

	// ARM64 GKI module loader requires .plt, .init.plt, and .text.ftrace_trampoline (AX, size >= 1).
	.section .plt, "ax", @progbits
	.align 4
	.byte 0

	.section .init.plt, "ax", @progbits
	.byte 0

	.section .text.ftrace_trampoline, "ax", @progbits
	.byte 0
