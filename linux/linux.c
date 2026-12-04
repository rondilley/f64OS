/*
 * linux.c - Bare-Metal RISC-V (RV32IMA) Linux Emulator for f64OS.
 *
 * Powered by Charles Lohr's mini-rv32ima.h (MIT/BSD/CC0).
 * Boots a real RISC-V Linux 6.x kernel + BusyBox initramfs directly inside
 * f64OS with:
 *   - 64 MiB guest RAM at 0x2000000..0x6000000 (mapped to guest 0x80000000)
 *   - 16550 UART console (0x10000000) on 80x25 VGA with VT100/ANSI support
 *     (preserving f64OS's Row 0 status bar)
 *   - Arrow-key VT100 translation (Up/Down history, Left/Right editing)
 *   - CLINT timer (0x11004000 / 0x1100bff8) paced by f64OS PIT ticks
 *   - SYSCON poweroff (0x11100000 = 0x5555) & Home key to return cleanly to Forth
 */
#include <stdint.h>
#include <stddef.h>

extern char __bss_start[], __bss_end[];

/* ---- f64OS Boot Block & Kernel Services -------------------------------- */

struct f64_ksvc {
    uint64_t          version;
    volatile uint64_t *ticks;      /* PIT 18.2065 Hz ticks since boot */
    volatile uint8_t  *scan_ring;
    volatile uint8_t  *scan_wpos;
    volatile uint8_t  *kbd_wpos;
    volatile uint8_t  *kbd_rpos;   /* ring_buffer follows immediately at +1 */
    volatile uint8_t  *mouse_ring;
    volatile uint8_t  *mouse_wpos;
};

struct linux_boot {
    uint64_t         version;      /* 1 */
    struct f64_ksvc *ksvc;
    uint8_t         *ram;          /* 64 MiB guest RAM (image already loaded at offset 0) */
    uint64_t         ram_size;     /* 64 MiB */
    uint64_t         img_size;     /* kernel Image size in bytes */
    uint8_t         *image_limit;  /* linux.bin + BSS must end below this */
};

static struct f64_ksvc *g_ksvc;
static uint32_t g_ram_amt = 64 * 1024 * 1024;
static int g_exit_requested = 0;

/* ---- Minimal Freestanding Memory Primitives ---------------------------- */

void *memcpy(void *dst, const void *src, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (n--)
        *d++ = *s++;
    return dst;
}

void *memset(void *dst, int c, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    uint8_t v = (uint8_t)c;
    while (n--)
        *d++ = v;
    return dst;
}

/* ---- Low-Level Hardware I/O & VT100/ANSI 80x25 VGA Console ------------- */

#define VRAM_ADDR  ((volatile uint16_t *)0xB8000)
#define VGA_W      80
#define VGA_H      25
#define TERM_TOP   1               /* Row 0 is reserved for f64OS status bar */
#define TERM_ROWS  (VGA_H - TERM_TOP)

static int g_vx = 0;
static int g_vy = TERM_TOP;
static uint8_t g_fg = 7;           /* Light grey */
static uint8_t g_bg = 0;           /* Black */
static uint8_t g_bold = 0;

/* ANSI CSI parser state */
static int g_esc_state = 0;        /* 0=normal, 1=saw ESC, 2=in CSI */
static int g_csi_params[8];
static int g_csi_nparams = 0;
static int g_csi_cur = 0;
static int g_csi_has_digit = 0;

static const uint8_t ansi_to_vga[8] = { 0, 4, 2, 6, 1, 5, 3, 7 };

static inline void outb(uint16_t port, uint8_t v)
{
    __asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(port));
}

static inline void cpu_hlt(void)
{
    __asm__ volatile("hlt");
}

static uint8_t cur_attr(void)
{
    uint8_t fg = g_fg | (g_bold ? 8 : 0);
    return (uint8_t)((g_bg << 4) | (fg & 0x0F));
}

static void vga_update_cursor(void)
{
    uint16_t pos = (uint16_t)(g_vy * VGA_W + g_vx);
    outb(0x3D4, 0x0F);
    outb(0x3D5, (uint8_t)(pos & 0xFF));
    outb(0x3D4, 0x0E);
    outb(0x3D5, (uint8_t)((pos >> 8) & 0xFF));
}

static void vga_clear_all(void)
{
    volatile uint16_t *vram = VRAM_ADDR;
    uint16_t blank = ((uint16_t)cur_attr() << 8) | ' ';
    for (int i = TERM_TOP * VGA_W; i < VGA_W * VGA_H; i++)
        vram[i] = blank;
    g_vx = 0;
    g_vy = TERM_TOP;
    vga_update_cursor();
}

static void vga_scroll(void)
{
    volatile uint16_t *vram = VRAM_ADDR;
    for (int i = TERM_TOP * VGA_W; i < VGA_W * (VGA_H - 1); i++)
        vram[i] = vram[i + VGA_W];
    uint16_t blank = ((uint16_t)cur_attr() << 8) | ' ';
    for (int i = VGA_W * (VGA_H - 1); i < VGA_W * VGA_H; i++)
        vram[i] = blank;
}

static void vga_handle_csi(char cmd)
{
    if (g_csi_has_digit && g_csi_nparams < 8)
        g_csi_params[g_csi_nparams++] = g_csi_cur;

    int p0 = (g_csi_nparams >= 1) ? g_csi_params[0] : 0;
    int p1 = (g_csi_nparams >= 2) ? g_csi_params[1] : 0;
    volatile uint16_t *vram = VRAM_ADDR;
    uint16_t blank = ((uint16_t)cur_attr() << 8) | ' ';

    switch (cmd) {
    case 'H':
    case 'f': {
        int r = (p0 > 0 ? p0 - 1 : 0) + TERM_TOP;
        int c = (p1 > 0 ? p1 - 1 : 0);
        if (r < TERM_TOP) r = TERM_TOP;
        if (r >= VGA_H) r = VGA_H - 1;
        if (c < 0) c = 0;
        if (c >= VGA_W) c = VGA_W - 1;
        g_vy = r;
        g_vx = c;
        vga_update_cursor();
        break;
    }
    case 'A':
        g_vy -= (p0 > 0 ? p0 : 1);
        if (g_vy < TERM_TOP) g_vy = TERM_TOP;
        vga_update_cursor();
        break;
    case 'B':
        g_vy += (p0 > 0 ? p0 : 1);
        if (g_vy >= VGA_H) g_vy = VGA_H - 1;
        vga_update_cursor();
        break;
    case 'C':
        g_vx += (p0 > 0 ? p0 : 1);
        if (g_vx >= VGA_W) g_vx = VGA_W - 1;
        vga_update_cursor();
        break;
    case 'D':
        g_vx -= (p0 > 0 ? p0 : 1);
        if (g_vx < 0) g_vx = 0;
        vga_update_cursor();
        break;
    case 'J':
        if (p0 == 2 || p0 == 3) {
            vga_clear_all();
        } else if (p0 == 0) {
            for (int i = g_vy * VGA_W + g_vx; i < VGA_W * VGA_H; i++)
                vram[i] = blank;
        }
        break;
    case 'K':
        if (p0 == 0) {
            for (int x = g_vx; x < VGA_W; x++)
                vram[g_vy * VGA_W + x] = blank;
        } else if (p0 == 1) {
            for (int x = 0; x <= g_vx; x++)
                vram[g_vy * VGA_W + x] = blank;
        } else if (p0 == 2) {
            for (int x = 0; x < VGA_W; x++)
                vram[g_vy * VGA_W + x] = blank;
        }
        break;
    case 'm':
        if (g_csi_nparams == 0) {
            g_fg = 7; g_bg = 0; g_bold = 0;
        } else {
            for (int i = 0; i < g_csi_nparams; i++) {
                int v = g_csi_params[i];
                if (v == 0) { g_fg = 7; g_bg = 0; g_bold = 0; }
                else if (v == 1) g_bold = 1;
                else if (v == 22) g_bold = 0;
                else if (v >= 30 && v <= 37) g_fg = ansi_to_vga[v - 30];
                else if (v >= 40 && v <= 47) g_bg = ansi_to_vga[v - 40];
                else if (v >= 90 && v <= 97) { g_fg = ansi_to_vga[v - 90]; g_bold = 1; }
                else if (v == 39) g_fg = 7;
                else if (v == 49) g_bg = 0;
            }
        }
        break;
    default:
        break;
    }
}

static void vga_putc(uint8_t ch)
{
    if (g_esc_state == 1) {
        if (ch == '[') {
            g_esc_state = 2;
            g_csi_nparams = 0;
            g_csi_cur = 0;
            g_csi_has_digit = 0;
            return;
        }
        g_esc_state = 0;
        return;
    }
    if (g_esc_state == 2) {
        if (ch >= '0' && ch <= '9') {
            g_csi_cur = g_csi_cur * 10 + (ch - '0');
            g_csi_has_digit = 1;
            return;
        }
        if (ch == ';') {
            if (g_csi_nparams < 8)
                g_csi_params[g_csi_nparams++] = g_csi_cur;
            g_csi_cur = 0;
            g_csi_has_digit = 0;
            return;
        }
        if (ch == '?' || ch == '>')
            return; /* ignore DEC private prefix */
        if (ch >= 0x40 && ch <= 0x7E) {
            vga_handle_csi((char)ch);
            g_esc_state = 0;
        }
        return;
    }

    if (ch == 27) {
        g_esc_state = 1;
        return;
    }
    if (ch == '\r') {
        g_vx = 0;
        vga_update_cursor();
        return;
    }
    if (ch == '\n') {
        g_vx = 0;
        g_vy++;
        if (g_vy >= VGA_H) {
            vga_scroll();
            g_vy = VGA_H - 1;
        }
        vga_update_cursor();
        return;
    }
    if (ch == '\b') {
        if (g_vx > 0) g_vx--;
        vga_update_cursor();
        return;
    }
    if (ch == '\t') {
        int next = (g_vx + 8) & ~7;
        if (next >= VGA_W) next = VGA_W - 1;
        while (g_vx < next) {
            VRAM_ADDR[g_vy * VGA_W + g_vx] = ((uint16_t)cur_attr() << 8) | ' ';
            g_vx++;
        }
        vga_update_cursor();
        return;
    }
    if (ch < 32 || ch > 126)
        return;

    VRAM_ADDR[g_vy * VGA_W + g_vx] = ((uint16_t)cur_attr() << 8) | ch;
    g_vx++;
    if (g_vx >= VGA_W) {
        g_vx = 0;
        g_vy++;
        if (g_vy >= VGA_H) {
            vga_scroll();
            g_vy = VGA_H - 1;
        }
    }
    vga_update_cursor();
}

static void vga_puts(const char *s)
{
    while (*s)
        vga_putc((uint8_t)*s++);
}

/* ---- Keyboard Input Queue (with Arrow -> VT100 & Home=Exit) ------------ */

static uint8_t g_rxq[64];
static int g_rx_head = 0;
static int g_rx_tail = 0;

static void rxq_push(uint8_t b)
{
    int next = (g_rx_tail + 1) & 63;
    if (next != g_rx_head) {
        g_rxq[g_rx_tail] = b;
        g_rx_tail = next;
    }
}

static void kbd_pump(void)
{
    while (*g_ksvc->kbd_rpos != *g_ksvc->kbd_wpos) {
        uint8_t r = *g_ksvc->kbd_rpos;
        uint8_t ch = *(g_ksvc->kbd_rpos + 1 + r);
        *g_ksvc->kbd_rpos = (uint8_t)(r + 1);

        if (ch == 0x13) {
            /* Home key: cleanly exit Linux back to f64OS Forth */
            g_exit_requested = 1;
            return;
        }
        if (ch == 0x84) {
            /* PgUp -> Ctrl+C (SIGINT) */
            rxq_push(0x03);
            continue;
        }
        if (ch == 0x80) { rxq_push(27); rxq_push('['); rxq_push('A'); continue; }
        if (ch == 0x81) { rxq_push(27); rxq_push('['); rxq_push('B'); continue; }
        if (ch == 0x83) { rxq_push(27); rxq_push('['); rxq_push('C'); continue; }
        if (ch == 0x82) { rxq_push(27); rxq_push('['); rxq_push('D'); continue; }
        if (ch == 0x08) { rxq_push(0x7F); continue; } /* Backspace -> DEL for Linux tty */
        if (ch == '\n') { rxq_push('\r'); continue; } /* Enter -> CR for Linux tty */
        rxq_push(ch);
    }
}

static int IsKBHit(void)
{
    kbd_pump();
    return g_rx_head != g_rx_tail;
}

static int ReadKBByte(void)
{
    kbd_pump();
    if (g_rx_head == g_rx_tail)
        return -1;
    uint8_t b = g_rxq[g_rx_head];
    g_rx_head = (g_rx_head + 1) & 63;
    return (int)b;
}

/* ---- mini-rv32ima MMIO & CSR Hooks ------------------------------------- */

static struct MiniRV32IMAState *g_core;

static uint32_t HandleControlStore(uint32_t addy, uint32_t val);
static uint32_t HandleControlLoad(uint32_t addy);
static void HandleOtherCSRWrite(uint8_t *image, uint16_t csrno, uint32_t value);
static int32_t HandleOtherCSRRead(uint8_t *image, uint16_t csrno);

#define MINIRV32WARN(x...)
#define MINIRV32_DECORATE  static
#define MINI_RV32_RAM_SIZE g_ram_amt
#define MINIRV32_IMPLEMENTATION
#define MINIRV32_POSTEXEC(pc, ir, retval)
#define MINIRV32_HANDLE_MEM_STORE_CONTROL(addy, val) if (HandleControlStore(addy, val)) return val;
#define MINIRV32_HANDLE_MEM_LOAD_CONTROL(addy, rval) rval = HandleControlLoad(addy);
#define MINIRV32_OTHERCSR_WRITE(csrno, value) HandleOtherCSRWrite(image, csrno, value);
#define MINIRV32_OTHERCSR_READ(csrno, value) value = HandleOtherCSRRead(image, csrno);

#include "mini-rv32ima.h"
#include "default64mbdtc.h"

static uint32_t HandleControlStore(uint32_t addy, uint32_t val)
{
    if (addy == 0x10000000) {
        /* 16550 UART THR */
        vga_putc((uint8_t)(val & 0xFF));
    } else if (addy == 0x11004004) {
        g_core->timermatchh = val;
    } else if (addy == 0x11004000) {
        g_core->timermatchl = val;
    } else if (addy == 0x11100000) {
        /* SYSCON poweroff (0x5555) or reboot (0x7777) */
        g_core->pc = g_core->pc + 4;
        return val;
    }
    return 0;
}

static uint32_t HandleControlLoad(uint32_t addy)
{
    if (addy == 0x10000005) {
        /* 16550 UART LSR: TX empty (0x60) | RX ready (0x01) */
        return 0x60u | (uint32_t)IsKBHit();
    } else if (addy == 0x10000000 && IsKBHit()) {
        return (uint32_t)ReadKBByte();
    } else if (addy == 0x1100bffc) {
        return g_core->timerh;
    } else if (addy == 0x1100bff8) {
        return g_core->timerl;
    }
    return 0;
}

static void HandleOtherCSRWrite(uint8_t *image, uint16_t csrno, uint32_t value)
{
    if (csrno == 0x139) {
        vga_putc((uint8_t)(value & 0xFF));
    } else if (csrno == 0x138) {
        uint32_t off = value - MINIRV32_RAM_IMAGE_OFFSET;
        while (off < g_ram_amt && image[off])
            vga_putc(image[off++]);
    }
}

static int32_t HandleOtherCSRRead(uint8_t *image, uint16_t csrno)
{
    (void)image;
    if (csrno == 0x140)
        return IsKBHit() ? ReadKBByte() : -1;
    return 0;
}

/* ---- Main Entry Point (called from linux.f via CALL-NATIVE) ------------ */

__attribute__((section(".entry"), used, noinline))
const char *f64_main(struct linux_boot *boot)
{
    for (volatile char *p = __bss_start; p < __bss_end; p++)
        *p = 0;

    if (boot->version != 1)
        return "LINUX: boot block version is not 1.";
    if ((uint8_t *)__bss_end > boot->image_limit)
        return "LINUX: linux.bin + BSS exceeds image limit.";
    if (boot->ram_size < 16 * 1024 * 1024 || boot->img_size >= boot->ram_size)
        return "LINUX: invalid RAM or kernel image size.";

    g_ksvc = boot->ksvc;
    g_ram_amt = (uint32_t)boot->ram_size;
    g_exit_requested = 0;
    g_rx_head = g_rx_tail = 0;
    g_fg = 7; g_bg = 0; g_bold = 0;
    g_esc_state = 0;

    uint8_t *ram = boot->ram;

    /* Clear remaining guest RAM above the loaded kernel Image */
    memset(ram + boot->img_size, 0, g_ram_amt - (size_t)boot->img_size);

    /* Place 64 MiB Device Tree Blob right below MiniRV32IMAState at top of RAM */
    uint32_t dtb_ptr = g_ram_amt - (uint32_t)sizeof(default64mbdtb) - (uint32_t)sizeof(struct MiniRV32IMAState);
    memcpy(ram + dtb_ptr, default64mbdtb, sizeof(default64mbdtb));

    /* Patch DTB memory size to validram = dtb_ptr (big-endian) */
    uint32_t *dtb = (uint32_t *)(ram + dtb_ptr);
    if (dtb[0x13c / 4] == 0x00c0ff03u) {
        uint32_t vr = dtb_ptr;
        dtb[0x13c / 4] = ((vr >> 24) & 0xFFu) |
                         (((vr >> 16) & 0xFFu) << 8) |
                         (((vr >> 8) & 0xFFu) << 16) |
                         ((vr & 0xFFu) << 24);
    }

    g_core = (struct MiniRV32IMAState *)(ram + g_ram_amt - sizeof(struct MiniRV32IMAState));
    memset(g_core, 0, sizeof(*g_core));
    g_core->pc = MINIRV32_RAM_IMAGE_OFFSET;
    g_core->regs[10] = 0; /* hart ID */
    g_core->regs[11] = dtb_ptr + MINIRV32_RAM_IMAGE_OFFSET;
    g_core->extraflags = 3; /* Machine mode */

    vga_clear_all();
    g_fg = 3; g_bold = 1; /* Bright cyan banner */
    vga_puts("=== Booting RISC-V Linux inside f64OS (mini-rv32ima, 64 MiB RAM) ===\n");
    g_fg = 7; g_bold = 0;
    vga_puts("Tip: type 'poweroff' or press HOME to return to f64OS (PgUp = Ctrl+C)\n\n");

    uint64_t cur_us = (*g_ksvc->ticks) * 54925ULL;

    for (;;) {
        kbd_pump();
        if (g_exit_requested)
            break;

        uint64_t pit_us = (*g_ksvc->ticks) * 54925ULL;
        uint32_t elapsed_us;
        if (pit_us > cur_us) {
            elapsed_us = (uint32_t)(pit_us - cur_us);
            cur_us = pit_us;
        } else {
            elapsed_us = 1;
            cur_us += 1;
        }

        int32_t ret = MiniRV32IMAStep(g_core, ram, 0, elapsed_us, 1024);
        if (ret == 0) {
            continue;
        } else if (ret == 1) {
            /* RISC-V WFI (Wait For Interrupt): sleep until next PIT tick or keystroke */
            cpu_hlt();
        } else if (ret == 0x5555) {
            /* Clean Linux poweroff! */
            break;
        } else if (ret == 0x7777) {
            /* Linux reboot: exit cleanly to Forth so user can relaunch */
            break;
        } else {
            /* Unexpected trap / halt */
            break;
        }
    }

    g_fg = 7; g_bg = 0; g_bold = 0;
    vga_clear_all();
    return NULL;
}
