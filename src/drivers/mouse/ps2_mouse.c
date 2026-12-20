#include <arch/x86_64/include/portio.h>
#include <arch/arch.h>
#include <drivers/mouse/vbox_mouse.h>
#include <drivers/mouse/ps2_mouse.h>
#include <drivers/mouse/usb_mouse.h>
#include <drivers/serial/serial.h>
#include <kernel/diagnostics/klog.h>
#include <stdint.h>

#define PS2_DATA 0x60
#define PS2_STATUS 0x64
#define PS2_CMD 0x64
#define PS2_STATUS_OUTPUT_FULL 0x01
#define PS2_STATUS_AUX_DATA 0x20

static bool ps2_wait_input(void)
{
    for (int i = 0; i < 100000; i++)
    {
        if (!(inb(PS2_STATUS) & 2))
            return true;
        arch_cpu_relax();
    }
    return false;
}
static bool ps2_wait_output(void)
{
    for (int i = 0; i < 100000; i++)
    {
        if (inb(PS2_STATUS) & 1)
            return true;
        arch_cpu_relax();
    }
    return false;
}

static bool ps2_write_cmd(uint8_t cmd)
{
    if (!ps2_wait_input())
        return false;
    outb(PS2_CMD, cmd);
    return true;
}
static bool ps2_write_data(uint8_t data)
{
    if (!ps2_wait_input())
        return false;
    outb(PS2_DATA, data);
    return true;
}
static bool ps2_read_data_timeout(uint8_t *out)
{
    if (!ps2_wait_output())
        return false;
    *out = inb(PS2_DATA);
    return true;
}
static uint8_t ps2_read_data(void)
{
    uint8_t v = 0;
    (void)ps2_read_data_timeout(&v);
    return v;
}
static bool mouse_write(uint8_t data)
{
    if (!ps2_write_cmd(0xD4))
        return false;
    if (!ps2_write_data(data))
        return false;
    return true;
}
static uint8_t mouse_read_ack(void)
{
    uint8_t c = 0xFF;
    for (int tries = 0; tries < 10; tries++)
    {
        if (ps2_read_data_timeout(&c))
            break;
        for (volatile int d = 0; d < 10000; d++)
            arch_cpu_relax();
    }
    return c;
}

static struct mouse_state state = {.x = 400, .y = 300, .buttons = 0};
static int32_t bound_w = 1280, bound_h = 800;
static bool absolute_mode;
static uint8_t packet[4];
static int pkt_idx = 0;
static int pkt_size = 3;
static int32_t accel_x = 0, accel_y = 0;
static bool has_mouse = false;
static bool packet_seen = false;
static volatile struct mouse_debug_state debug_state;

static bool debug_overlay_enabled;

void mouse_set_bounds(int32_t w, int32_t h)
{
    bound_w = w;
    bound_h = h;
    if (state.x >= w)
        state.x = w - 1;
    if (state.y >= h)
        state.y = h - 1;
}

void mouse_add_wheel(int32_t delta)
{
    uint64_t flags;
    flags = arch_irq_save();
    state.wheel += delta;
    if (flags & (1ULL << 9))
        arch_irq_enable();
}

struct mouse_state mouse_get_state(void)
{
    uint64_t flags;
    flags = arch_irq_save();
    struct mouse_state snapshot = state;
    if (flags & (1ULL << 9))
        arch_irq_enable();
    return snapshot;
}
struct mouse_debug_state mouse_get_debug_state(void)
{
    return *(const struct mouse_debug_state *)&debug_state;
}

void mouse_set_debug_overlay(bool enabled) { debug_overlay_enabled = enabled; }
bool mouse_get_debug_overlay(void) { return debug_overlay_enabled; }

static bool process_mouse_byte(uint8_t data)
{
    debug_state.last_byte = data;

    if (pkt_idx == 0 && (data & 0x08) == 0)
    {
        return false;
    }
    packet[pkt_idx++] = data;
    if (pkt_idx == pkt_size)
    {
        uint8_t b0 = packet[0];
        int8_t dx = (int8_t)packet[1];
        int8_t dy = (int8_t)packet[2];
        if (b0 & 0x40)
            dx = 0;
        if (b0 & 0x80)
            dy = 0;
        int32_t scroll = 0;
        if (pkt_size == 4)
        {
            int32_t z = packet[3] & 0x0F;
            if (z & 0x08)
                z -= 16;
            scroll = z;
        }
        mouse_handle_relative(b0 & 0x07, dx, (int8_t)-dy);
        if (scroll)
            mouse_add_wheel(-scroll);
        debug_state.packet_count++;

        if (!packet_seen)
        {
            packet_seen = true;
            klog(KLOG_INFO, "psmouse: packets active, mouse moving");
        }

        pkt_idx = 0;
        return true;
    }
    return false;
}

static int32_t accelerate_axis(int32_t delta, int32_t magnitude, int32_t *remainder)
{
    int32_t gain = 256;
    if (magnitude > 3)
    {
        gain += (magnitude - 3) * 48;
        if (gain > 768)
            gain = 768;
    }
    int32_t scaled = delta * gain + *remainder;
    int32_t whole = scaled / 256;
    *remainder = scaled - whole * 256;
    return whole;
}

void mouse_set_absolute_mode(bool enabled)
{
    uint64_t flags;
    flags = arch_irq_save();
    absolute_mode = enabled;
    accel_x = 0;
    accel_y = 0;
    if (flags & (1ULL << 9))
        arch_irq_enable();
}

void mouse_handle_absolute(int32_t x16, int32_t y16)
{
    if (x16 < 0)
        x16 = 0;
    if (y16 < 0)
        y16 = 0;
    if (x16 > 0xFFFF)
        x16 = 0xFFFF;
    if (y16 > 0xFFFF)
        y16 = 0xFFFF;
    uint64_t flags;
    flags = arch_irq_save();
    int32_t nx = (int32_t)(((int64_t)x16 * bound_w) / 0x10000);
    int32_t ny = (int32_t)(((int64_t)y16 * bound_h) / 0x10000);
    if (nx >= bound_w)
        nx = bound_w - 1;
    if (ny >= bound_h)
        ny = bound_h - 1;
    if (nx != state.x || ny != state.y)
    {
        state.dx = nx - state.x;
        state.dy = ny - state.y;
        state.x = nx;
        state.y = ny;
        state.has_data = true;
    }
    if (flags & (1ULL << 9))
        arch_irq_enable();
}

void mouse_handle_relative(uint8_t buttons, int8_t dx, int8_t dy)
{
    uint64_t flags;
    flags = arch_irq_save();
    if (absolute_mode)
    {
        dx = 0;
        dy = 0;
    }
    int32_t adx = dx < 0 ? -(int32_t)dx : (int32_t)dx;
    int32_t ady = dy < 0 ? -(int32_t)dy : (int32_t)dy;
    int32_t magnitude = adx > ady ? adx : ady;
    int32_t mx = accelerate_axis(dx, magnitude, &accel_x);
    int32_t my = accelerate_axis(dy, magnitude, &accel_y);
    state.dx = mx;
    state.dy = my;
    state.x += mx;
    state.y += my;
    if (state.x < 0)
        state.x = 0;
    if (state.y < 0)
        state.y = 0;
    if (state.x >= bound_w)
        state.x = bound_w - 1;
    if (state.y >= bound_h)
        state.y = bound_h - 1;
    state.buttons = buttons & 0x07;
    state.has_data = true;
    if (flags & (1ULL << 9))
        arch_irq_enable();
}

void ps2_mouse_handler(void)
{
    uint8_t status = inb(PS2_STATUS);
    debug_state.controller_status = status;
    debug_state.irq_count++;
    if ((status & (PS2_STATUS_OUTPUT_FULL | PS2_STATUS_AUX_DATA)) == (PS2_STATUS_OUTPUT_FULL | PS2_STATUS_AUX_DATA))
    {
        (void)process_mouse_byte(inb(PS2_DATA));
    }
}

void ps2_mouse_poll(void)
{
    uint64_t flags;
    flags = arch_irq_save();
    debug_state.interrupts_enabled = (flags & (1ULL << 9)) != 0;
    uint8_t status = inb(PS2_STATUS);
    debug_state.controller_status = status;
    if ((status & (PS2_STATUS_OUTPUT_FULL | PS2_STATUS_AUX_DATA)) == (PS2_STATUS_OUTPUT_FULL | PS2_STATUS_AUX_DATA))
    {
        debug_state.poll_count++;
        (void)process_mouse_byte(inb(PS2_DATA));
    }
    if (flags & (1ULL << 9))
        arch_irq_enable();
    vbox_mouse_poll();
}

void ps2_mouse_init(void)
{
    klog(KLOG_INFO, "psmouse: initializing PS/2 mouse (Linux psmouse style)");

    uint8_t probe_status = inb(PS2_STATUS);
    if (probe_status == 0xFF)
    {
        klog(KLOG_WARN, "psmouse: no 8042 controller (status 0xFF) – PS/2 disabled, using USB mouse only");
        debug_state.initialized = true;
        debug_state.enabled = false;
        goto ps2_init_done;
    }

    if (!ps2_write_cmd(0xA8))
    {
        klog(KLOG_WARN, "psmouse: 8042 not responding to 0xA8");
        goto ps2_init_no_mouse;
    }
    io_wait();
    if (!ps2_write_cmd(0x20))
    {
        klog(KLOG_WARN, "psmouse: 8042 not responding to read cmd byte");
        goto ps2_init_no_mouse;
    }
    uint8_t status;
    if (!ps2_read_data_timeout(&status))
    {
        klog(KLOG_WARN, "psmouse: 8042 no command byte reply – PS/2 disabled");
        goto ps2_init_no_mouse;
    }
    klogf(KLOG_DEBUG, "psmouse: command byte=0x%x", status);
    status |= 0x02;
    status &= ~0x20;
    if (!ps2_write_cmd(0x60) || !ps2_write_data(status))
    {
        klog(KLOG_WARN, "psmouse: 8042 failed to write command byte");
        goto ps2_init_no_mouse;
    }
    io_wait();

    if (!mouse_write(0xFF))
    {
        klog(KLOG_WARN, "psmouse: mouse_write 0xFF failed – no PS/2 mouse");
        goto ps2_init_no_mouse;
    }
    uint8_t ack = mouse_read_ack();
    debug_state.reset_ack = ack;
    if (ack == 0xFA)
    {
        uint8_t bat = 0xFF, id = 0xFF;
        bool has_bat = ps2_read_data_timeout(&bat);
        bool has_id = ps2_read_data_timeout(&id);
        (void)has_bat;
        (void)has_id;
        klog(KLOG_OK, "psmouse: reset OK (BAT 0xAA)");
    }
    else
    {
        klogf(KLOG_WARN, "psmouse: reset ack=0x%x (no mouse or not PS/2)", ack);
    }
    if (mouse_write(0xF6))
        (void)mouse_read_ack();
    {
        static const uint8_t magic[3] = {200, 100, 80};
        bool magic_ok = true;
        for (int i = 0; i < 3 && magic_ok; i++)
        {
            magic_ok = mouse_write(0xF3) && mouse_read_ack() == 0xFA && mouse_write(magic[i]) && mouse_read_ack() == 0xFA;
        }
        if (magic_ok && mouse_write(0xF2) && mouse_read_ack() == 0xFA)
        {
            uint8_t id = 0xFF;
            if (ps2_read_data_timeout(&id) && id == 3)
            {
                pkt_size = 4;
                klog(KLOG_OK, "psmouse: IntelliMouse wheel detected");
            }
        }
        if (mouse_write(0xF3) && mouse_read_ack() == 0xFA && mouse_write(100))
            (void)mouse_read_ack();
    }
    bool en_ok = false;
    if (mouse_write(0xF4))
    {
        uint8_t ack2 = mouse_read_ack();
        debug_state.enable_ack = ack2;
        if (ack2 == 0xFA)
        {
            has_mouse = true;
            debug_state.enabled = true;
            en_ok = true;
            klog(KLOG_OK, "psmouse: enabled, IRQ12 active");
        }
        else
        {
            klogf(KLOG_WARN, "psmouse: enable failed ack=0x%x – PS/2 mouse not present", ack2);
        }
    }
    else
    {
        klog(KLOG_WARN, "psmouse: mouse_write 0xF4 failed");
    }
    if (!en_ok)
    {
    ps2_init_no_mouse:
        debug_state.enabled = false;
        has_mouse = false;
        klog(KLOG_INFO, "psmouse: PS/2 mouse not detected – USB mouse will be used if present");
    }
    if (has_mouse || debug_state.enabled)
    {
        uint8_t m1 = inb(0x21);
        uint8_t m2 = inb(0xA1);
        m1 &= ~(1 << 2);
        m2 &= ~(1 << 4);
        outb(0x21, m1);
        outb(0xA1, m2);
        klog(KLOG_DEBUG, "psmouse: PIC unmasked IRQ2+IRQ12");
    }
    else
    {
        klog(KLOG_DEBUG, "psmouse: PIC IRQ12 left masked (no PS/2 mouse)");
    }

ps2_init_done:

    state.x = bound_w / 2;
    state.y = bound_h / 2;
    debug_state.initialized = true;
    pkt_idx = 0;
}
