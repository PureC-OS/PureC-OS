#include "include/aarch64.h"

/* Текстовая консоль на фреймбуфере Limine: шрифт 8x16 тот же, что у vtcon
 * на x86 (src/drivers/display/vt_font.c). Всё, что идёт в kputc, дублируется
 * сюда, так что в окне QEMU видно то же, что в serial. */

extern const uint8_t vt_font_8x16[256][16];

#define FONT_W 8
#define FONT_H 16
#define FG 0x00e0e0e0u
#define BG 0x00101828u

static uint8_t *fb;
static uint64_t fb_width, fb_height, fb_pitch;
static uint32_t cols, rows, cx, cy;

static void put_pixel_row(uint32_t px, uint32_t py, uint8_t bits)
{
    uint32_t *line = (uint32_t *)(fb + (uint64_t)py * fb_pitch) + px;
    for (int b = 0; b < FONT_W; b++)
        line[b] = (bits & (0x80 >> b)) ? FG : BG;
}

static void draw_cell(uint32_t col, uint32_t row, uint8_t ch)
{
    for (int y = 0; y < FONT_H; y++)
        put_pixel_row(col * FONT_W, row * FONT_H + (uint32_t)y, vt_font_8x16[ch][y]);
}

static void clear_rows(uint32_t from_row, uint32_t to_row)
{
    for (uint64_t y = (uint64_t)from_row * FONT_H; y < (uint64_t)to_row * FONT_H && y < fb_height; y++) {
        uint32_t *line = (uint32_t *)(fb + y * fb_pitch);
        for (uint64_t x = 0; x < fb_width; x++)
            line[x] = BG;
    }
}

static void scroll(void)
{
    uint64_t line_bytes = fb_pitch * FONT_H;
    uint64_t *dst = (uint64_t *)fb;
    uint64_t *src = (uint64_t *)(fb + line_bytes);
    uint64_t words = (line_bytes * (rows - 1)) / 8;
    for (uint64_t i = 0; i < words; i++)
        dst[i] = src[i];
    clear_rows(rows - 1, rows);
}

void fbcon_init(void *address, uint64_t width, uint64_t height, uint64_t pitch, uint16_t bpp)
{
    if (!address || bpp != 32 || width < FONT_W || height < FONT_H)
        return;
    fb = address;
    fb_width = width;
    fb_height = height;
    fb_pitch = pitch;
    cols = (uint32_t)(width / FONT_W);
    rows = (uint32_t)(height / FONT_H);
    cx = cy = 0;
    clear_rows(0, rows);
}

void fbcon_putc(char c)
{
    if (!fb)
        return;
    if (c == '\r') {
        cx = 0;
        return;
    }
    if (c == '\n') {
        cx = 0;
        cy++;
    } else {
        draw_cell(cx, cy, (uint8_t)c);
        if (++cx >= cols) {
            cx = 0;
            cy++;
        }
    }
    if (cy >= rows) {
        scroll();
        cy = rows - 1;
    }
}
