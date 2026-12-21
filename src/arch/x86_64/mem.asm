; memcpy, memmove, memset ядра.
; Большие куски отдаём rep movsb/stosb: на процессорах с ERMS они идут
; кэш-линиями. Мелочь до 64 байт гоним руками, у rep дорогой старт.
; Флаг DF всегда 0: входы в ядро делают cld, и мы его тут не трогаем.
[BITS 64]
section .text
global memcpy:function
global memmove:function
global memset:function

%define SMALL_LIMIT 64

; void *memmove(void *dst, const void *src, size_t n)
memmove:
    mov rax, rdi
    sub rax, rsi
    cmp rax, rdx            ; беззнаково: dst внутри [src, src+n)
    jb .backward
    jmp memcpy
.backward:
    mov rax, rdi
.back_words:
    cmp rdx, 8
    jb .back_bytes
    mov rcx, [rsi + rdx - 8]
    mov [rdi + rdx - 8], rcx
    sub rdx, 8
    jmp .back_words
.back_bytes:
    test rdx, rdx
    jz .done
    mov cl, [rsi + rdx - 1]
    mov [rdi + rdx - 1], cl
    dec rdx
    jmp .back_bytes
.done:
    ret

; void *memcpy(void *dst, const void *src, size_t n)
memcpy:
    mov rax, rdi
    cmp rdx, SMALL_LIMIT
    jb .words
    mov rcx, rdx
    rep movsb
    ret
.words:
    cmp rdx, 8
    jb .bytes
    mov rcx, [rsi]
    mov [rdi], rcx
    add rsi, 8
    add rdi, 8
    sub rdx, 8
    jmp .words
.bytes:
    test rdx, rdx
    jz .done
    mov cl, [rsi]
    mov [rdi], cl
    inc rsi
    inc rdi
    dec rdx
    jmp .bytes
.done:
    ret

; void *memset(void *dst, int c, size_t n)
memset:
    mov r8, rdi
    movzx eax, sil
    cmp rdx, SMALL_LIMIT
    jb .bytes
    mov rcx, rdx
    rep stosb
    mov rax, r8
    ret
.bytes:
    test rdx, rdx
    jz .done
    mov [rdi], al
    inc rdi
    dec rdx
    jmp .bytes
.done:
    mov rax, r8
    ret
