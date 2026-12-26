// WSmacOS © 2026 Marek Wesołowski - wesmar
// SHA-256 with the SHA instructions of the processor.
//
// void HyperVSha256Blocks(uint32_t state[8], size_t blocks, const void *data)
//
// The registers of the vector unit belong to the program that the kernel interrupted, so all that are used here come
// back as they were. Instructions without VEX leave the upper halves of YMM and ZMM alone.

.intel_syntax noprefix

#define abef xmm1
#define cdgh xmm2
#define spare xmm7
#define abefBefore xmm8
#define cdghBefore xmm9

// Four rounds. The words of the message and their constants are in xmm0.
.macro ROUNDS place
	paddd		xmm0, [rax + 16 * \place]
	sha256rnds2	cdgh, abef
	pshufd		xmm0, xmm0, 0x0E
	sha256rnds2	abef, cdgh
.endm

// The next four words of the message as they are.
.macro READ place, now
	movdqu		\now, [rdx + 16 * \place]
	pshufb		\now, [rcx]
	movdqa		xmm0, \now
	ROUNDS		\place
.endm

// The next four words of the message out of the 16 before them, oldest first.
.macro MIX place, now, second, third, last
	sha256msg1	\now, \second
	movdqa		spare, \last
	palignr		spare, \third, 4
	paddd		\now, spare
	sha256msg2	\now, \last
	movdqa		xmm0, \now
	ROUNDS		\place
.endm

.text
.globl _HyperVSha256Blocks
#ifdef __APPLE__
.private_extern _HyperVSha256Blocks
#endif
.p2align 5
_HyperVSha256Blocks:
	test		rsi, rsi
	jz		2f
	push		rbp
	mov		rbp, rsp
	sub		rsp, 160
	and		rsp, -16
	movaps		[rsp], xmm0
	movaps		[rsp + 16], xmm1
	movaps		[rsp + 32], xmm2
	movaps		[rsp + 48], xmm3
	movaps		[rsp + 64], xmm4
	movaps		[rsp + 80], xmm5
	movaps		[rsp + 96], xmm6
	movaps		[rsp + 112], xmm7
	movaps		[rsp + 128], xmm8
	movaps		[rsp + 144], xmm9
	lea		rax, [rip + LConstants]
	lea		rcx, [rip + LBigEndian]

	// The instructions want the state as ABEF and CDGH.
	movdqu		spare, [rdi]
	movdqu		cdgh, [rdi + 16]
	pshufd		spare, spare, 0xB1
	pshufd		cdgh, cdgh, 0x1B
	movdqa		abef, spare
	palignr		abef, cdgh, 8
	pblendw		cdgh, spare, 0xF0

	.p2align 5
1:	movdqa		abefBefore, abef
	movdqa		cdghBefore, cdgh
	READ		0, xmm3
	READ		1, xmm4
	READ		2, xmm5
	READ		3, xmm6
	MIX		4, xmm3, xmm4, xmm5, xmm6
	MIX		5, xmm4, xmm5, xmm6, xmm3
	MIX		6, xmm5, xmm6, xmm3, xmm4
	MIX		7, xmm6, xmm3, xmm4, xmm5
	MIX		8, xmm3, xmm4, xmm5, xmm6
	MIX		9, xmm4, xmm5, xmm6, xmm3
	MIX		10, xmm5, xmm6, xmm3, xmm4
	MIX		11, xmm6, xmm3, xmm4, xmm5
	MIX		12, xmm3, xmm4, xmm5, xmm6
	MIX		13, xmm4, xmm5, xmm6, xmm3
	MIX		14, xmm5, xmm6, xmm3, xmm4
	MIX		15, xmm6, xmm3, xmm4, xmm5
	paddd		abef, abefBefore
	paddd		cdgh, cdghBefore
	add		rdx, 64
	dec		rsi
	jnz		1b

	pshufd		spare, abef, 0x1B
	pshufd		cdgh, cdgh, 0xB1
	movdqa		abef, spare
	pblendw		abef, cdgh, 0xF0
	palignr		cdgh, spare, 8
	movdqu		[rdi], abef
	movdqu		[rdi + 16], cdgh

	movaps		xmm0, [rsp]
	movaps		xmm1, [rsp + 16]
	movaps		xmm2, [rsp + 32]
	movaps		xmm3, [rsp + 48]
	movaps		xmm4, [rsp + 64]
	movaps		xmm5, [rsp + 80]
	movaps		xmm6, [rsp + 96]
	movaps		xmm7, [rsp + 112]
	movaps		xmm8, [rsp + 128]
	movaps		xmm9, [rsp + 144]
	mov		rsp, rbp
	pop		rbp
2:	ret

.p2align 6
LConstants:
	.long 0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5
	.long 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174
	.long 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da
	.long 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967
	.long 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85
	.long 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070
	.long 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3
	.long 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
LBigEndian:
	.byte 3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12
