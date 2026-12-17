#include <stdarg.h>
#include "include/aarch64.h"

/* PL011: DR — данные, FR — флаги, бит 5 TXFF = FIFO передачи забит. UEFI его
 * уже настроил, так что просто пишем байты и не выёбываемся с baud rate. */
#define PL011_DR 0x00
#define PL011_FR 0x18
#define PL011_FR_TXFF (1u << 5)

static uintptr_t uart_base;

void console_init(uintptr_t uart_virt)
{
    uart_base = uart_virt;
}

static void uart_putc(char c)
{
    if (!uart_base)
        return;
    if (c == '\n')
        uart_putc('\r');
    while (mmio_read32(uart_base + PL011_FR) & PL011_FR_TXFF)
        ;
    mmio_write32(uart_base + PL011_DR, (uint8_t)c);
}

void kputc(char c)
{
    uart_putc(c);
    fbcon_putc(c);
}

void kputs(const char *s)
{
    while (*s)
        kputc(*s++);
}

static void put_unsigned(uint64_t v, unsigned base, int width, char pad)
{
    char buf[32];
    int n = 0;
    do {
        unsigned d = (unsigned)(v % base);
        buf[n++] = (char)(d < 10 ? '0' + d : 'a' + d - 10);
        v /= base;
    } while (v);
    while (n < width) {
        kputc(pad);
        width--;
    }
    while (n)
        kputc(buf[--n]);
}

/* Мини-printf: %s %c %d %u %x %lx %llx %p, ширина с нулями (%016lx). */
void kprintf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    for (; *fmt; fmt++) {
        if (*fmt != '%') {
            kputc(*fmt);
            continue;
        }
        fmt++;
        char pad = ' ';
        int width = 0;
        if (*fmt == '0') {
            pad = '0';
            fmt++;
        }
        while (*fmt >= '0' && *fmt <= '9')
            width = width * 10 + (*fmt++ - '0');
        int longs = 0;
        while (*fmt == 'l') {
            longs++;
            fmt++;
        }
        switch (*fmt) {
        case 's': {
            const char *s = va_arg(ap, const char *);
            kputs(s ? s : "(null)");
            break;
        }
        case 'c':
            kputc((char)va_arg(ap, int));
            break;
        case 'd': {
            int64_t v = longs ? va_arg(ap, int64_t) : va_arg(ap, int);
            if (v < 0) {
                kputc('-');
                v = -v;
            }
            put_unsigned((uint64_t)v, 10, width, pad);
            break;
        }
        case 'u':
            put_unsigned(longs ? va_arg(ap, uint64_t) : va_arg(ap, unsigned), 10, width, pad);
            break;
        case 'x':
            put_unsigned(longs ? va_arg(ap, uint64_t) : va_arg(ap, unsigned), 16, width, pad);
            break;
        case 'p':
            kputs("0x");
            put_unsigned((uint64_t)(uintptr_t)va_arg(ap, void *), 16, 16, '0');
            break;
        case '%':
            kputc('%');
            break;
        default:
            kputc('%');
            kputc(*fmt);
            break;
        }
    }
    va_end(ap);
}
