MBALIGN  equ 1<<0
MEMINFO  equ 1<<1
FLAGS    equ MBALIGN | MEMINFO
MAGIC    equ 0x1BADB002
CHECKSUM equ -(MAGIC + FLAGS)

%macro BEEP 0
    mov al, 0xB6
    out 0x43, al
    mov al, 0xA9            ; divisor 1193 = ~1 kHz
    out 0x42, al
    mov al, 0x04
    out 0x42, al
    in  al, 0x61
    or  al, 3
    out 0x61, al
    mov ecx, 0x18000000     ; beep length, tune to taste
%%on:
    dec ecx
    jnz %%on
    in  al, 0x61
    and al, 0xFC
    out 0x61, al
    mov ecx, 0x18000000     ; silence between beeps
%%off:
    dec ecx
    jnz %%off
%endmacro

; CHK n, 0xRRGGBB: paint a 16x16 block on the framebuffer (block n, left to right along
; the top edge). Visible even when the machine resets a moment later, and works
; with no stack. Does nothing in text mode. Clobbers eax, ecx, edx, esi, edi.
; The VBE mode info is still at 0x9000 (pitch at +0x10, framebuffer address at +0x28).
%macro CHK 2
    cmp byte [0x8FF0], 1
    jne %%skip
    mov edi, [0x9028]
    test edi, edi
    jz %%skip
    movzx edx, word [0x9010]
    add edi, (%1) * 80
    mov ecx, 16
%%row:
    mov esi, 16
    mov eax, %2
%%px:
    mov [edi + esi*4 - 4], eax
    dec esi
    jnz %%px
    add edi, edx
    dec ecx
    jnz %%row
%%skip:
%endmacro

section .multiboot
align 4
    dd MAGIC
    dd FLAGS
    dd CHECKSUM

section .bss
align 16
stack_bottom:
    resb 65536              ; 64 KB: TLS handshakes need far more than 16 KB
stack_top:

section .text
global _start
extern kernel_main
extern __bss_start
extern __bss_end

_start:
	cli
    CHK 0, 0xFFFFFF          ; 1: kernel entry reached (white)
    mov edi, __bss_start
    mov ecx, __bss_end
    sub ecx, edi
    xor eax, eax
    cld
    rep stosb
	
    ; Write START directly to VGA text memory
    mov word [0xB8000], 0x0F53
    mov word [0xB8002], 0x0F54
    mov word [0xB8004], 0x0F41
    mov word [0xB8006], 0x0F52
    mov word [0xB8008], 0x0F54

    CHK 1, 0x00FF00          ; 2: .bss cleared (green)

    mov esp, stack_top
    xor ebp, ebp
	
	    ; Initialize x87 FPU
    mov eax, cr0
    and eax, 0xFFFFFFF3     ; clear EM and TS
    or  eax, 0x00000022     ; set MP and NE
    mov cr0, eax

    fninit                 ; reset x87 FPU state

    CHK 2, 0x0000FF          ; 3: FPU set up (blue)

    ; Sharkloader provides no Multiboot information
    push dword 0
    push dword 0
    CHK 3, 0xFFFF00          ; 4: about to call kernel_main (yellow)
    call kernel_main

.hang:
    cli
    hlt
    jmp .hang