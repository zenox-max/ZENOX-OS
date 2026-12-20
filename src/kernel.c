#include "bootinfo.h"
#include "kernel.h"
#include "version.h"
#include "io.h"
#include "serial.h"
#include "gfx.h"
#include "console.h"
#include "memory.h"
#include "cpu.h"
#include "timer.h"
#include "keyboard.h"
#include "shell.h"

static boot_info_t g_boot;

const boot_info_t *kernel_boot_info(void)
{
    return &g_boot;
}

static void boot_ok(const char *msg)
{
    con_set_color(ZX_COLOR_GREEN);
    kprintf("[  ok  ] ");
    con_reset_color();
    kprintf("%s\n", msg);
}

static void fmt_mib(char *buf, size_t cap, uint64_t bytes)
{
    uint64_t whole = bytes >> 20;
    uint64_t tenth = ((bytes & 0xFFFFFu) * 10u) >> 20;
    ksnprintf(buf, cap, "%llu.%llu MiB", (unsigned long long)whole, (unsigned long long)tenth);
}

void zenox_entry(const boot_info_t *info)
{
    /* No firmware handlers from here on: our own GDT/IDT take over shortly. */
    cpu_cli();

    g_boot = *info;

    serial_early_init();
    serial_write("\r\n=== ZENOX OS " ZENOX_VERSION " serial console ===\r\n");

    if (!gfx_init(&g_boot.fb)) {
        serial_write("FATAL: UEFI did not hand over a usable framebuffer.\r\n");
        for (;;) {
            cpu_hlt();
        }
    }
    console_init();
    pmm_init(&g_boot.memmap);

    char line[192];
    char mib[32];

    con_set_color(ZX_COLOR_ACCENT);
    kprintf("%s v%s \"%s\"", ZENOX_NAME, ZENOX_VERSION, ZENOX_CODENAME);
    con_reset_color();
    kprintf("  -  UEFI " ZENOX_ARCH " kernel\n");
    kprintf("       image %p, %llu KiB, firmware %s\n\n",
            (void *)(uintptr_t)info->image_base,
            (unsigned long long)(info->image_size / 1024u),
            info->firmware_vendor);

    /* ---- display ---- */
    const zx_framebuffer_t *fb = gfx_info();
    const char *fmt = fb->pixel_format == ZX_PIXEL_BGR ? "BGR" :
                      fb->pixel_format == ZX_PIXEL_RGB ? "RGB" : "bitmask";
    ksnprintf(line, sizeof(line), "framebuffer %ux%u, 32-bpp %s, stride %u px @ %p",
              fb->width, fb->height, fmt, fb->stride, (void *)(uintptr_t)fb->base);
    boot_ok(line);

    /* ---- memory ---- */
    mem_stats_t ms;
    pmm_stats(&ms);
    fmt_mib(mib, sizeof(mib), ms.managed_pages * PAGE_SIZE);
    ksnprintf(line, sizeof(line), "physical memory: %s usable, %llu pages free",
              mib, (unsigned long long)ms.free_pages);
    boot_ok(line);

    /* ---- CPU tables and interrupt controller ---- */
    cpu_init();
    timer_init();
    keyboard_init();
    serial_enable_irq();
    boot_ok("GDT loaded, IDT installed (48 gates), 8259 PIC remapped");
    boot_ok("PIT channel 0 at 100 Hz, PS/2 keyboard (IRQ1), COM1 (IRQ4)");

    pic_unmask(0);
    pic_unmask(1);
    pic_unmask(4);
    cpu_sti();

    timer_calibrate_tsc();
    uint64_t khz = timer_tsc_khz();
    ksnprintf(line, sizeof(line), "TSC calibrated against the PIT: ~%llu.%03llu MHz",
              (unsigned long long)(khz / 1000u), (unsigned long long)(khz % 1000u));
    boot_ok(line);

    kprintf("\n");
    shell_run();
}
