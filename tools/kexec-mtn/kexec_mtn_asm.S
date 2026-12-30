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
//       mode[3:0]: 0=full jump, 2=halt after MMU off, 3=halt after copy before br x20.
//       mode[4]:   1=paint 0xE3940000, repoint active DPU SSPP, flush CTL0, switch SID 0x1c00 to VA64 bypass.
//       mode[5]:   1=skip CB SCTLR.M=0 bypass (keep 1:1 TTBR0 translation active).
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
	// First clear SCTLR_EL1.C so no new dirty lines allocate during the flush.
	mrs	x8, sctlr_el1
	bic	x8, x8, #0x4
	msr	sctlr_el1, x8
	isb

	// CCIDX-aware all-level data cache clean+invalidate to PoC before MMU off.
	// Preserves x19..x24; uses x0, x1, x8..x18 as scratch.
	mrs	x1, S3_0_C0_C7_2	// ID_AA64MMFR2_EL1
	ubfx	x1, x1, #20, #4		// CCIDX
	mrs	x8, clidr_el1
	ubfx	x9, x8, #24, #3		// LoC
	cbz	x9, .Lcf_done
	lsl	x9, x9, #1		// LoC << 1
	mov	x10, xzr		// level << 1
.Lcf_level:
	cmp	x10, x9
	b.hs	.Lcf_done
	add	x11, x10, x10, lsr #1	// 3 * level
	lsr	x11, x8, x11
	and	x11, x11, #7		// Ctype
	cmp	x11, #2
	b.lt	.Lcf_next_level
	msr	csselr_el1, x10
	isb
	mrs	x12, ccsidr_el1
	and	x13, x12, #7
	add	x13, x13, #4		// line_shift
	cbnz	x1, .Lcf_ccidx
	ubfx	x14, x12, #3, #10	// max_way (CCIDX=0)
	ubfx	x15, x12, #13, #15	// max_set (CCIDX=0)
	b	.Lcf_geom_ok
.Lcf_ccidx:
	ubfx	x14, x12, #3, #21	// max_way (CCIDX=1)
	ubfx	x15, x12, #32, #24	// max_set (CCIDX=1)
.Lcf_geom_ok:
	clz	w16, w14		// way_shift
	mov	x17, x15		// set
.Lcf_set:
	mov	x18, x14		// way
.Lcf_way:
	lsl	w0, w18, w16
	lsl	w11, w17, w13
	orr	w0, w0, w11
	orr	w0, w0, w10
	dc	cisw, x0
	subs	x18, x18, #1
	b.ge	.Lcf_way
	subs	x17, x17, #1
	b.ge	.Lcf_set
.Lcf_next_level:
	add	x10, x10, #2
	b	.Lcf_level
.Lcf_done:
	dsb	sy
	isb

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

	and	x8, x24, #0xf
	cmp	x8, #2
	b.eq	.Lhalt

	// Optional DPU live linear-framebuffer handoff (mode bit 4).
	// Preserves x19..x24; uses only x8..x18 as scratch.
	tbz	x24, #4, .Ldpu_skip

	// 1. Paint 0xE3940000 (1200x2640x4 = 0xC15C00 bytes):
	//    top 200 rows (0xEA600 bytes) bright cyan 0xFF00E5FF, rest dark navy 0xFF0A1428.
	movz	x10, #0xe394, lsl #16
	movz	x8, #0xe5ff
	movk	x8, #0xff00, lsl #16
	movk	x8, #0xe5ff, lsl #32
	movk	x8, #0xff00, lsl #48
	movz	x11, #0xd4c0		// 0xEA600 / 8 = 120000 = 0x1D4C0
	movk	x11, #0x0001, lsl #16
.Ldpu_cyan:
	str	x8, [x10], #8
	subs	x11, x11, #1
	b.ne	.Ldpu_cyan

	movz	x8, #0x1428
	movk	x8, #0xff0a, lsl #16
	movk	x8, #0x1428, lsl #32
	movk	x8, #0xff0a, lsl #48
	movz	x11, #0x56c0		// 0xB2B600 / 8 = 1464000 = 0x1656C0
	movk	x11, #0x0016, lsl #16
.Ldpu_navy:
	str	x8, [x10], #8
	subs	x11, x11, #1
	b.ne	.Ldpu_navy
	dsb	sy

	// 2. Locate DPU apps_smmu context bank for SID 0x1c00.
	movz	x10, #0x1500, lsl #16
	ldr	w11, [x10, #0x20]	// IDR0
	and	w11, w11, #0xff		// NUMSMRG
	cmp	w11, #128
	b.ls	.Ldpu_smr_cap_ok
	mov	w11, #128
.Ldpu_smr_cap_ok:
	ldr	w12, [x10, #0x24]	// IDR1
	ubfx	w12, w12, #28, #3
	add	w12, w12, #1
	mov	w13, #1
	lsl	w12, w13, w12		// NUMPAGENDXB+1 -> pages
	add	x13, x10, #0x800	// SMR[0]
	mov	x14, xzr
	movz	w18, #0x1c00
.Ldpu_smr_scan:
	cmp	x14, x11
	b.hs	.Ldpu_skip
	ldr	w15, [x13, x14, lsl #2]
	tbz	w15, #31, .Ldpu_smr_next
	ubfx	w8, w15, #16, #15	// SMR.MASK
	eor	w9, w15, w18		// smr ^ 0x1c00
	and	w9, w9, #0x7fff
	bic	w9, w9, w8
	cbz	w9, .Ldpu_smr_found
.Ldpu_smr_next:
	add	x14, x14, #1
	b	.Ldpu_smr_scan

.Ldpu_smr_found:
	add	x13, x10, #0xc00	// S2CR[0]
	ldr	w15, [x13, x14, lsl #2]
	ubfx	w8, w15, #16, #2	// S2CR.TYPE
	cbnz	w8, .Ldpu_skip		// require TYPE == 0 (translation CB)
	and	x15, x15, #0xff		// cb_idx
	add	x16, x12, x15		// pages + cb_idx
	lsl	x16, x16, #12
	add	x16, x10, x16		// cb_base

	// Clear CFRE (bit 5), CFIE (bit 6), and CFCFG (bit 7) during transition.
	ldr	w9, [x16, #0x00]
	mov	w8, #0xe0
	bic	w9, w9, w8
	str	w9, [x16, #0x00]
	dsb	sy

	// 2b. Map 0xE3940000 1:1 into Linux's live DPU TTBR0 before writing SRC0_ADDR/CTL0_FLUSH
	//     to eliminate the VSYNC-latch-vs-SCTLR.M=0 translation fault race.
	tbz	w9, #0, .Ldpu_repoint
	ldr	w8, [x16, #0x30]	// TCR
	and	w8, w8, #0x3f		// T0SZ
	cmp	w8, #25
	b.lo	.Ldpu_repoint
	cmp	w8, #32
	b.hi	.Ldpu_repoint
	ldr	w8, [x16, #0x20]	// TTBR0 low
	ldr	w9, [x16, #0x24]	// TTBR0 high (upper 16 bits = ASID)
	and	x9, x9, #0xffff
	orr	x8, x8, x9, lsl #32
	lsr	x8, x8, #12
	lsl	x8, x8, #12		// 4 KiB-aligned L1 table PA
	cbz	x8, .Ldpu_repoint

	add	x12, x8, #24
	dc	civac, x12
	dsb	sy
	ldr	x9, [x8, #24]		// L1[3]: 0xC0000000..0xFFFFFFFF
	cbnz	x9, .Ldpu_pt_l1_present
	movz	x11, #0x0441		// 1 GiB Normal-NC (MAIR idx 0) RW AF block
	movk	x11, #0xc000, lsl #16
	str	x11, [x8, #24]
	dsb	sy
	dc	ivac, x12
	b	.Ldpu_pt_flush

.Ldpu_pt_l1_present:
	and	x11, x9, #3
	cmp	x11, #3			// table descriptor to L2?
	b.ne	.Ldpu_repoint
	ubfx	x11, x9, #12, #36
	lsl	x11, x11, #12		// l2_pa
	mov	x12, #0x11c		// 0xE3800000
	movz	x14, #0x0441		// 2 MiB block attrs
	movk	x14, #0xc000, lsl #16	// base 0xC0000000
.Ldpu_pt_l2_loop:
	cmp	x12, #0x123		// through 0xE47FFFFF inclusive
	b.hi	.Ldpu_pt_flush
	add	x15, x11, x12, lsl #3
	dc	civac, x15
	dsb	sy
	ldr	x13, [x15]
	cbnz	x13, .Ldpu_pt_l2_next
	orr	x13, x14, x12, lsl #21
	str	x13, [x15]
	dsb	sy
	dc	ivac, x15
.Ldpu_pt_l2_next:
	add	x12, x12, #1
	b	.Ldpu_pt_l2_loop

.Ldpu_pt_flush:
	dsb	sy
	str	wzr, [x16, #0x618]	// TLBIALL
	dsb	sy
	str	wzr, [x16, #0x7f0]	// TLBSYNC
	movz	x12, #0x1, lsl #16
.Ldpu_pt_tlbs:
	ldr	w9, [x16, #0x7f4]
	tbz	w9, #0, .Ldpu_pt_tlbdone
	subs	x12, x12, #1
	b.ne	.Ldpu_pt_tlbs
.Ldpu_pt_tlbdone:
	dsb	sy

	// 3. Repoint active SM6650 SSPP(s) (per CTL0_FETCH_PIPE_ACTIVE) to 0xE3940000
	//    with stride 4800 (0x12C0), zeroing SRC1..3/YSTR1, and flush CTL0.
.Ldpu_repoint:
	movz	x17, #0x0ae0, lsl #16
	mov	w18, wzr		// flush_mask
	movz	w14, #0xe394, lsl #16	// fb_addr = 0xE3940000
	movz	w13, #0x12c0		// stride = 4800
	movz	x11, #0x0ae1, lsl #16
	movk	x11, #0x60fc		// CTL0_FETCH_PIPE_ACTIVE
	ldr	w15, [x11]

	// VIG0: +0x05000, FPIPE_ACT bit 16, flush bit 0
	add	x11, x17, #0x5, lsl #12
	cbz	w15, .Ldpu_vig0_fb
	tbz	w15, #16, .Ldpu_chk_dma0
	b	.Ldpu_vig0_set
.Ldpu_vig0_fb:
	ldr	w9, [x11, #0x14]
	cbz	w9, .Ldpu_chk_dma0
.Ldpu_vig0_set:
	str	w14, [x11, #0x14]
	str	wzr, [x11, #0x18]
	str	wzr, [x11, #0x1c]
	str	wzr, [x11, #0x20]
	str	w13, [x11, #0x24]
	str	wzr, [x11, #0x28]
	orr	w18, w18, #0x1
.Ldpu_chk_dma0:
	// DMA0: +0x25000, FPIPE_ACT bit 0, flush bit 11 (0x800)
	add	x11, x17, #0x25, lsl #12
	cbz	w15, .Ldpu_dma0_fb
	tbz	w15, #0, .Ldpu_chk_dma1
	b	.Ldpu_dma0_set
.Ldpu_dma0_fb:
	ldr	w9, [x11, #0x14]
	cbz	w9, .Ldpu_chk_dma1
.Ldpu_dma0_set:
	str	w14, [x11, #0x14]
	str	wzr, [x11, #0x18]
	str	wzr, [x11, #0x1c]
	str	wzr, [x11, #0x20]
	str	w13, [x11, #0x24]
	str	wzr, [x11, #0x28]
	orr	w18, w18, #0x800
.Ldpu_chk_dma1:
	// DMA1: +0x27000, FPIPE_ACT bit 1, flush bit 12 (0x1000)
	add	x11, x17, #0x27, lsl #12
	cbz	w15, .Ldpu_dma1_fb
	tbz	w15, #1, .Ldpu_chk_dma2
	b	.Ldpu_dma1_set
.Ldpu_dma1_fb:
	ldr	w9, [x11, #0x14]
	cbz	w9, .Ldpu_chk_dma2
.Ldpu_dma1_set:
	str	w14, [x11, #0x14]
	str	wzr, [x11, #0x18]
	str	wzr, [x11, #0x1c]
	str	wzr, [x11, #0x20]
	str	w13, [x11, #0x24]
	str	wzr, [x11, #0x28]
	orr	w18, w18, #0x1000
.Ldpu_chk_dma2:
	// DMA2: +0x29000, FPIPE_ACT bit 2, flush bit 24 (0x1000000)
	add	x11, x17, #0x29, lsl #12
	cbz	w15, .Ldpu_dma2_fb
	tbz	w15, #2, .Ldpu_do_flush
	b	.Ldpu_dma2_set
.Ldpu_dma2_fb:
	ldr	w9, [x11, #0x14]
	cbz	w9, .Ldpu_do_flush
.Ldpu_dma2_set:
	str	w14, [x11, #0x14]
	str	wzr, [x11, #0x18]
	str	wzr, [x11, #0x1c]
	str	wzr, [x11, #0x20]
	str	w13, [x11, #0x24]
	str	wzr, [x11, #0x28]
	orr	w18, w18, #0x1000000
.Ldpu_do_flush:
	cbz	w18, .Ldpu_bypass
	dsb	sy
	movz	x11, #0x0ae1, lsl #16
	movk	x11, #0x6018		// CTL0_FLUSH
	str	w18, [x11]
	dsb	sy
	movz	x12, #0x40, lsl #16	// bounded poll for VSYNC latch
.Ldpu_flush_poll:
	ldr	w9, [x11]
	tst	w9, w18
	b.eq	.Ldpu_drain_wait
	subs	x12, x12, #1
	b.ne	.Ldpu_flush_poll
	b	.Ldpu_skip		// timeout: keep SCTLR.M=1 rather than faulting on old IOVA

	// Wait ~31.25 ms (cntfrq_el0 >> 5, >1.8 frames @ 60 Hz) so all old-IOVA DMA drains.
.Ldpu_drain_wait:
	mrs	x11, cntfrq_el0
	lsr	x11, x11, #5
	mrs	x12, cntpct_el0
	add	x11, x12, x11
.Ldpu_drain_loop:
	mrs	x12, cntpct_el0
	cmp	x12, x11
	b.lo	.Ldpu_drain_loop

	// 4. Disable DPU context bank translation (preserving Qualcomm bypass SCTLR bits
	//    and Gunyah CBAR/CBA2R), clear FSR/stall, and flush CB TLB.
.Ldpu_bypass:
	tbnz	x24, #5, .Ldpu_skip
	ldr	w9, [x16, #0x00]
	mov	w8, #0xe1		// clear M | CFRE | CFIE | CFCFG
	bic	w9, w9, w8
	str	w9, [x16, #0x00]
	dsb	sy
	ldr	w9, [x16, #0x58]	// FSR
	cbz	w9, .Ldpu_tlbi
	str	w9, [x16, #0x58]	// W1C FSR
	tbz	w9, #30, .Ldpu_tlbi	// SS (stalled)
	mov	w8, #1
	str	w8, [x16, #0x08]	// RESUME = terminate
.Ldpu_tlbi:
	str	wzr, [x16, #0x618]	// TLBIALL
	dsb	sy
	str	wzr, [x16, #0x7f0]	// TLBSYNC
	movz	x12, #0x1, lsl #16	// bounded poll TLBSTATUS.SACTIVE
.Ldpu_tlbs_poll:
	ldr	w9, [x16, #0x7f4]
	tbz	w9, #0, .Ldpu_tlb_done
	subs	x12, x12, #1
	b.ne	.Ldpu_tlbs_poll
.Ldpu_tlb_done:
	dsb	sy
	isb

.Ldpu_skip:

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

	and	x8, x24, #0xf
	cmp	x8, #3
	b.eq	.Lhalt

	// Standard ARM64 boot protocol entry: x0 = dtb_phys, x1..x3 = 0.
	mov	x0, x21
	mov	x1, xzr
	mov	x2, xzr
	mov	x3, xzr
	br	x20

.Lhalt:
	yield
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
