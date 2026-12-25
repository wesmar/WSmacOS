; WSmacOS © 2026 Marek Wesołowski - wesmar
; The way from the 64-bit firmware into Apple's kernel, which wants a 32-bit processor without paging,
; segments that cover all of the 4 GB, no interrupts, and the address of its arguments in EAX.

PUBLIC EnterKernel, kCrossing, kCrossingEnd

.code

; EnterKernel(entry, arguments, page tables, page): the page is a copy of kCrossing below 1 GB
EnterKernel PROC
    cli
    mov     esi, ecx
    mov     edi, edx
    mov     cr3, r8                 ; maps all of this 1:1 and lets code run there
    jmp     r9
EnterKernel ENDP

ALIGN 16
kCrossing LABEL BYTE                ; runs where it was copied to, so only relative addresses
    lea     rsp, [r9 + 0FF0h]
    lea     rax, segments[0]
    lea     rcx, table
    mov     [rcx + 2], rax
    lgdt    FWORD PTR [rcx]
    push    8                       ; the 32-bit code segment
    lea     rax, narrow
    push    rax
    DB      48h, 0CBh               ; far return, 64-bit operands
narrow:                             ; 32-bit from here on: only instructions that are the same in both worlds
    mov     ax, 10h
    mov     ds, ax
    mov     es, ax
    mov     fs, ax
    mov     gs, ax
    mov     ss, ax
    DB      0Fh, 20h, 0C0h          ; mov eax, cr0
    and     eax, 7FFFFFFFh          ; no paging: this ends the 64-bit mode
    DB      0Fh, 22h, 0C0h          ; mov cr0, eax
    mov     ecx, 0C0000080h
    rdmsr
    and     eax, 0FFFFFEFFh         ; and does not let it come back on its own
    wrmsr
    mov     eax, edi
    DB      0FFh, 0E6h              ; jmp esi

ALIGN 8
segments DQ 0, 00CF9A000000FFFFh, 00CF92000000FFFFh
table   DW 23
        DQ 0
kCrossingEnd LABEL BYTE

END
