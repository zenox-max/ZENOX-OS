#include "shell.h"
#include "console.h"
#include "gfx.h"
#include "string.h"
#include "memory.h"
#include "paging.h"
#include "fault.h"
#include "acpi.h"
#include "apic.h"
#include "irq.h"
#include "smp.h"
#include "thread.h"
#include "process.h"
#include "elf.h"
#include "block.h"
#include "virtio_blk.h"
#include "pci.h"
#include "fb.h"
#include "terminal.h"
#include "mouse.h"
#include "input.h"
#include "pointer.h"
#include "shm.h"
#include "display.h"
#include "console_backend.h"
#include "gfx_bench.h"
#include "partition.h"
#include "vfs.h"
#include "rootfs.h"
#include "console_input.h"
#include "pipe.h"
#include "fd.h"
#include "syscall.h"
#include "timer.h"
#include "cpu.h"
#include "io.h"
#include "rtc.h"
#include "power.h"
#include "keyboard.h"
#include "serial.h"
#include "keys.h"
#include "kernel.h"
#include "version.h"
#include "cpp_selftest.h"
#include "efi.h"
#include <stdbool.h>

/* ================================================================== */
/* Command table                                                       */
/* ================================================================== */
typedef int (*cmd_fn_t)(int argc, char **argv);

typedef struct {
    const char *name;
    const char *alias;
    const char *desc;
    cmd_fn_t    fn;
} cmd_t;

static int cmd_help(int argc, char **argv);
static int cmd_about(int argc, char **argv);
static int cmd_clear(int argc, char **argv);
static int cmd_cpu(int argc, char **argv);
static int cmd_date(int argc, char **argv);
static int cmd_echo(int argc, char **argv);
static int cmd_logo(int argc, char **argv);
static int cmd_mem(int argc, char **argv);
static int cmd_memmap(int argc, char **argv);
static int cmd_acpi(int argc, char **argv);
static int cmd_irq(int argc, char **argv);
static int cmd_cpus(int argc, char **argv);
static int cmd_threads(int argc, char **argv);
static int cmd_procs(int argc, char **argv);
static int cmd_block(int argc, char **argv);
static int cmd_pci(int argc, char **argv);
static int cmd_init(int argc, char **argv);
static int cmd_gfxbench(int argc, char **argv);
static int cmd_gfxbench(int argc, char **argv);

static int cmd_rename(int argc, char **argv);
static int cmd_run(int argc, char **argv);
static int cmd_poweroff(int argc, char **argv);
static int cmd_reboot(int argc, char **argv);
static int cmd_selftest(int argc, char **argv);
static int cmd_uptime(int argc, char **argv);

static const cmd_t g_cmds[] = {
    { "help",     NULL,   "Show this command list",                       cmd_help     },
    { "about",    "ver",  "OS, build and firmware information",           cmd_about    },
    { "clear",    NULL,   "Clear the terminal",                           cmd_clear    },
    { "cpu",      NULL,   "CPU vendor, brand, features and TSC clock",    cmd_cpu      },
    { "date",     "time", "Read the CMOS real-time clock (UTC)",          cmd_date     },
    { "echo",     NULL,   "Print the given text back",                    cmd_echo     },
    { "logo",     NULL,   "Print the ZENOX banner",                       cmd_logo     },
    { "mem",      NULL,   "Memory map summary and allocator statistics",  cmd_mem      },
    { "memmap",   NULL,   "List the firmware memory descriptors",          cmd_memmap   },
    { "acpi",     NULL,   "ACPI tables and discovered hardware topology",  cmd_acpi     },
    { "irq",      NULL,   "Interrupt controller, vector registry, latency", cmd_irq      },
    { "cpus",     NULL,   "Processor topology from the MADT",              cmd_cpus     },
    { "threads",  NULL,   "Kernel thread table and context switches",      cmd_threads  },
    { "procs",    NULL,   "Process table and address-space switches",      cmd_procs    },
    { "block",    NULL,   "Block devices, virtio-blk state and I/O stats",  cmd_block    },
    { "pci",      NULL,   "PCI devices, BARs and sizes",                     cmd_pci      },
    { "init",     NULL,   "Mount the root filesystem and launch init",       cmd_init     },
    { "rename",   NULL,   "Rename or move a file or directory",              cmd_rename   },
    { "run",      NULL,   "Load and run an ELF64 executable from the VFS",   cmd_run      },
    { "gfxbench", NULL,   "Run the rendering benchmark suite",              cmd_gfxbench },
    { "poweroff", "off",  "Power off the machine via ACPI",               cmd_poweroff },
    { "reboot",   NULL,   "Reset the machine",                            cmd_reboot   },
    { "selftest", NULL,   "Run the kernel self-test suite",               cmd_selftest },
    { "uptime",   NULL,   "Time elapsed since boot and TSC frequency",    cmd_uptime   },
};

#define CMD_COUNT (sizeof(g_cmds) / sizeof(g_cmds[0]))

static const cmd_t *find_cmd(const char *name)
{
    for (size_t i = 0; i < CMD_COUNT; i++) {
        if (strcmp(g_cmds[i].name, name) == 0 ||
            (g_cmds[i].alias && strcmp(g_cmds[i].alias, name) == 0)) {
            return &g_cmds[i];
        }
    }
    return NULL;
}

/* ================================================================== */
/* Shared helpers                                                      */
/* ================================================================== */
static void fmt_mib(char *buf, size_t cap, uint64_t bytes)
{
    uint64_t whole = bytes >> 20;
    uint64_t tenth = ((bytes & 0xFFFFFu) * 10u) >> 20;
    ksnprintf(buf, cap, "%llu.%llu MiB", (unsigned long long)whole, (unsigned long long)tenth);
}

static void refresh_status(void)
{
    mem_stats_t s;
    pmm_stats(&s);
    uint64_t free_mib = (s.free_pages * PAGE_SIZE) >> 20;
    con_update_status(timer_seconds(), free_mib);
}

/* ================================================================== */
/* Commands                                                            */
/* ================================================================== */
static int cmd_help(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    kprintf("\n");
    con_set_color(ZX_COLOR_ACCENT);
    kprintf("ZENOX shell commands\n");
    con_reset_color();
    for (size_t i = 0; i < CMD_COUNT; i++) {
        char col[32];
        if (g_cmds[i].alias) {
            ksnprintf(col, sizeof(col), "%s, %s", g_cmds[i].name, g_cmds[i].alias);
        } else {
            ksnprintf(col, sizeof(col), "%s", g_cmds[i].name);
        }
        con_set_color(ZX_COLOR_WHITE);
        kprintf("  %-18s", col);
        con_reset_color();
        kprintf(" %s\n", g_cmds[i].desc);
    }
    kprintf("\n  Line editing: Left/Right/Home/End, Up/Down history, Tab completion,\n");
    kprintf("  Ctrl+L clear, Ctrl+U/K erase line, Ctrl+C cancel.\n");
    return 0;
}

static int cmd_about(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    const boot_info_t *boot = kernel_boot_info();
    mem_stats_t s;
    pmm_stats(&s);
    const zx_framebuffer_t *fb = gfx_info();
    char mib[32];

    fmt_mib(mib, sizeof(mib), s.managed_pages * PAGE_SIZE);
    const char *fmt = fb->pixel_format == ZX_PIXEL_BGR ? "BGR" :
                      fb->pixel_format == ZX_PIXEL_RGB ? "RGB" : "bitmask";

    kprintf("\n");
    con_set_color(ZX_COLOR_ACCENT);
    kprintf("  %s v%s \"%s\"\n", ZENOX_NAME, ZENOX_VERSION, ZENOX_CODENAME);
    con_reset_color();
    kprintf("  ------------------------------------------------------------------\n");
    kprintf("  Kernel     : monolithic UEFI kernel, " ZENOX_ARCH ", C11 + NASM\n");
    kprintf("  Built      : %s %s\n", __DATE__, __TIME__);
    kprintf("  Toolchain  : Clang %d.%d.%d + NASM + lld-link (PE32+ EFI app)\n",
            __clang_major__, __clang_minor__, __clang_patchlevel__);
    kprintf("  Firmware   : UEFI %u.%u, %s\n",
            (unsigned)(boot->firmware_revision >> 16),
            (unsigned)(boot->firmware_revision & 0xFFFFu), boot->firmware_vendor);
    kprintf("  ACPI RSDP  : %s\n", boot->acpi_rsdp ? "found via configuration table" : "not found");
    kprintf("  Display    : %ux%u, 32-bpp %s, stride %u px\n", fb->width, fb->height, fmt, fb->stride);
    kprintf("  Image      : %llu KiB loaded at %p\n",
            (unsigned long long)(boot->image_size / 1024u),
            (void *)(uintptr_t)boot->image_base);
    kprintf("  Memory     : %s managed, %llu pages free\n", mib, (unsigned long long)s.free_pages);
    kprintf("  Execution  : ring 0, single core, interrupts on, no scheduler yet\n");
    return 0;
}

static int cmd_clear(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    console_clear();
    refresh_status();
    return 0;
}

static void append_feature(char *buf, size_t cap, const char *name)
{
    size_t len = strlen(buf);
    if (len > 0 && len + 1 < cap) {
        buf[len++] = ' ';
        buf[len] = '\0';
    }
    if (len + 1 < cap) {
        ksnprintf(buf + len, cap - len, "%s", name);
    }
}

static int cmd_cpu(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    uint32_t r[4];
    char vendor[13];

    cpuid_leaf(0, 0, r);
    uint32_t max_basic = r[0];
    memcpy(vendor + 0, &r[1], 4);
    memcpy(vendor + 4, &r[3], 4);
    memcpy(vendor + 8, &r[2], 4);
    vendor[12] = '\0';

    cpuid_leaf(0x80000000u, 0, r);
    char brand[49];
    brand[0] = '\0';
    if (r[0] >= 0x80000004u) {
        for (uint32_t i = 0; i < 3; i++) {
            cpuid_leaf(0x80000002u + i, 0, r);
            memcpy(brand + i * 16, r, 16);
        }
        brand[48] = '\0';
        char *b = brand;
        while (*b == ' ') {
            b++;
        }
        memmove(brand, b, strlen(b) + 1);
    }

    cpuid_leaf(1, 0, r);
    uint32_t eax = r[0], ecx = r[2], edx = r[3];
    uint32_t stepping = eax & 0xFu;
    uint32_t base_model = (eax >> 4) & 0xFu;
    uint32_t base_family = (eax >> 8) & 0xFu;
    uint32_t ext_model = (eax >> 16) & 0xFu;
    uint32_t ext_family = (eax >> 20) & 0xFFu;
    uint32_t family = base_family == 0xFu ? base_family + ext_family : base_family;
    uint32_t model = (base_family == 0x6u || base_family == 0xFu)
                         ? ((ext_model << 4) | base_model) : base_model;

    char feats[256];
    feats[0] = '\0';
    if (edx & (1u << 0))  append_feature(feats, sizeof(feats), "FPU");
    if (edx & (1u << 4))  append_feature(feats, sizeof(feats), "TSC");
    if (edx & (1u << 24)) append_feature(feats, sizeof(feats), "FXSR");
    if (edx & (1u << 25)) append_feature(feats, sizeof(feats), "SSE");
    if (edx & (1u << 26)) append_feature(feats, sizeof(feats), "SSE2");
    if (ecx & (1u << 0))  append_feature(feats, sizeof(feats), "SSE3");
    if (ecx & (1u << 9))  append_feature(feats, sizeof(feats), "SSSE3");
    if (ecx & (1u << 19)) append_feature(feats, sizeof(feats), "SSE4.1");
    if (ecx & (1u << 20)) append_feature(feats, sizeof(feats), "SSE4.2");
    if (ecx & (1u << 21)) append_feature(feats, sizeof(feats), "x2APIC");
    if (ecx & (1u << 24)) append_feature(feats, sizeof(feats), "TSC-deadline");
    if (ecx & (1u << 25)) append_feature(feats, sizeof(feats), "AES");
    if (ecx & (1u << 28)) append_feature(feats, sizeof(feats), "AVX");
    if (ecx & (1u << 30)) append_feature(feats, sizeof(feats), "RDRAND");
    if (max_basic >= 7u) {
        cpuid_leaf(7, 0, r);
        if (r[1] & (1u << 3)) append_feature(feats, sizeof(feats), "BMI1");
        if (r[1] & (1u << 5)) append_feature(feats, sizeof(feats), "AVX2");
        if (r[1] & (1u << 8)) append_feature(feats, sizeof(feats), "BMI2");
    }
    cpuid_leaf(0x80000001u, 0, r);
    if (r[3] & (1u << 20)) append_feature(feats, sizeof(feats), "NX");
    if (r[3] & (1u << 29)) append_feature(feats, sizeof(feats), "LM");

    uint64_t khz = timer_tsc_khz();
    kprintf("\n");
    kprintf("  Vendor    : %s\n", vendor);
    kprintf("  Brand     : %s\n", brand[0] ? brand : "(not reported)");
    kprintf("  Family    : %u   Model: %u   Stepping: %u\n",
            (unsigned)family, (unsigned)model, (unsigned)stepping);
    kprintf("  TSC       : ~%llu.%03llu MHz (calibrated against the PIT)\n",
            (unsigned long long)(khz / 1000u), (unsigned long long)(khz % 1000u));
    kprintf("  Features  : %s\n", feats);
    return 0;
}

static int cmd_date(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    rtc_time_t t;
    rtc_read(&t);
    kprintf("CMOS RTC (UTC): %04u-%02u-%02u %02u:%02u:%02u\n",
            (unsigned)t.year, (unsigned)t.month, (unsigned)t.day,
            (unsigned)t.hour, (unsigned)t.minute, (unsigned)t.second);
    return 0;
}

static int cmd_echo(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        if (i > 1) {
            con_putc(' ');
        }
        con_write(argv[i]);
    }
    con_putc('\n');
    return 0;
}

static int cmd_logo(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    con_set_color(ZX_COLOR_ACCENT);
    kprintf("\n");
    kprintf("        ______ ______ _   _  ____   __\n");
    kprintf("       |__  / |  ____| \\ | |/ __ \\  \\ \\/ /\n");
    kprintf("         / /  | |__  |  \\| | |  | |  \\  /\n");
    kprintf("        / /_  |  __| | |\\  | |__| |  /  \\\n");
    kprintf("       /____| |_____|_| \\_|\\____/  /_/\\_\\\n");
    con_reset_color();
    kprintf("        %s v%s \"%s\"  -  small UEFI x86_64 operating system\n\n",
            ZENOX_NAME, ZENOX_VERSION, ZENOX_CODENAME);
    return 0;
}

static int cmd_mem(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    mem_stats_t s;
    uint64_t pages[16];
    pmm_stats(&s);
    pmm_type_pages(pages);

    char t[32], a[32], b[32], c[32], d[32];
    fmt_mib(t, sizeof(t), s.total_bytes);
    fmt_mib(a, sizeof(a), s.conventional_bytes);
    fmt_mib(b, sizeof(b), s.managed_pages * PAGE_SIZE);
    fmt_mib(c, sizeof(c), s.free_pages * PAGE_SIZE);
    fmt_mib(d, sizeof(d), s.used_pages * PAGE_SIZE);

    kprintf("\n");
    con_set_color(ZX_COLOR_ACCENT);
    kprintf("Physical memory\n");
    con_reset_color();
    kprintf("  Firmware map total : %12s\n", t);
    kprintf("  Conventional RAM   : %12s  (%llu pages)\n", a, (unsigned long long)(s.conventional_bytes / PAGE_SIZE));
    kprintf("  Managed by ZENOX   : %12s  (%llu pages, incl. reclaimed boot services)\n",
            b, (unsigned long long)s.managed_pages);
    kprintf("  Free               : %12s  (%llu pages)\n", c, (unsigned long long)s.free_pages);
    kprintf("  In use             : %12s  (%llu pages)\n", d, (unsigned long long)s.used_pages);
    kprintf("  PMM allocations    : %llu pages live, %llu peak, %llu failed\n",
            (unsigned long long)s.alloc_pages, (unsigned long long)s.alloc_peak_pages,
            (unsigned long long)s.alloc_failures);
    char mp[32];
    fmt_mib(mp, sizeof(mp), s.max_phys_bytes);
    kprintf("  Addressable limit  : %12s  (bitmap %llu KiB, %s)\n", mp,
            (unsigned long long)(s.bitmap_bytes / 1024u),
            s.bitmap_dynamic ? "in RAM" : "static 4 GiB fallback");
    kprintf("  Firmware tables    : %llu pages reserved from the free pool\n",
            (unsigned long long)s.fw_table_pages);

    kprintf("\n");
    con_set_color(ZX_COLOR_ACCENT);
    kprintf("Kernel heap (slab + page runs)\n");
    con_reset_color();
    char live[32], peak[32];
    fmt_mib(live, sizeof(live), s.heap_live_bytes);
    fmt_mib(peak, sizeof(peak), s.heap_peak_bytes);
    kprintf("  Live               : %12s  (%llu allocations)\n", live,
            (unsigned long long)s.heap_live_allocs);
    kprintf("  Peak               : %12s\n", peak);
    kprintf("  Lifetime           : %llu allocations, %llu frees\n",
            (unsigned long long)s.heap_total_allocs, (unsigned long long)s.heap_total_frees);
    kprintf("  Backing pages      : %llu slab, %llu large\n",
            (unsigned long long)s.heap_slab_pages, (unsigned long long)s.heap_large_pages);
    kprintf("  Errors             : %llu failures, %llu invalid frees, %llu double frees\n",
            (unsigned long long)s.heap_failures, (unsigned long long)s.heap_invalid_frees,
            (unsigned long long)s.heap_double_frees);

    kprintf("\n");
    con_set_color(ZX_COLOR_ACCENT);
    kprintf("Firmware memory map by type\n");
    con_reset_color();
    for (int i = 0; i < 16; i++) {
        if (pages[i] == 0) {
            continue;
        }
        char m[32];
        fmt_mib(m, sizeof(m), pages[i] * PAGE_SIZE);
        kprintf("  %-18s %8llu pages  %12s\n", pmm_type_name((uint32_t)i),
                (unsigned long long)pages[i], m);
    }
    return 0;
}

static int cmd_acpi(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    const acpi_info_t *a = acpi_get();

    kprintf("\n");
    con_set_color(ZX_COLOR_ACCENT);
    kprintf("ACPI tables\n");
    con_reset_color();
    if (!a->rsdp_valid) {
        kprintf("  No valid RSDP - ACPI unavailable.\n");
        return 1;
    }
    kprintf("  RSDP revision %u, %s, %u tables seen, %u invalid\n",
            (unsigned)a->rsdp_revision, a->xsdt ? "XSDT" : "RSDT",
            (unsigned)a->tables_seen, (unsigned)a->tables_invalid);

    if (a->fadt_valid) {
        kprintf("  FADT: SCI IRQ %u, PM1a_CNT %s0x%04x, PM timer 0x%x\n",
                (unsigned)a->sci_int, a->pm1a_valid ? "" : "(none) ",
                (unsigned)a->pm1a_cnt_port, (unsigned)a->pm_timer_port);
        if (a->reset_valid) {
            kprintf("        reset register %s 0x%llx, value 0x%02x\n",
                    a->reset_space == 1 ? "I/O" : "memory",
                    (unsigned long long)a->reset_address, (unsigned)a->reset_value);
        }
    } else {
        kprintf("  FADT: missing or invalid\n");
    }

    if (a->madt_valid) {
        kprintf("  MADT: LAPIC 0x%llx%s, %u CPUs, %u IOAPICs, %u overrides\n",
                (unsigned long long)a->lapic_base,
                a->lapic_override ? " (overridden)" : "",
                (unsigned)a->cpu_count, (unsigned)a->ioapic_count,
                (unsigned)a->iso_count);
        for (uint32_t i = 0; i < a->cpu_count; i++) {
            kprintf("     CPU %u: APIC %u %s\n", (unsigned)i, (unsigned)a->cpus[i].apic_id,
                    a->cpus[i].enabled ? "enabled" : "disabled");
        }
        for (uint32_t i = 0; i < a->ioapic_count; i++) {
            kprintf("     IOAPIC %u: id %u at 0x%x, GSI base %u\n", (unsigned)i,
                    (unsigned)a->ioapics[i].id, (unsigned)a->ioapics[i].address,
                    (unsigned)a->ioapics[i].gsi_base);
        }
        for (uint32_t i = 0; i < a->iso_count; i++) {
            kprintf("     Override: ISA IRQ %u -> GSI %u (flags 0x%x)\n",
                    (unsigned)a->isos[i].source, (unsigned)a->isos[i].gsi,
                    (unsigned)a->isos[i].flags);
        }
    } else {
        kprintf("  MADT: missing or invalid\n");
    }

    if (a->hpet_valid) {
        kprintf("  HPET: base 0x%llx, period %u fs, %u comparators, %u-bit counter\n",
                (unsigned long long)a->hpet_base, (unsigned)a->hpet_period_fs,
                (unsigned)a->hpet_comparators, (unsigned)a->hpet_counter_size);
    } else {
        kprintf("  HPET: not present\n");
    }
    return 0;
}

static int cmd_irq(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    const apic_info_t *ai = apic_get();
    irq_stats_t st;
    irq_stats(&st);
    uint64_t khz = timer_tsc_khz();

    kprintf("\n");
    con_set_color(ZX_COLOR_ACCENT);
    kprintf("Interrupt architecture\n");
    con_reset_color();
    kprintf("  Controller : %s\n", ai->active ? "APIC (xAPIC + IOAPIC)" : "8259 PIC (legacy)");
    if (ai->available) {
        kprintf("  LAPIC      : id %u, version 0x%x, base 0x%x, max LVT %u\n",
                (unsigned)ai->lapic_id, (unsigned)ai->lapic_version,
                (unsigned)ai->lapic_base, (unsigned)ai->lapic_max_lvt);
        kprintf("  IOAPICs    : %u, max GSI %u, x2APIC %s\n",
                (unsigned)ai->ioapic_count, (unsigned)ai->max_gsi,
                ai->x2apic_supported ? "supported" : "not supported");
    }
    kprintf("  Timer      : %s\n",
            timer_uses_tsc_deadline() ? "TSC-deadline one-shot" :
            timer_uses_apic() ? "APIC periodic" : "PIT 100 Hz");
    kprintf("  TSC        : ~%llu.%03llu MHz\n",
            (unsigned long long)(khz / 1000u), (unsigned long long)(khz % 1000u));
    kprintf("  SYSCALL    : STAR %p LSTAR %p FMASK %p\n",
            (void *)(uintptr_t)rdmsr(0xC0000081u), (void *)(uintptr_t)rdmsr(0xC0000082u),
            (void *)(uintptr_t)rdmsr(0xC0000084u));

    kprintf("\n  Vector registry\n");
    for (int v = 32; v < 256; v++) {
        const irq_entry_t *e = irq_entry((uint8_t)v);
        if (e->name == NULL) {
            continue;
        }
        kprintf("    0x%02x  %-14s %-4s GSI %-3u count %llu\n", v, e->name,
                e->controller == IRQ_CTRL_APIC ? "APIC" : "PIC",
                (unsigned)e->gsi, (unsigned long long)e->count);
    }
    kprintf("\n  Totals     : %llu handled, %llu unhandled, %llu spurious APIC, %llu spurious PIC\n",
            (unsigned long long)st.total, (unsigned long long)st.unhandled,
            (unsigned long long)st.spurious_apic, (unsigned long long)st.spurious_pic);
    if (khz != 0 && st.idle_samples != 0) {
        uint64_t avg = st.idle_sum_cycles / st.idle_samples;
        kprintf("  Idle wakeups: max %llu us, avg %llu us (%llu samples)\n",
                (unsigned long long)(st.idle_max_cycles * 1000u / khz),
                (unsigned long long)(avg * 1000u / khz),
                (unsigned long long)st.idle_samples);
    } else {
        kprintf("  Idle wakeups: no samples yet\n");
    }
    if (khz != 0 && st.handler_samples != 0) {
        uint64_t avg = st.handler_sum_cycles / st.handler_samples;
        kprintf("  Handler time: max %llu us, avg %llu us (%llu samples)\n",
                (unsigned long long)(st.handler_max_cycles * 1000u / khz),
                (unsigned long long)(avg * 1000u / khz),
                (unsigned long long)st.handler_samples);
    } else {
        kprintf("  Handler time: no samples yet\n");
    }
    return 0;
}

static int cmd_cpus(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    const smp_info_t *s = smp_get();

    kprintf("\n");
    con_set_color(ZX_COLOR_ACCENT);
    kprintf("Processor topology (MADT)\n");
    con_reset_color();
    kprintf("  %u processors listed, %u enabled, %u online\n",
            (unsigned)s->cpu_count, (unsigned)s->enabled_count, (unsigned)s->online_count);
    for (uint32_t i = 0; i < s->cpu_count && i < ZENOX_MAX_CPUS; i++) {
        const cpu_info_t *c = smp_cpu(i);
        kprintf("    CPU %u: APIC %-4u %-8s %-6s stack %s\n", (unsigned)i,
                (unsigned)c->apic_id,
                c->enabled ? "enabled" : "disabled",
                c->is_bsp ? "BSP" : c->online ? "online" : "parked",
                c->stack_top ? "prepared" : "-");
    }
    return 0;
}

static int cmd_block(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    kprintf("\n");
    con_set_color(ZX_COLOR_ACCENT);
    kprintf("Block devices\n");
    con_reset_color();
    if (block_count() == 0) {
        kprintf("  (none)\n");
    }
    for (uint32_t i = 0; i < block_count(); i++) {
        block_device_t *dev = block_get(i);
        kprintf("  %-6s %llu sectors of %u bytes (%llu MiB)%s%s\n", dev->name,
                (unsigned long long)dev->sector_count, (unsigned)dev->sector_size,
                (unsigned long long)(dev->sector_count * dev->sector_size >> 20),
                dev->read_only ? "  read-only" : "",
                block_supports_flush(dev) ? "  flush" : "  no-flush");
    }
    kprintf("  virtio-blk : %u device(s), queue %u, features 0x%llx, timeouts %llu\n",
            (unsigned)virtio_blk_count(), (unsigned)virtio_blk_queue_size(0),
            (unsigned long long)virtio_blk_features(0),
            (unsigned long long)virtio_blk_timeouts(0));
    kprintf("  I/O        : %llu requests, %llu bytes, %llu device errors, %llu rejected\n",
            (unsigned long long)block_requests(), (unsigned long long)block_bytes(),
            (unsigned long long)block_errors(), (unsigned long long)block_rejected());
    kprintf("  durability : %llu completed flush request(s)\n",
            (unsigned long long)block_flushes());
    return 0;
}

static int cmd_gfxbench(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    static gfx_bench_result_t results[GFX_BENCH_MAX];
    uint64_t khz = 0;
    const uint32_t n = gfx_bench_run(results, GFX_BENCH_MAX, 1, &khz);
    kprintf("\n");
    con_set_color(ZX_COLOR_ACCENT);
    kprintf("Rendering benchmark");
    con_reset_color();
    kprintf(" (TSC %llu kHz, best of 3)\n", (unsigned long long)khz);
    if (khz == 0) {
        kprintf("  (TSC not calibrated: ns/op and MiB/s are unavailable)\n");
    }
    kprintf("  %-15s %8s %12s %10s %10s\n", "test", "iters", "cycles", "ns/op", "MiB/s");
    for (uint32_t i = 0; i < n; i++) {
        const gfx_bench_result_t *r = &results[i];
        const uint64_t ns = gfx_bench_ns_per_op(r->cycles, r->iterations, khz);
        const uint64_t bytes = r->pixels ? r->units * 4u : r->units;
        const uint64_t mibs = gfx_bench_mib_per_s(bytes, r->cycles, khz);
        kprintf("  %-15s %8u %12llu %10llu %10llu%s\n", r->name, (unsigned)r->iterations,
                (unsigned long long)r->cycles, (unsigned long long)ns,
                (unsigned long long)mibs, r->valid ? "" : "  INVALID");
    }
    return 0;
}

static int cmd_rename(int argc, char **argv)
{
    if (argc != 3) {
        kprintf("usage: rename <source> <destination>\n");
        return 1;
    }
    int rc = vfs_rename(argv[1], argv[2]);
    if (rc != VFS_OK) {
        con_set_color(ZX_COLOR_RED);
        kprintf("rename: %s (%s -> %s)\n", vfs_error_name(rc), argv[1], argv[2]);
        con_reset_color();
        return 1;
    }
    kprintf("renamed %s -> %s\n", argv[1], argv[2]);
    return 0;
}


/* Mounts the first mountable FAT partition of the first usable disk at "/".
 * Shared by `init` and `run`. */
/* Commands share the single root filesystem owner with the boot launcher. */
static int ensure_root_mounted(void)
{
    return rootfs_mount() == VFS_OK ? 0 : -1;
}

static int cmd_init(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    if (ensure_root_mounted() != 0) {
        kprintf("init: cannot mount a root filesystem\n");
        return 1;
    }
    const char *init_argv[1] = { "/INIT.ELF" };
    int rc = process_spawn_path_args("/INIT.ELF", "init", 1, init_argv, 0, NULL, NULL);
    if (rc != VFS_OK) {
        kprintf("init: %s (/INIT.ELF)\n", vfs_error_name(rc));
        return 1;
    }
    kprintf("init: launched\n");
    return 0;
}

static int cmd_run(int argc, char **argv)
{
    if (argc < 2) {
        kprintf("usage: run <elf-path> [args...]\n");
        return 1;
    }
    if ((uint32_t)(argc - 1) > PROCESS_ARG_MAX) {
        kprintf("run: too many arguments (max %u)\n", (unsigned)PROCESS_ARG_MAX);
        return 1;
    }
    const char *child_argv[PROCESS_ARG_MAX];
    uint32_t child_argc = 0;
    for (int i = 1; i < argc; i++) {
        child_argv[child_argc++] = argv[i];
    }
    int mrc = ensure_root_mounted();
    if (mrc != 0) {
        kprintf("run: cannot mount a root filesystem\n");
        return 1;
    }
    static const char *const shell_env[] = { "OS=ZenoxOS", "ARCH=x86_64" };
    int rc = process_spawn_path_args(argv[1], "exec", child_argc, child_argv,
                                     2, shell_env, NULL);
    if (rc != VFS_OK) {
        kprintf("run: %s (%s)\n", vfs_error_name(rc), argv[1]);
        return 1;
    }
    kprintf("run: launched %s\n", argv[1]);
    return 0;
}

static int cmd_pci(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    kprintf("\n");
    con_set_color(ZX_COLOR_ACCENT);
    kprintf("PCI devices\n");
    con_reset_color();
    for (uint32_t i = 0; i < pci_count(); i++) {
        const pci_device_t *d = pci_get(i);
        kprintf("  %02x:%02x.%x  %04x:%04x  class %02x:%02x.%02x  irq %u/%u\n",
                d->bus, d->device, d->function, d->vendor, d->dev_id,
                d->class_code, d->subclass, d->prog_if, d->irq_line, d->irq_pin);
        for (uint8_t bar = 0; bar < 6; bar++) {
            if (d->bar_addr[bar] == 0) {
                continue;
            }
            kprintf("      BAR%u %-4s %p  size %llu\n", bar,
                    d->bar_is_io[bar] ? "I/O" : "mem",
                    (void *)(uintptr_t)d->bar_addr[bar],
                    (unsigned long long)pci_bar_size(d, bar));
        }
    }
    return 0;
}

static int cmd_procs(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    uint64_t created, exited, switches;
    process_stats(&created, &exited, &switches);

    kprintf("\n");
    con_set_color(ZX_COLOR_ACCENT);
    kprintf("Processes\n");
    con_reset_color();
    kprintf("  pid  name              state      address space      pages\n");
    for (uint32_t i = 0; i < PROCESS_MAX; i++) {
        const process_t *p = process_at(i);
        if (p->state == PROCESS_UNUSED) {
            continue;
        }
        kprintf("  %3u  %-16s  %-8s   %p  %llu\n", (unsigned)p->pid, p->name,
                p->state == PROCESS_NEW ? "new" : p->state == PROCESS_READY ? "ready" :
                p->state == PROCESS_RUNNING ? "running" : p->state == PROCESS_BLOCKED ? "blocked" : "exited",
                (void *)(uintptr_t)p->pml4, (unsigned long long)p->mapped_pages);
    }
    kprintf("  %llu created, %llu exited, %llu address-space switches\n",
            (unsigned long long)created, (unsigned long long)exited,
            (unsigned long long)switches);
    const uint32_t records = process_exit_record_count();
    const uint32_t first = records > 8u ? records - 8u : 0u;
    kprintf("  exit records (showing %u of %u):\n", (unsigned)(records - first), (unsigned)records);
    for (uint32_t i = first; i < records; i++) {
        const process_exit_record_t *r = process_exit_record(i);
        if (r) {
            kprintf("    pid %-3u status 0x%llx%s\n", (unsigned)r->pid,
                    (unsigned long long)r->status,
                    (r->status & 0x8000000000000000ull) ? " (fault)" : "");
        }
    }
    return 0;
}

static int cmd_threads(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    static const char *const states[] = {
        "unused", "ready", "running", "blocked", "sleeping", "dead"
    };
    kprintf("\n");
    con_set_color(ZX_COLOR_ACCENT);
    kprintf("Kernel threads\n");
    con_reset_color();
    kprintf("  id  name              state      switches   stack top\n");
    for (uint32_t i = 0; i < THREAD_MAX; i++) {
        const thread_t *t = thread_at(i);
        if (t->state == THREAD_UNUSED) {
            continue;
        }
        kprintf("  %2u  %-16s  %-8s  %8llu   %p\n", (unsigned)t->id, t->name,
                states[t->state], (unsigned long long)t->switches,
                (void *)(uintptr_t)t->stack_top);
    }
    kprintf("  %llu context switches total\n", (unsigned long long)thread_switches());
    return 0;
}

static int cmd_memmap(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    const boot_info_t *boot = kernel_boot_info();
    const uint8_t *p = (const uint8_t *)boot->memmap.map;
    int shown = 0;

    kprintf("\n");
    con_set_color(ZX_COLOR_ACCENT);
    kprintf("Firmware memory descriptors\n");
    con_reset_color();
    for (uint64_t off = 0; off + boot->memmap.desc_size <= boot->memmap.map_size; off += boot->memmap.desc_size) {
        const EFI_MEMORY_DESCRIPTOR *d = (const EFI_MEMORY_DESCRIPTOR *)(p + off);
        if (d->NumberOfPages == 0) {
            continue;
        }
        uint64_t start = d->PhysicalStart;
        uint64_t end = start + d->NumberOfPages * PAGE_SIZE;
        kprintf("  %-18s %p - %p  %8llu pages\n", pmm_type_name(d->Type),
                (void *)(uintptr_t)start, (void *)(uintptr_t)end,
                (unsigned long long)d->NumberOfPages);
        if (++shown >= 128) {
            kprintf("  ... truncated ...\n");
            break;
        }
    }
    kprintf("  %d descriptors shown, map size %llu bytes\n", shown,
            (unsigned long long)boot->memmap.map_size);
    return 0;
}

static int cmd_poweroff(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    kprintf("Powering off via ACPI S5...\n");
    refresh_status();
    power_off();
}

static int cmd_reboot(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    kprintf("Rebooting...\n");
    timer_wait_ticks(5);
    power_reboot();
}

static int cmd_uptime(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    uint64_t ticks = timer_ticks();
    uint64_t secs = ticks / TIMER_HZ;
    uint64_t ms = (ticks % TIMER_HZ) * (1000u / TIMER_HZ);
    uint64_t khz = timer_tsc_khz();
    kprintf("Uptime : %02llu:%02llu:%02llu.%03llu  (%llu timer ticks at %u Hz)\n",
            (unsigned long long)(secs / 3600u), (unsigned long long)((secs / 60u) % 60u),
            (unsigned long long)(secs % 60u), (unsigned long long)ms,
            (unsigned long long)ticks, (unsigned)TIMER_HZ);
    kprintf("TSC    : ~%llu.%03llu MHz\n",
            (unsigned long long)(khz / 1000u), (unsigned long long)(khz % 1000u));
    return 0;
}

/* ------------------------------------------------------------------ */
/* Self-tests                                                          */
/* ------------------------------------------------------------------ */
static int g_test_pass;
static int g_test_fail;

static void test_report(bool ok, const char *name, const char *detail)
{
    if (ok) {
        g_test_pass++;
    } else {
        g_test_fail++;
    }
    con_set_color(ok ? ZX_COLOR_GREEN : ZX_COLOR_RED);
    kprintf("  [ %s ] ", ok ? "PASS" : "FAIL");
    con_reset_color();
    kprintf("%-30s %s\n", name, detail ? detail : "");
}

static void test_strings(void)
{
    char a[32], b[32];
    bool ok = true;
    strcpy(a, "zenox");
    if (strlen(a) != 5 || strcmp(a, "zenox") != 0 || strncmp(a, "zen", 3) != 0) ok = false;
    if (strchr(a, 'n') != &a[2] || strchr(a, 'q') != NULL) ok = false;
    memset(b, 'x', 10);
    b[10] = '\0';
    if (strlen(b) != 10 || b[0] != 'x' || b[9] != 'x') ok = false;
    memcpy(b, "abcdef", 7);
    if (memcmp(b, "abcdef", 7) != 0) ok = false;
    memmove(b + 2, b, 4);
    if (memcmp(b, "ababcd", 6) != 0) ok = false;
    memmove(b, b + 2, 4);
    if (memcmp(b, "abcdcd", 6) != 0) ok = false;
    test_report(ok, "string routines", "memcpy/memmove/memset/strcmp/strchr");
}

static void test_framebuffer(void)
{
    const zx_framebuffer_t *fb = gfx_info();
    char detail[64];
    const char *fmt = fb->pixel_format == ZX_PIXEL_BGR ? "BGR" :
                      fb->pixel_format == ZX_PIXEL_RGB ? "RGB" : "mask";
    ksnprintf(detail, sizeof(detail), "%ux%u %s stride %u", fb->width, fb->height, fmt, fb->stride);
    bool ok = fb->valid && fb->width >= 640 && fb->height >= 480 &&
              fb->stride >= fb->width && fb->pixel_format <= ZX_PIXEL_MASK && fb->base != 0;
    test_report(ok, "framebuffer geometry", detail);
}

static void test_pmm(void)
{
    mem_stats_t before, after;
    pmm_stats(&before);
    bool ok = true;
    uint64_t p1 = pmm_alloc_pages(4);
    uint64_t p2 = pmm_alloc_pages(1);
    if (p1 == 0 || p2 == 0 || p1 == p2) {
        ok = false;
    }
    if (ok) {
        const uint8_t *z = (const uint8_t *)(uintptr_t)p1;
        for (size_t i = 0; i < 4u * PAGE_SIZE; i++) {
            if (z[i] != 0) {
                ok = false;
                break;
            }
        }
        volatile uint64_t *w = (volatile uint64_t *)(uintptr_t)p1;
        w[0] = 0x5A5A5A5A12345678ull;
        w[(4u * PAGE_SIZE / 8u) - 1u] = 0xDEADBEEFCAFEBABEull;
        if (w[0] != 0x5A5A5A5A12345678ull || w[(4u * PAGE_SIZE / 8u) - 1u] != 0xDEADBEEFCAFEBABEull) {
            ok = false;
        }
        volatile uint8_t *q = (volatile uint8_t *)(uintptr_t)p2;
        q[0] = 0xA5;
        q[PAGE_SIZE - 1] = 0x5A;
        if (q[0] != 0xA5 || q[PAGE_SIZE - 1] != 0x5A) {
            ok = false;
        }
    }
    if (p2) pmm_free_pages(p2, 1);
    if (p1) pmm_free_pages(p1, 4);
    pmm_stats(&after);
    if (after.free_pages != before.free_pages || after.alloc_pages != before.alloc_pages) {
        ok = false;
    }
    char detail[96];
    ksnprintf(detail, sizeof(detail), "4+1 pages zeroed, R/W ok, freed (%llu free)",
              (unsigned long long)after.free_pages);
    test_report(ok, "physical page allocator", detail);
}

static void test_heap(void)
{
    mem_stats_t before, after;
    pmm_stats(&before);

    bool ok = true;
    uint8_t *a = (uint8_t *)kzalloc(200);
    uint8_t *b = (uint8_t *)kmalloc(64);
    uint8_t *c = (uint8_t *)kmalloc(3000);
    void    *aligned = kmalloc_aligned(100, 4096);

    if (!a || !b || !c || !aligned || a == b || b == c) {
        ok = false;
    }
    if (((uintptr_t)a % 16) || ((uintptr_t)b % 16) || ((uintptr_t)c % 16) ||
        ((uintptr_t)aligned % 4096)) {
        ok = false;
    }
    if (a && b && c && aligned) {
        for (int i = 0; i < 200; i++) {
            if (a[i] != 0) {
                ok = false;
                break;
            }
        }
        memset(b, 0x3C, 64);
        memset(c, 0xA5, 3000);
        if (b[0] != 0x3C || b[63] != 0x3C || c[0] != 0xA5 || c[2999] != 0xA5) {
            ok = false;
        }
    }

    kfree(a);
    kfree(b);
    kfree(c);
    kfree(aligned);

    /* Freed objects must be reusable. */
    uint8_t *again = (uint8_t *)kzalloc(200);
    if (!again) {
        ok = false;
    } else if (again[0] != 0 || again[199] != 0) {
        ok = false;
    }
    kfree(again);

    /* Double-free detection must not corrupt the free lists. */
    void *d = kmalloc(48);
    uint64_t doubles_before = 0;
    pmm_stats(&after);
    doubles_before = after.heap_double_frees;
    kfree(d);
    kfree(d);
    pmm_stats(&after);
    if (after.heap_double_frees != doubles_before + 1) {
        ok = false;
    }

    /* Oversized requests fail cleanly instead of overflowing. */
    if (kmalloc((size_t)1 << 40) != NULL) {
        ok = false;
    }
    if (pmm_alloc_pages((size_t)after.free_pages + 1) != 0) {
        ok = false;
    }

    pmm_stats(&after);
    if (after.heap_live_allocs != before.heap_live_allocs ||
        after.heap_live_bytes != before.heap_live_bytes) {
        ok = false;
    }

    char detail[128];
    ksnprintf(detail, sizeof(detail), "slab+large+aligned, free/reuse, double-free detection (%llu live bytes)",
              (unsigned long long)after.heap_live_bytes);
    test_report(ok, "kernel heap", detail);
}

static void test_idt(void)
{
    idtr_t idtr = { 0, 0 };
    __asm__ volatile("sidt %0" : "=m"(idtr));
    const uint8_t *idt = (const uint8_t *)(uintptr_t)idtr.base;
    int present = 0;
    for (int i = 0; i < 256; i++) {
        const uint8_t *e = idt + i * 16;
        uint16_t sel = 0;
        memcpy(&sel, e + 2, 2);
        uint8_t type_attr = e[5];
        if ((type_attr & 0x80u) != 0u && (type_attr & 0x0Fu) == 0x0Eu && sel == 0x08u) {
            present++;
        }
    }
    char detail[64];
    ksnprintf(detail, sizeof(detail), "%d/256 gates present, limit 0x%x", present, (unsigned)idtr.limit);
    bool ok = idtr.limit == 256u * 16u - 1u && present == 256;
    test_report(ok, "IDT (vectors 0..255)", detail);
}

static void test_timer(void)
{
    uint64_t t0 = timer_ticks();
    timer_wait_ticks(5);
    uint64_t dt = timer_ticks() - t0;

    /* Rate check against the PIT (both interrupt-driven, so host scheduling
     * affects them equally). The TSC figure is informational only. */
    uint32_t apic_ticks = 0;
    uint32_t pit_ticks = 0;
    const bool have_rate = timer_measure_rate(30, &apic_ticks, &pit_ticks);

    uint64_t khz = timer_tsc_khz();
    uint64_t c0 = rdtsc();
    uint64_t s0 = timer_ticks();
    timer_wait_ticks(20);
    uint64_t s1 = timer_ticks();
    uint64_t c1 = rdtsc();
    uint64_t elapsed_ms = khz ? (c1 - c0) / khz : 0;

    const char *source = timer_uses_tsc_deadline() ? "TSC-deadline" :
                         timer_uses_apic() ? "APIC" : "PIT";
    bool rate_ok = true;
    if (have_rate) {
        rate_ok = apic_ticks + 2u >= pit_ticks && apic_ticks <= pit_ticks + 2u;
    }
    char detail[160];
    ksnprintf(detail, sizeof(detail), "%s, %u APIC vs %u PIT ticks, 20 ticks = %llu ms (TSC), 5-tick wait %llu",
              source, (unsigned)apic_ticks, (unsigned)pit_ticks,
              (unsigned long long)elapsed_ms, (unsigned long long)dt);
    test_report(dt >= 5 && dt <= 10 && rate_ok && (s1 - s0) >= 20, "system timer + accuracy", detail);
}

static void test_dummy_handler(void)
{
}

static void test_acpi(void)
{
    const acpi_info_t *a = acpi_get();
    bool ok = a->rsdp_valid && a->madt_valid && a->fadt_valid && a->cpu_count >= 1;
    uint8_t good[8] = { 0 };
    uint8_t bad[8] = { 1 };
    if (!acpi_checksum_ok(good, sizeof(good))) ok = false;
    if (acpi_checksum_ok(bad, sizeof(bad))) ok = false;

    char detail[128];
    ksnprintf(detail, sizeof(detail), "RSDP r%u, %u tables (%u invalid), %u CPUs, %u IOAPIC, HPET %s",
              (unsigned)a->rsdp_revision, (unsigned)a->tables_seen,
              (unsigned)a->tables_invalid, (unsigned)a->cpu_count,
              (unsigned)a->ioapic_count, a->hpet_valid ? "yes" : "no");
    test_report(ok, "ACPI discovery + validation", detail);
}

static void test_apic(void)
{
    const apic_info_t *ai = apic_get();
    const cpu_info_t *bsp = smp_bsp();
    bool ok = ai->available && ai->active;
    if (bsp == NULL || ai->lapic_id != (bsp->apic_id & 0xFFu)) {
        ok = false;
    }

    /* Vector registry: allocate, reject a duplicate, detach. */
    int v = irq_attach_vector(0x60, "selftest", test_dummy_handler, IRQ_CTRL_APIC);
    if (v != 0x60) ok = false;
    if (irq_attach_vector(0x60, "duplicate", test_dummy_handler, IRQ_CTRL_APIC) != -1) ok = false;
    irq_detach(0x60);
    if (irq_entry(0x60)->name != NULL) ok = false;

    /* Spurious APIC vector path (no EOI must be sent). */
    irq_stats_t before, after;
    irq_stats(&before);
    __asm__ volatile("int $0xFF");
    irq_stats(&after);
    if (after.spurious_apic != before.spurious_apic + 1) ok = false;

    /* Legacy PIC fallback registration path. */
    int legacy = irq_attach_isa_legacy(5, "legacy-selftest", test_dummy_handler);
    if (legacy != IRQ_VECTOR_LEGACY_BASE + 5) ok = false;
    if (irq_entry((uint8_t)legacy)->controller != IRQ_CTRL_PIC) ok = false;
    if (irq_attach_isa_legacy(5, "legacy-dup", test_dummy_handler) != -1) ok = false;
    irq_detach(legacy);
    if (irq_entry((uint8_t)legacy)->name != NULL) ok = false;

    char detail[128];
    ksnprintf(detail, sizeof(detail), "LAPIC id %u v0x%x, %u IOAPIC(s), x2APIC %s, TSC-deadline %s, PIC fallback ok",
              (unsigned)ai->lapic_id, (unsigned)ai->lapic_version,
              (unsigned)ai->ioapic_count, ai->x2apic_supported ? "yes" : "no",
              ai->tsc_deadline ? "yes" : "no");
    test_report(ok, "APIC + vector registry", detail);
}

static void test_smp(void)
{
    const smp_info_t *s = smp_get();
    const cpu_info_t *bsp = smp_bsp();
    bool ok = s->cpu_count >= 1 && s->enabled_count >= 1 && s->online_count == 1 &&
              bsp != NULL && bsp->is_bsp;
    uint32_t prepared = 0;
    for (uint32_t i = 0; i < s->cpu_count && i < ZENOX_MAX_CPUS; i++) {
        const cpu_info_t *c = smp_cpu(i);
        if (c->enabled && !c->is_bsp && c->stack_top != 0) {
            prepared++;
        }
    }
    char detail[128];
    ksnprintf(detail, sizeof(detail), "%u CPUs (%u enabled), BSP APIC %u, %u secondary stack(s) prepared",
              (unsigned)s->cpu_count, (unsigned)s->enabled_count,
              bsp ? (unsigned)bsp->apic_id : 0u, (unsigned)prepared);
    test_report(ok, "SMP topology discovery", detail);
}

static void test_rtc(void)
{
    rtc_time_t t;
    rtc_read(&t);
    char detail[64];
    ksnprintf(detail, sizeof(detail), "%04u-%02u-%02u %02u:%02u:%02u UTC",
              (unsigned)t.year, (unsigned)t.month, (unsigned)t.day,
              (unsigned)t.hour, (unsigned)t.minute, (unsigned)t.second);
    bool ok = t.year >= 2024 && t.year <= 2100 && t.month >= 1 && t.month <= 12 &&
              t.day >= 1 && t.day <= 31 && t.hour < 24 && t.minute < 60 && t.second < 60;
    test_report(ok, "CMOS real-time clock", detail);
}

static void test_cpu(void)
{
    uint32_t r[4];
    cpuid_leaf(0, 0, r);
    char vendor[13];
    memcpy(vendor + 0, &r[1], 4);
    memcpy(vendor + 4, &r[3], 4);
    memcpy(vendor + 8, &r[2], 4);
    vendor[12] = '\0';
    bool ok = strlen(vendor) == 12 && timer_tsc_khz() > 1000u;
    char detail[96];
    ksnprintf(detail, sizeof(detail), "%s, TSC ~%llu MHz", vendor,
              (unsigned long long)(timer_tsc_khz() / 1000u));
    test_report(ok, "CPUID + TSC calibration", detail);
}

static void test_io(void)
{
    uint8_t lsr = inb(0x3F8 + 5);
    uint8_t kst = inb(0x64);
    bool ok = lsr != 0xFF && kst != 0xFF;
    test_report(ok, "COM1 UART + i8042 keyboard", ok ? "both controllers respond" : "controller missing");
}

static void test_paging(void)
{
    bool ok = true;
    paging_stats_t before, after;
    paging_stats(&before);

    const uint64_t scratch = 0x00007F0000000000ull;
    uint64_t phys = pmm_alloc_pages(1);
    if (phys == 0) {
        ok = false;
    } else {
        page_flags_t f;
        if (!paging_map(scratch, phys, PAGE_SIZE, PTE_WRITE | PTE_NX)) ok = false;
        volatile uint64_t *p = (volatile uint64_t *)(uintptr_t)scratch;
        *p = 0x0123456789ABCDEFull;
        if (*p != 0x0123456789ABCDEFull) ok = false;
        uint64_t pa = 0;
        if (!paging_translate(scratch, &pa) || pa != phys) ok = false;
        if (!paging_query(scratch, &f) || !f.present || !f.write || f.exec || f.huge) ok = false;
        if (!paging_protect(scratch, PAGE_SIZE, PTE_NX)) ok = false;
        if (!paging_query(scratch, &f) || f.write) ok = false;
        if (!paging_unmap(scratch, PAGE_SIZE)) ok = false;
        if (paging_translate(scratch, &pa)) ok = false;
        pmm_free_pages(phys, 1);
    }

    /* 2 MiB mapping, then split it by protecting one 4 KiB page. */
    const uint64_t scratch2 = 0x00007E0000000000ull; /* 2 MiB aligned */
    uint64_t raw = pmm_alloc_pages(1024);            /* 4 MiB, find an aligned half */
    uint64_t big = (raw + 0x1FFFFFull) & ~0x1FFFFFull;
    if (raw == 0) {
        ok = false;
    } else {
        page_flags_t f;
        if (!paging_map(scratch2, big, 0x200000, PTE_WRITE | PTE_NX)) ok = false;
        if (!paging_query(scratch2 + 0x1000, &f) || !f.huge || !f.write) ok = false;
        if (!paging_protect(scratch2 + 0x1000, PAGE_SIZE, PTE_NX)) ok = false; /* splits */
        if (!paging_query(scratch2 + 0x1000, &f) || f.huge || f.write) ok = false;
        if (!paging_query(scratch2 + 0x3000, &f) || !f.write) ok = false;
        if (!paging_unmap(scratch2, 0x200000)) ok = false;
        pmm_free_pages(raw, 1024);
    }

    paging_stats(&after);
    if (after.tables != before.tables) {
        ok = false; /* all test page tables must be reclaimed */
    }

    char detail[128];
    ksnprintf(detail, sizeof(detail), "map/query/translate/protect/unmap, 2MiB split, tables %llu -> %llu",
              (unsigned long long)before.tables, (unsigned long long)after.tables);
    test_report(ok, "virtual memory + page tables", detail);
}

static void test_protection(void)
{
    unsigned fails = 0;
    page_flags_t f;
    const uint64_t text = (uint64_t)(uintptr_t)&cmd_selftest;
    static uint64_t data_probe;
    const uint64_t data = (uint64_t)(uintptr_t)&data_probe;

    /* Kernel text is RX, kernel data is RW and non-executable. */
    if (!paging_query(text, &f) || !f.present || f.write || !f.exec) fails |= 1u << 0;
    if (!paging_query(data, &f) || !f.present || !f.write || f.exec) fails |= 1u << 1;

    /* Whole image obeys W^X. */
    const boot_info_t *boot = kernel_boot_info();
    for (uint64_t page = boot->image_base; page < boot->image_base + boot->image_size; page += PAGE_SIZE) {
        if (paging_query(page, &f) && f.present && f.write && f.exec) {
            fails |= 1u << 2;
            break;
        }
    }

    /* Stack guard page is unmapped and faults on access. */
    extern uint8_t kernel_stack_guard[];
    const uint64_t guard = (uint64_t)(uintptr_t)kernel_stack_guard;
    if (!fault_probe_read(guard)) fails |= 1u << 3;
    if (fault_last_address() != guard) fails |= 1u << 4;
    if ((fault_last_error() & 1u) != 0u) fails |= 1u << 5;

    /* NX enforcement and W^X on a dedicated page. */
    const uint64_t scratch = 0x00007D0000000000ull;
    uint64_t phys = pmm_alloc_pages(1);
    if (phys == 0) {
        fails |= 1u << 6;
    } else {
        if (!paging_map(scratch, phys, PAGE_SIZE, PTE_WRITE | PTE_NX)) fails |= 1u << 7;
        *(volatile uint64_t *)(uintptr_t)scratch = 0xC3u; /* ret at offset 0 */

        if (!fault_probe_exec(scratch)) fails |= 1u << 8;          /* NX must block */
        if ((fault_last_error() & 0x11u) != 0x11u) fails |= 1u << 9; /* present + I/D */

        if (!paging_protect(scratch, PAGE_SIZE, 0)) fails |= 1u << 10; /* RX */
        if (fault_probe_exec(scratch)) fails |= 1u << 11;              /* now allowed */

        if (!fault_probe_write(scratch, 0x42u)) fails |= 1u << 12;     /* RO must block */
        if ((fault_last_error() & 3u) != 3u) fails |= 1u << 13;        /* present + write */
        if (fault_probe_read(scratch)) fails |= 1u << 14;              /* read allowed */

        if (!paging_unmap(scratch, PAGE_SIZE)) fails |= 1u << 15;
        if (!fault_probe_read(scratch)) fails |= 1u << 16;             /* gone */
        if ((fault_last_error() & 1u) != 0u) fails |= 1u << 17;
        pmm_free_pages(phys, 1);
    }

    char detail[128];
    if (fails == 0) {
        ksnprintf(detail, sizeof(detail), "W^X image, NX exec blocked, RO write blocked, guard page (%llu recoveries)",
                  (unsigned long long)fault_recoveries());
    } else {
        ksnprintf(detail, sizeof(detail), "failure bitmask 0x%x (%llu recoveries)",
                  fails, (unsigned long long)fault_recoveries());
    }
    test_report(fails == 0, "memory protection + fault recovery", detail);
}

static volatile uint64_t g_coop_counter;
static volatile uint32_t g_coop_done;
static volatile int g_guard_release;

static void coop_worker(void *arg)
{
    (void)arg;
    for (int i = 0; i < 5; i++) {
        g_coop_counter++;
        thread_yield();
    }
    g_coop_done++;
}

static void guard_worker(void *arg)
{
    (void)arg;
    while (!g_guard_release) {
        thread_yield();
    }
    g_coop_done++;
}

static void test_threads(void)
{
    bool ok = true;
    const uint64_t switches_before = thread_switches();

    g_coop_counter = 0;
    g_coop_done = 0;
    thread_t *a = thread_create("worker-a", coop_worker, NULL);
    thread_t *b = thread_create("worker-b", coop_worker, NULL);
    if (!a || !b) {
        ok = false;
    }
    for (int i = 0; i < 200 && g_coop_done < 2; i++) {
        thread_yield();
    }
    if (g_coop_done != 2 || g_coop_counter != 10) {
        ok = false;
    }

    /* A live thread's guard page is unmapped and attributed to its owner. */
    g_coop_done = 0;
    g_guard_release = 0;
    thread_t *guard_thread = thread_create("guard-test", guard_worker, NULL);
    if (!guard_thread) {
        ok = false;
    }
    thread_yield();
    if (guard_thread) {
        if (!fault_probe_read(guard_thread->stack_base)) {
            ok = false; /* guard must fault */
        }
        if (fault_guard_owner(guard_thread->stack_base) == NULL) {
            ok = false;
        }
        g_guard_release = 1;
        for (int i = 0; i < 100 && g_coop_done < 1; i++) {
            thread_yield();
        }
    }

    if (thread_switches() <= switches_before) {
        ok = false;
    }
    if (thread_current()->state != THREAD_RUNNING) {
        ok = false;
    }

    char detail[128];
    ksnprintf(detail, sizeof(detail), "cooperative workers, %llu switches, guard page attributed",
              (unsigned long long)thread_switches());
    test_report(ok, "kernel threads + context switch", detail);
}

static volatile uint64_t g_preempt_a;
static volatile uint64_t g_preempt_b;
static volatile uint32_t g_preempt_done;

static void preempt_worker(void *arg)
{
    volatile uint64_t *counter = (volatile uint64_t *)arg;
    const uint64_t end = timer_ticks() + 15;
    while (timer_ticks() < end) {
        (*counter)++;
    }
    g_preempt_done++;
}

static void test_preemption(void)
{
    bool ok = true;
    const uint64_t switches_before = thread_switches();
    g_preempt_a = 0;
    g_preempt_b = 0;
    g_preempt_done = 0;

    thread_t *a = thread_create("preempt-a", preempt_worker, (void *)&g_preempt_a);
    thread_t *b = thread_create("preempt-b", preempt_worker, (void *)&g_preempt_b);
    if (!a || !b) {
        ok = false;
    }
    for (int i = 0; i < 100 && g_preempt_done < 2; i++) {
        thread_sleep(2);
    }
    if (g_preempt_done != 2) {
        ok = false;
    }
    /* Neither worker ever yields: progress in both proves timer preemption. */
    if (g_preempt_a == 0 || g_preempt_b == 0) {
        ok = false;
    }
    if (thread_switches() <= switches_before) {
        ok = false;
    }

    char detail[128];
    ksnprintf(detail, sizeof(detail), "CPU-bound threads never yield: %llu / %llu iterations, %llu switches",
              (unsigned long long)g_preempt_a, (unsigned long long)g_preempt_b,
              (unsigned long long)thread_switches());
    test_report(ok, "preemptive round-robin", detail);
}

static void test_sleep(void)
{
    const uint64_t t0 = timer_ticks();
    thread_sleep(5);
    const uint64_t dt = timer_ticks() - t0;
    char detail[96];
    ksnprintf(detail, sizeof(detail), "slept %llu ticks (requested 5)", (unsigned long long)dt);
    test_report(dt >= 5 && dt <= 8, "sleep and wake", detail);
}

static mutex_t g_test_mutex;
static volatile uint64_t g_shared_counter;
static volatile uint32_t g_mutex_done;

static void mutex_worker(void *arg)
{
    (void)arg;
    for (int i = 0; i < 300; i++) {
        mutex_lock(&g_test_mutex);
        uint64_t v = g_shared_counter;
        for (volatile int j = 0; j < 30; j++) {
        }
        g_shared_counter = v + 1;
        mutex_unlock(&g_test_mutex);
        thread_yield();
    }
    g_mutex_done++;
}

static void test_mutex(void)
{
    bool ok = true;
    mutex_init(&g_test_mutex);
    g_shared_counter = 0;
    g_mutex_done = 0;

    thread_t *a = thread_create("mutex-a", mutex_worker, NULL);
    thread_t *b = thread_create("mutex-b", mutex_worker, NULL);
    if (!a || !b) {
        ok = false;
    }
    for (int i = 0; i < 200 && g_mutex_done < 2; i++) {
        thread_sleep(2);
    }
    if (g_mutex_done != 2) {
        ok = false;
    }
    if (g_shared_counter != 600) {
        ok = false;
    }

    char detail[96];
    ksnprintf(detail, sizeof(detail), "2 x 300 guarded increments -> %llu (expected 600)",
              (unsigned long long)g_shared_counter);
    test_report(ok, "mutex mutual exclusion", detail);
}

static wait_queue_t g_test_wq;
static volatile uint32_t g_seq;
static volatile uint32_t g_seen;
static volatile int g_consumer_stop;

static void consumer_thread(void *arg)
{
    (void)arg;
    while (!g_consumer_stop) {
        const uint64_t flags = irq_save();
        while (g_seq == g_seen && !g_consumer_stop) {
            wait_queue_wait(&g_test_wq);
        }
        if (g_seq != g_seen) {
            g_seen = g_seq;
        }
        irq_restore(flags);
    }
}

static void test_wait_queue(void)
{
    bool ok = true;
    wait_queue_init(&g_test_wq);
    g_seq = 0;
    g_seen = 0;
    g_consumer_stop = 0;

    thread_t *c = thread_create("consumer", consumer_thread, NULL);
    if (!c) {
        ok = false;
    }
    for (uint32_t i = 1; i <= 100; i++) {
        const uint64_t flags = irq_save();
        g_seq = i;
        wait_queue_wake_all(&g_test_wq);
        irq_restore(flags);
        thread_yield();
    }
    for (int i = 0; i < 100 && g_seen < 100; i++) {
        thread_sleep(1);
    }
    const uint64_t flags = irq_save();
    g_consumer_stop = 1;
    wait_queue_wake_all(&g_test_wq);
    irq_restore(flags);

    if (g_seen != 100) {
        ok = false; /* a lost wakeup would leave the consumer asleep */
    }

    char detail[96];
    ksnprintf(detail, sizeof(detail), "100 wakeups consumed: %llu", (unsigned long long)g_seen);
    test_report(ok, "wait queue / lost wakeup", detail);
}

static void test_process(void)
{
    unsigned fails = 0;
    mem_stats_t m0, m1;
    /* Let threads from earlier tests finish and be reaped: their stacks are
     * freed by the scheduler and would otherwise move the PMM baseline. */
    for (int i = 0; i < 200 && thread_count() > 2; i++) {
        thread_yield();
    }
    thread_reap();
    pmm_stats(&m0);

    process_t *a = process_create("alpha");
    process_t *b = process_create("beta");
    if (!a || !b) {
        fails |= 1u << 0;
    }

    const uint64_t va_same = PAGING_USER_BASE;
    const uint64_t va_private = PAGING_USER_BASE + PAGE_SIZE;

    if (a && b) {
        if (!process_map_page(a, va_same, PTE_WRITE | PTE_NX)) fails |= 1u << 1;
        if (!process_map_page(b, va_same, PTE_WRITE | PTE_NX)) fails |= 1u << 1;
        if (!process_map_page(a, va_private, PTE_WRITE | PTE_NX)) fails |= 1u << 1;
        if (process_map_page(a, 0x1000, PTE_WRITE | PTE_NX)) fails |= 1u << 2; /* outside window */

        if (!process_enter(a)) fails |= 1u << 3;
        *(volatile uint64_t *)(uintptr_t)va_same = 0xAAAAAAAAAAAAAAAAull;
        *(volatile uint64_t *)(uintptr_t)va_private = 0x1111111111111111ull;
        if (*(volatile uint64_t *)(uintptr_t)va_same != 0xAAAAAAAAAAAAAAAAull) fails |= 1u << 4;

        page_flags_t f;
        if (!paging_query_in(a->pml4, va_same, &f) || !f.user || !f.write || f.exec) fails |= 1u << 5;
        if (!paging_query_in(a->pml4, (uint64_t)(uintptr_t)&cmd_selftest, &f) || f.user || !f.exec) fails |= 1u << 5;

        if (!process_enter(b)) fails |= 1u << 3;
        *(volatile uint64_t *)(uintptr_t)va_same = 0xBBBBBBBBBBBBBBBBull;
        if (*(volatile uint64_t *)(uintptr_t)va_same != 0xBBBBBBBBBBBBBBBBull) fails |= 1u << 4;
        /* alpha's private page must not exist in beta's address space */
        if (!fault_probe_read(va_private)) fails |= 1u << 6;
        if (fault_last_address() != va_private) fails |= 1u << 6;

        if (!process_enter(a)) fails |= 1u << 3;
        if (*(volatile uint64_t *)(uintptr_t)va_same != 0xAAAAAAAAAAAAAAAAull) fails |= 1u << 7;
        if (*(volatile uint64_t *)(uintptr_t)va_private != 0x1111111111111111ull) fails |= 1u << 7;

        process_enter(process_kernel());
        if (!process_exit(a)) fails |= 1u << 8;
        if (!process_exit(b)) fails |= 1u << 8;
    }

    pmm_stats(&m1);
    if (m1.free_pages != m0.free_pages) {
        fails |= 1u << 9; /* every process page must return to the PMM */
    }

    char detail[160];
    if (fails == 0) {
        ksnprintf(detail, sizeof(detail),
                  "private address spaces, same VA holds different data, cross-process probe faults, pages reclaimed");
    } else {
        ksnprintf(detail, sizeof(detail), "failure bitmask 0x%x (free %llu -> %llu)",
                  fails, (unsigned long long)m0.free_pages, (unsigned long long)m1.free_pages);
    }
    test_report(fails == 0, "process isolation", detail);
}

static volatile uint64_t g_ist_test_rsp;
static volatile uint32_t g_ist_test_hits;

static void ist_test_handler(void)
{
    __asm__ volatile("mov %%rsp, %0" : "=r"(g_ist_test_rsp));
    g_ist_test_hits++;
}

static void test_tss(void)
{
    unsigned fails = 0;
    uint16_t tr = 0;
    __asm__ volatile("str %0" : "=r"(tr));
    if (tr != 0x28) fails |= 1u;

    const uint64_t rsp0 = tss_get_rsp0();
    if (rsp0 == 0 || (rsp0 & 0xFu) != 0) fails |= 2u;
    if (rsp0 != thread_current()->stack_top) fails |= 4u;
    if (idt_get_ist(2) != 2 || idt_get_ist(8) != 1 || idt_get_ist(18) != 3) fails |= 8u;
    if (idt_get_ist(0x80) != 0) fails |= 16u;

    g_ist_test_hits = 0;
    g_ist_test_rsp = 0;
    if (irq_attach_vector(0x81, "ist-test", ist_test_handler, IRQ_CTRL_APIC) != 0x81) fails |= 32u;
    idt_set_ist(0x81, 1);
    uint64_t base = 0;
    uint64_t top = 0;
    if (!cpu_ist_stack_range(1, &base, &top)) fails |= 64u;
    __asm__ volatile("int $0x81");
    idt_set_ist(0x81, 0);
    irq_detach(0x81);
    if (g_ist_test_hits != 1) fails |= 128u;
    if (g_ist_test_rsp < base || g_ist_test_rsp >= top) fails |= 256u;

    char detail[160];
    if (fails == 0) {
        ksnprintf(detail, sizeof(detail),
                  "TSS 0x28 loaded, rsp0 aligned, IST 1/2/3 for #DF/NMI/#MC, IST delivery verified");
    } else {
        ksnprintf(detail, sizeof(detail), "failure bitmask 0x%x", fails);
    }
    test_report(fails == 0, "TSS + IST privilege infrastructure", detail);
}

static volatile uint64_t g_exit_worker_returned;

static void exit_worker(void *arg)
{
    (void)arg;
    (void)syscall_dispatch(SYS_EXIT, 7, 0, 0, 0, 0, 0);
    g_exit_worker_returned = 1; /* must never happen */
}

static void test_syscall(void)
{
    unsigned fails = 0;
    uint64_t mask = 0;
    uint64_t wr = 0;
    const uint64_t pid = process_current()->pid;

    if (syscall_dispatch(SYS_GETPID, 0, 0, 0, 0, 0, 0) != pid) fails |= 1u << 0;
    if ((int64_t)syscall_dispatch(999, 0, 0, 0, 0, 0, 0) != ZX_ERR(ZX_ENOSYS)) fails |= 1u << 1;
    if (syscall_dispatch(SYS_INFO, SYSINFO_ABI_VERSION, 0, 0, 0, 0, 0) != ZX_SYSCALL_ABI_VERSION) fails |= 1u << 2;
    if ((int64_t)syscall_dispatch(SYS_INFO, 999, 0, 0, 0, 0, 0) != ZX_ERR(ZX_EINVAL)) fails |= 1u << 2;
    if (syscall_dispatch(SYS_INFO, SYSINFO_PAGE_SIZE, 0, 0, 0, 0, 0) != PAGE_SIZE) fails |= 1u << 2;
    if (syscall_dispatch(SYS_YIELD, 0, 0, 0, 0, 0, 0) != 0) fails |= 1u << 3;
    uint64_t t0 = timer_ticks();
    if (syscall_dispatch(SYS_SLEEP, 2, 0, 0, 0, 0, 0) != 0) fails |= 1u << 4;
    if (timer_ticks() - t0 < 2) fails |= 1u << 4;
    if ((int64_t)syscall_dispatch(SYS_SLEEP, 0, 0, 0, 0, 0, 0) != ZX_ERR(ZX_EINVAL)) fails |= 1u << 4;
    if ((int64_t)syscall_dispatch(SYS_EXIT, 0, 0, 0, 0, 0, 0) != ZX_ERR(ZX_EPERM)) fails |= 1u << 5;

    /* Real SYSCALL instruction from ring 0 (kernel-origin return path). */
    mask = ~0ull;
    if (syscall_invoke(SYS_GETPID, 0, 0, 0, &mask) != pid) fails |= 1u << 6;
    if (mask != 0) fails |= 1u << 7; /* RBX/RBP/R12-R15 preserved */

    if (!syscall_return_is_safe(PAGING_USER_BASE, PAGING_USER_BASE)) fails |= 1u << 8;
    if (syscall_return_is_safe(PAGING_USER_BASE - 1, PAGING_USER_BASE)) fails |= 1u << 8;
    if (syscall_return_is_safe(PAGING_USER_BASE, PAGING_USER_BASE + PAGING_USER_WINDOW)) fails |= 1u << 8;

    /* User-pointer validation inside a private address space. */
    process_t *p = process_create("syscall-test");
    if (!p) {
        fails |= 1u << 9;
    } else {
        if (!process_map_page(p, PAGING_USER_BASE, PTE_WRITE | PTE_NX)) fails |= 1u << 9;
        if (!process_enter(p)) fails |= 1u << 9;
        volatile char *ubuf = (volatile char *)(uintptr_t)PAGING_USER_BASE;
        const char msg[] = "hello";
        for (int i = 0; i < 5; i++) {
            ubuf[i] = msg[i];
        }

        if (syscall_dispatch(SYS_WRITE, 1, PAGING_USER_BASE, 5, 0, 0, 0) != 5) fails |= 1u << 10;
        /* kernel pointer */
        if ((int64_t)syscall_dispatch(SYS_WRITE, 1, (uint64_t)(uintptr_t)&fails, 4, 0, 0, 0) != ZX_ERR(ZX_EFAULT)) fails |= 1u << 11;
        /* inside the window but unmapped */
        if ((int64_t)syscall_dispatch(SYS_WRITE, 1, PAGING_USER_BASE + PAGE_SIZE, 4, 0, 0, 0) != ZX_ERR(ZX_EFAULT)) fails |= 1u << 11;
        /* crosses the end of the window */
        if ((int64_t)syscall_dispatch(SYS_WRITE, 1, PAGING_USER_BASE + PAGING_USER_WINDOW - 2, 4, 0, 0, 0) != ZX_ERR(ZX_EFAULT)) fails |= 1u << 11;
        /* wrong descriptor */
        if ((int64_t)syscall_dispatch(SYS_WRITE, 9, PAGING_USER_BASE, 5, 0, 0, 0) != ZX_ERR(ZX_EBADF)) fails |= 1u << 12;

        mask = ~0ull;
        wr = syscall_invoke(SYS_WRITE, 1, PAGING_USER_BASE, 5, &mask);
        if (wr != 5) fails |= 1u << 13;
        if (mask != 0) fails |= 1u << 13;

        process_enter(process_kernel());
        process_exit(p);
    }

    /* SYS_EXIT from a worker thread reports its status and ends the thread. */
    g_exit_worker_returned = 0;
    const uint64_t exits_before = syscall_exit_count();
    thread_t *w = thread_create("exit-worker", exit_worker, NULL);
    if (!w) fails |= 1u << 14;
    for (int i = 0; i < 100 && syscall_exit_count() == exits_before; i++) {
        thread_sleep(1);
    }
    if (syscall_exit_count() != exits_before + 1) fails |= 1u << 14;
    if (syscall_last_exit_status() != 7) fails |= 1u << 14;
    if (g_exit_worker_returned) fails |= 1u << 14;

    char detail[160];
    if (fails == 0) {
        ksnprintf(detail, sizeof(detail),
                  "ABI v%u, SYSCALL round trip, registers preserved, 6 calls, invalid/malformed rejected",
                  (unsigned)ZX_SYSCALL_ABI_VERSION);
    } else {
        ksnprintf(detail, sizeof(detail), "failure bitmask 0x%x (write %llu, mask 0x%llx)",
                  fails, (unsigned long long)wr, (unsigned long long)mask);
    }
    test_report(fails == 0, "system calls + user pointers", detail);
}

static void poke16(uint8_t *p, uint16_t v)
{
    memcpy(p, &v, 2);
}

static void poke32(uint8_t *p, uint32_t v)
{
    memcpy(p, &v, 4);
}

static void poke64(uint8_t *p, uint64_t v)
{
    memcpy(p, &v, 8);
}

static uint64_t peek64(const uint8_t *p)
{
    uint64_t v;
    memcpy(&v, p, 8);
    return v;
}

extern const uint8_t user_elf_start[];
extern const uint8_t user_elf_end[];

static void wait_threads_idle(void);

static void test_elf(void)
{
    unsigned fails = 0;
    const size_t size = (size_t)(user_elf_end - user_elf_start);
    elf_info_t info = { 0 };

    if (elf_validate(user_elf_start, size, &info) != ELF_OK) fails |= 1u << 0;
    if (info.entry < info.exec_base || info.entry >= info.exec_base + PAGE_SIZE) fails |= 1u << 1;
    if (info.segments < 3 || info.write_base == 0) fails |= 1u << 1;

    uint8_t *mut = (uint8_t *)kmalloc(size);
    if (!mut) {
        fails |= 1u << 2;
    } else {
        const uint64_t phoff = peek64(user_elf_start + 32);
        uint8_t *ph0 = mut + phoff;
        uint8_t *ph1 = ph0 + 56;

#define ELF_CASE(mutation, expected)                                          \
        do {                                                                 \
            memcpy(mut, user_elf_start, size);                                \
            mutation;                                                        \
            elf_info_t tmp;                                                  \
            if (elf_validate(mut, size, &tmp) != (expected)) {                \
                fails |= 1u << 3;                                            \
            }                                                                \
        } while (0)

        ELF_CASE(mut[0] = 0, ELF_ERR_MAGIC);
        ELF_CASE(mut[4] = 1, ELF_ERR_CLASS);
        ELF_CASE(mut[5] = 2, ELF_ERR_DATA);
        ELF_CASE(poke16(mut + 16, 3), ELF_ERR_TYPE);          /* ET_DYN */
        ELF_CASE(poke16(mut + 18, 0x28), ELF_ERR_MACHINE);    /* ARM */
        ELF_CASE(poke64(mut + 32, size + 16), ELF_ERR_PHDR);  /* phoff past end */
        ELF_CASE(poke16(mut + 56, 0), ELF_ERR_PHDR);          /* no phdrs */
        ELF_CASE(poke16(mut + 56, 0xFFFF), ELF_ERR_PHDR);     /* phnum overflow */
        ELF_CASE(poke16(mut + 54, sizeof(uint64_t)), ELF_ERR_HEADER);
        ELF_CASE(poke64(ph0 + 32, peek64(ph0 + 40) + 1), ELF_ERR_SEGMENT); /* filesz > memsz */
        ELF_CASE(poke64(ph0 + 8, size), ELF_ERR_SEGMENT);     /* file range */
        ELF_CASE(poke64(ph0 + 16, 0x1000), ELF_ERR_RANGE);    /* below window */
        ELF_CASE(poke64(ph0 + 48, 3), ELF_ERR_ALIGN);         /* not a power of 2 */
        ELF_CASE(poke32(ph0 + 4, 0x3), ELF_ERR_PERMISSION);   /* W+X */
        ELF_CASE(poke64(mut + 24, 0), ELF_ERR_ENTRY);         /* entry 0 */
        ELF_CASE(poke64(mut + 24, 0x00007F0000000000ull), ELF_ERR_ENTRY);
        ELF_CASE(poke64(ph1 + 16, peek64(ph0 + 16)); poke64(ph1 + 8, peek64(ph0 + 8)),
                 ELF_ERR_OVERLAP);
#undef ELF_CASE
        kfree(mut);
    }

    /* Successful load and segment permissions. */
    mem_stats_t m0, m1;
    wait_threads_idle();
    pmm_stats(&m0);
    process_t *p = process_create("elf-test");
    if (!p) {
        fails |= 1u << 4;
    } else {
        elf_info_t li;
        if (elf_load(user_elf_start, size, p, &li) != ELF_OK) fails |= 1u << 4;
        page_flags_t f;
        if (!paging_query_in(p->pml4, li.entry, &f) || !f.present || !f.user ||
            f.write || !f.exec) {
            fails |= 1u << 5; /* text is user RX */
        }
        if (!paging_query_in(p->pml4, li.write_base, &f) || !f.present || !f.user ||
            !f.write || f.exec) {
            fails |= 1u << 5; /* data is user RW NX */
        } else {
            const uint8_t *phys = (const uint8_t *)(uintptr_t)f.phys;
            for (int i = 0; i < 64; i++) {
                if (phys[i] != 0) {
                    fails |= 1u << 6; /* BSS must be zeroed */
                    break;
                }
            }
        }
        process_exit(p);
    }
    pmm_stats(&m1);
    if (m1.free_pages != m0.free_pages) {
        fails |= 1u << 7; /* loaded pages are reclaimed with the address space */
    }

    /* Rollback: pre-map a page of the last segment, force a mid-load failure,
     * then verify the loader's earlier mappings are gone and the pre-existing
     * page is untouched. */
    wait_threads_idle();
    pmm_stats(&m0);
    p = process_create("elf-rollback");
    if (!p) {
        fails |= 1u << 8;
    } else {
        if (!process_map_page(p, info.write_base, PTE_WRITE | PTE_NX)) fails |= 1u << 8;
        elf_info_t tmp;
        if (elf_load(user_elf_start, size, p, &tmp) != ELF_ERR_OVERLAP) fails |= 1u << 10;
        page_flags_t rf;
        if (paging_query_in(p->pml4, info.exec_base, &rf)) fails |= 1u << 11;
        if (!paging_query_in(p->pml4, info.write_base, &rf)) fails |= 1u << 12;
        process_exit(p);
    }
    pmm_stats(&m1);
    if (m1.free_pages != m0.free_pages) fails |= 1u << 9;

    char detail[160];
    if (fails == 0) {
        ksnprintf(detail, sizeof(detail),
                  "%llu-byte ELF64, %u segments, RX/R/RW-NX enforced, BSS zeroed, malformed images rejected, rollback verified",
                  (unsigned long long)size, (unsigned)info.segments);
    } else {
        ksnprintf(detail, sizeof(detail), "failure bitmask 0x%x", fails);
    }
    test_report(fails == 0, "ELF64 loader + validation", detail);
}

static void wait_threads_idle(void)
{
    for (int i = 0; i < 200 && thread_count() > 2; i++) {
        thread_yield();
    }
    thread_reap();
}

static bool wait_exit_records(uint32_t target, uint32_t timeout_ticks)
{
    const uint64_t end = timer_ticks() + timeout_ticks;
    while (process_exit_record_count() < target && timer_ticks() < end) {
        thread_sleep(1);
    }
    return process_exit_record_count() >= target;
}

static bool record_is_fault(const process_exit_record_t *r)
{
    return r != NULL && r->valid && (r->status & 0x8000000000000000ull) != 0;
}

static bool record_is_normal(const process_exit_record_t *r)
{
    return r != NULL && r->valid && (r->status & 0x8000000000000000ull) == 0 && r->status != 0;
}

static void test_usermode(void)
{
    unsigned fails = 0;
    const size_t size = (size_t)(user_elf_end - user_elf_start);

    wait_threads_idle();
    mem_stats_t m0, m1;
    pmm_stats(&m0);
    const uint64_t irqs0 = thread_user_irqs();

    /* 1. Two concurrent user processes, preempted by the timer. */
    uint32_t rec0 = process_exit_record_count();
    if (!process_spawn_user("user-a", user_elf_start, size, 0, 0, NULL)) fails |= 1u << 0;
    if (!process_spawn_user("user-b", user_elf_start, size, 0, 0, NULL)) fails |= 1u << 0;
    if (!wait_exit_records(rec0 + 2, 500)) fails |= 1u << 1;
    const process_exit_record_t *r0 = process_exit_record(rec0);
    const process_exit_record_t *r1 = process_exit_record(rec0 + 1);
    if (!record_is_normal(r0) || !record_is_normal(r1)) fails |= 1u << 2;
    if (r0 && r1 && r0->status == r1->status) fails |= 1u << 2;
    if (thread_user_irqs() <= irqs0) fails |= 1u << 3; /* timer hit ring 3 */

    /* 2. Cross-process probe: user-d must not reach user-c's private page. */
    rec0 = process_exit_record_count();
    uint64_t canary = 0;
    if (!process_spawn_user("user-c", user_elf_start, size, 0, 0, &canary)) fails |= 1u << 4;
    if (!process_spawn_user("user-d", user_elf_start, size, 2, canary, NULL)) fails |= 1u << 4;
    if (!wait_exit_records(rec0 + 2, 500)) fails |= 1u << 5;
    r0 = process_exit_record(rec0);
    r1 = process_exit_record(rec0 + 1);
    if (!((record_is_normal(r0) && record_is_fault(r1)) ||
          (record_is_fault(r0) && record_is_normal(r1)))) {
        fails |= 1u << 6;
    }

    /* 3. User-mode access to kernel memory must terminate the process. */
    rec0 = process_exit_record_count();
    if (!process_spawn_user("user-e", user_elf_start, size, 1,
                            (uint64_t)(uintptr_t)&g_test_pass, NULL)) {
        fails |= 1u << 7;
    }
    if (!wait_exit_records(rec0 + 1, 500)) fails |= 1u << 7;
    if (!record_is_fault(process_exit_record(rec0))) fails |= 1u << 8;

    /* 4. Nothing leaked: every thread, stack, table and page is reclaimed. */
    wait_threads_idle();
    pmm_stats(&m1);
    if (m1.free_pages != m0.free_pages) fails |= 1u << 9;

    char detail[160];
    if (fails == 0) {
        ksnprintf(detail, sizeof(detail),
                  "2 concurrent ring-3 processes, %llu ring-3 timer IRQs, cross-process and kernel probes terminated, pages reclaimed",
                  (unsigned long long)(thread_user_irqs() - irqs0));
    } else {
        ksnprintf(detail, sizeof(detail), "failure bitmask 0x%x (free %llu -> %llu)",
                  fails, (unsigned long long)m0.free_pages, (unsigned long long)m1.free_pages);
    }
    test_report(fails == 0, "ring 3 user mode + process lifecycle", detail);
}

static uint64_t thread_id_for_cr3(uint64_t cr3)
{
    for (uint32_t i = 0; i < THREAD_MAX; i++) {
        const thread_t *t = thread_at(i);
        if (t->state != THREAD_UNUSED && t->cr3 == cr3) {
            return t->id;
        }
    }
    return ~0ull;
}

static process_t *find_process(uint32_t pid)
{
    for (uint32_t i = 0; i < PROCESS_MAX; i++) {
        process_t *p = (process_t *)process_at(i);
        if (p->state != PROCESS_UNUSED && p->pid == pid) {
            return p;
        }
    }
    return NULL;
}

static process_t *find_process_by_mode(uint64_t mode)
{
    process_t *found = NULL;
    for (uint32_t i = 0; i < PROCESS_MAX; i++) {
        process_t *p = (process_t *)process_at(i);
        if (p->state != PROCESS_UNUSED && p->mode == mode) {
            found = p; /* keep the newest slot */
        }
    }
    return found;
}

static bool read_canary(const process_t *p, uint64_t *value)
{
    page_flags_t f;
    if (!p || p->canary_va == 0 || !paging_query_in(p->pml4, p->canary_va, &f)) {
        return false;
    }
    *value = *(volatile uint64_t *)(uintptr_t)f.phys;
    return true;
}

static bool write_canary(const process_t *p, uint64_t value)
{
    page_flags_t f;
    if (!p || p->canary_va == 0 || !paging_query_in(p->pml4, p->canary_va, &f)) {
        return false;
    }
    /* Offset 8 is the stop flag; user code never writes it. */
    *(volatile uint64_t *)(uintptr_t)(f.phys + 8) = value;
    return true;
}

#define SPIN_STOP_MAGIC 0x53544F50ull

static void test_simultaneous(void)
{
    unsigned fails = 0;
    const size_t size = (size_t)(user_elf_end - user_elf_start);

    wait_threads_idle();
    const uint32_t rec0 = process_exit_record_count();
    if (!process_spawn_user("spin-a", user_elf_start, size, 4, 0, NULL)) fails |= 1u << 0;
    if (!process_spawn_user("spin-b", user_elf_start, size, 4, 0, NULL)) fails |= 1u << 0;

    thread_sleep(1); /* let both spinners enter their address spaces */

    uint64_t pid_a = 0, pid_b = 0, tid_a = 0, tid_b = 0, cr3_a = 0, cr3_b = 0;
    uint64_t cnt_a0 = 0, cnt_b0 = 0, cnt_a1 = 0, cnt_b1 = 0;

    /* Inspect both PCBs at the same instant, with interrupts disabled so the
     * reaper cannot clear them mid-inspection. */
    uint64_t flags = irq_save();
    process_t *a = NULL;
    process_t *b = NULL;
    for (uint32_t i = 0; i < PROCESS_MAX; i++) {
        process_t *p = (process_t *)process_at(i);
        if (p->state == PROCESS_UNUSED || p->mode != 4) {
            continue;
        }
        if (!a) {
            a = p;
        } else if (!b) {
            b = p;
        }
    }
    bool overlap = a && b && a != b;
    if (overlap) {
        pid_a = a->pid;
        pid_b = b->pid;
        cr3_a = a->pml4;
        cr3_b = b->pml4;
        tid_a = thread_id_for_cr3(cr3_a);
        tid_b = thread_id_for_cr3(cr3_b);
        overlap = read_canary(a, &cnt_a0) && read_canary(b, &cnt_b0) &&
                  tid_a != ~0ull && tid_b != ~0ull && cr3_a != cr3_b;
    }
    irq_restore(flags);
    if (!overlap) fails |= 1u << 1;

    thread_sleep(1); /* let both run under timer preemption */

    flags = irq_save();
    process_t *a2 = find_process((uint32_t)pid_a);
    process_t *b2 = find_process((uint32_t)pid_b);
    bool overlap2 = a2 && b2 && a2 != b2 && read_canary(a2, &cnt_a1) && read_canary(b2, &cnt_b1);
    /* Release every spinner now that both samples are taken - even when the
     * sample failed, so a failure cannot hang the remaining tests. */
    for (uint32_t i = 0; i < PROCESS_MAX; i++) {
        process_t *p = (process_t *)process_at(i);
        if (p->state != PROCESS_UNUSED && p->mode == 4) {
            write_canary(p, SPIN_STOP_MAGIC);
        }
    }
    irq_restore(flags);
    if (!overlap2) fails |= 1u << 2;

    const uint64_t da = cnt_a1 - cnt_a0;
    const uint64_t db = cnt_b1 - cnt_b0;
    if (da == 0 || db == 0) fails |= 1u << 3;          /* both made progress */
    if (da > db * 20u || db > da * 20u) fails |= 1u << 4; /* neither monopolized */

    if (!wait_exit_records(rec0 + 2, 500)) fails |= 1u << 5;
    const process_exit_record_t *r0 = process_exit_record(rec0);
    const process_exit_record_t *r1 = process_exit_record(rec0 + 1);
    if (!record_is_normal(r0) || !record_is_normal(r1)) fails |= 1u << 6;
    if (r0 && r1 && r0->status == r1->status) fails |= 1u << 6;

    /* One process dies (probe) while the other survives and exits cleanly. */
    wait_threads_idle();
    const uint32_t rec1 = process_exit_record_count();
    if (!process_spawn_user("survivor", user_elf_start, size, 4, 0, NULL)) fails |= 1u << 7;
    flags = irq_save();
    process_t *sv = find_process_by_mode(4);
    const uint64_t sv_pid = sv ? sv->pid : 0;
    const uint64_t sv_canary = sv ? sv->canary_va : 0;
    irq_restore(flags);
    if (!process_spawn_user("attacker", user_elf_start, size, 2, sv_canary, NULL)) fails |= 1u << 7;
    if (!wait_exit_records(rec1 + 1, 500)) fails |= 1u << 8; /* the attacker faults */
    flags = irq_save();
    process_t *sv2 = find_process((uint32_t)sv_pid);
    if (sv2) {
        write_canary(sv2, SPIN_STOP_MAGIC); /* release the survivor */
    }
    irq_restore(flags);
    if (!wait_exit_records(rec1 + 2, 500)) fails |= 1u << 8;
    r0 = process_exit_record(rec1);
    r1 = process_exit_record(rec1 + 1);
    const bool saw_fault = record_is_fault(r0) || record_is_fault(r1);
    const bool saw_survivor = (r0 && r0->pid == sv_pid && record_is_normal(r0)) ||
                              (r1 && r1->pid == sv_pid && record_is_normal(r1));
    if (!saw_fault || !saw_survivor) fails |= 1u << 8;

    char detail[210];
    if (fails == 0) {
        ksnprintf(detail, sizeof(detail),
                  "overlap pid %u/tid %llu/cr3 %p + pid %u/tid %llu/cr3 %p, counters +%llu/+%llu, survivor pid %u",
                  (unsigned)pid_a, (unsigned long long)tid_a, (void *)(uintptr_t)cr3_a,
                  (unsigned)pid_b, (unsigned long long)tid_b, (void *)(uintptr_t)cr3_b,
                  (unsigned long long)da, (unsigned long long)db, (unsigned)sv_pid);
    } else {
        ksnprintf(detail, sizeof(detail), "failure bitmask 0x%x", fails);
    }
    test_report(fails == 0, "simultaneous user processes", detail);
}

static void test_syscall_fuzz(void)
{
    unsigned fails = 0;
    mem_stats_t m0, m1;
    pmm_stats(&m0);

    const uint64_t bad_nrs[] = { SYS_COUNT, SYS_COUNT + 1, 255, 256, 999, ~0ull };
    for (uint32_t i = 0; i < sizeof(bad_nrs) / sizeof(bad_nrs[0]); i++) {
        if ((int64_t)syscall_dispatch(bad_nrs[i], 0, 0, 0, 0, 0, 0) != ZX_ERR(ZX_ENOSYS)) {
            fails |= 1u << 0;
        }
    }

    const uint64_t kptr = (uint64_t)(uintptr_t)&fails;
    struct {
        uint64_t fd, buf, len;
        int64_t expect;
    } cases[] = {
        { 1, PAGING_USER_BASE, 8, ZX_ERR(ZX_EFAULT) },                        /* unmapped */
        { 1, kptr, 8, ZX_ERR(ZX_EFAULT) },                                    /* kernel ptr */
        { 1, PAGING_USER_BASE + PAGING_USER_WINDOW - 4, 8, ZX_ERR(ZX_EFAULT) }, /* crosses end */
        { 1, ~0ull, 2, ZX_ERR(ZX_EFAULT) },                                   /* overflow */
        { 9, PAGING_USER_BASE, 8, ZX_ERR(ZX_EBADF) },      /* closed descriptor */
        { 2, PAGING_USER_BASE, 8, ZX_ERR(ZX_EFAULT) },     /* console fd, bad pointer */
        { 1, PAGING_USER_BASE, 0, 0 },                                        /* zero length */
        { 1, PAGING_USER_BASE, 4097, ZX_ERR(ZX_EINVAL) },                     /* oversized */
        { 1, PAGING_USER_BASE, ~0ull, ZX_ERR(ZX_EINVAL) },
    };
    for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        if ((int64_t)syscall_dispatch(SYS_WRITE, cases[i].fd, cases[i].buf, cases[i].len,
                                      0, 0, 0) != cases[i].expect) {
            fails |= 1u << 1;
        }
    }

    if ((int64_t)syscall_dispatch(SYS_SLEEP, 360001, 0, 0, 0, 0, 0) != ZX_ERR(ZX_EINVAL)) fails |= 1u << 2;
    if ((int64_t)syscall_dispatch(SYS_SLEEP, ~0ull, 0, 0, 0, 0, 0) != ZX_ERR(ZX_EINVAL)) fails |= 1u << 2;
    if ((int64_t)syscall_dispatch(SYS_INFO, 8, 0, 0, 0, 0, 0) != ZX_ERR(ZX_EINVAL)) fails |= 1u << 3;
    if ((int64_t)syscall_dispatch(SYS_INFO, ~0ull, 0, 0, 0, 0, 0) != ZX_ERR(ZX_EINVAL)) fails |= 1u << 3;
    for (int i = 0; i < 3; i++) {
        if ((int64_t)syscall_dispatch(SYS_EXIT, (uint64_t)i, 0, 0, 0, 0, 0) != ZX_ERR(ZX_EPERM)) {
            fails |= 1u << 4; /* the shell thread can never be terminated */
        }
    }

    pmm_stats(&m1);
    if (m1.free_pages != m0.free_pages || m1.heap_live_allocs != m0.heap_live_allocs) {
        fails |= 1u << 5; /* malformed requests allocated nothing */
    }

    /* The same fuzz from ring 3: the user program checks the error codes. */
    wait_threads_idle();
    const uint32_t rec0 = process_exit_record_count();
    const size_t size = (size_t)(user_elf_end - user_elf_start);
    if (!process_spawn_user("sys-fuzz", user_elf_start, size, 6, 0, NULL)) fails |= 1u << 6;
    if (!wait_exit_records(rec0 + 1, 300)) fails |= 1u << 6;
    const process_exit_record_t *r = process_exit_record(rec0);
    if (!r || !r->valid || r->status != 0) fails |= 1u << 6;

    char detail[160];
    if (fails == 0) {
        ksnprintf(detail, sizeof(detail),
                  "%u boundary/unknown numbers, bad pointers, lengths, fds, info fields and exit attempts rejected; ring-3 fuzz clean",
                  (unsigned)(sizeof(bad_nrs) / sizeof(bad_nrs[0])));
    } else {
        ksnprintf(detail, sizeof(detail), "failure bitmask 0x%x", fails);
    }
    test_report(fails == 0, "syscall fuzzing", detail);
}

static void test_return_context(void)
{
    unsigned fails = 0;
    const uint64_t cases[] = {
        0, PAGING_USER_BASE - 1, PAGING_USER_BASE, PAGING_USER_BASE + PAGE_SIZE,
        PAGING_USER_BASE + PAGING_USER_WINDOW - 1, PAGING_USER_BASE + PAGING_USER_WINDOW,
        0x00007FFFFFFFFFFFull, 0xFFFF800000000000ull, ~0ull
    };
    for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        for (uint32_t j = 0; j < sizeof(cases) / sizeof(cases[0]); j++) {
            const bool expected =
                cases[i] >= PAGING_USER_BASE && cases[i] < PAGING_USER_BASE + PAGING_USER_WINDOW &&
                cases[j] >= PAGING_USER_BASE && cases[j] < PAGING_USER_BASE + PAGING_USER_WINDOW;
            if (syscall_return_is_safe(cases[i], cases[j]) != expected) {
                fails |= 1u << 0;
            }
        }
    }

    /* Ring-3 syscall returning with an unmapped user stack pointer: the next
     * stack access faults and the process is terminated, not the kernel. */
    wait_threads_idle();
    const uint32_t rec0 = process_exit_record_count();
    const size_t size = (size_t)(user_elf_end - user_elf_start);
    if (!process_spawn_user("bad-stack", user_elf_start, size, 7, PAGING_USER_BASE, NULL)) {
        fails |= 1u << 1;
    }
    if (!wait_exit_records(rec0 + 1, 300)) fails |= 1u << 1;
    if (!record_is_fault(process_exit_record(rec0))) fails |= 1u << 1;

    char detail[160];
    if (fails == 0) {
        ksnprintf(detail, sizeof(detail),
                  "%u x %u return-context combinations checked; unmapped ring-3 return stack terminated the process",
                  (unsigned)(sizeof(cases) / sizeof(cases[0])),
                  (unsigned)(sizeof(cases) / sizeof(cases[0])));
    } else {
        ksnprintf(detail, sizeof(detail), "failure bitmask 0x%x", fails);
    }
    test_report(fails == 0, "privilege/return-context validation", detail);
}

static void test_stress(void)
{
    unsigned fails = 0;
    const size_t size = (size_t)(user_elf_end - user_elf_start);
    const uint32_t rounds = 30;

    wait_threads_idle();
    mem_stats_t m0, m_mid, m1;
    pmm_stats(&m0);
    uint32_t rec = process_exit_record_count();

    for (uint32_t i = 0; i < rounds; i++) {
        const uint32_t mode = (i % 4u == 3u) ? 1u : 5u;
        const uint64_t probe = mode == 1u ? (uint64_t)(uintptr_t)&g_test_pass : 0;
        if (!process_spawn_user(mode == 1u ? "stress-fault" : "stress-quick",
                                user_elf_start, size, mode, probe, NULL)) {
            fails |= 1u << 0;
        }
        if (!wait_exit_records(rec + i + 1u, 100)) {
            fails |= 1u << 1;
        }
        if (i == rounds / 2u - 1u) {
            wait_threads_idle();
            pmm_stats(&m_mid);
        }
    }
    if (!wait_exit_records(rec + rounds, 1000)) fails |= 1u << 1;
    wait_threads_idle();
    pmm_stats(&m1);

    if (m1.free_pages != m0.free_pages) fails |= 1u << 2;
    if (m_mid.free_pages != m0.free_pages) fails |= 1u << 2;

    char detail[160];
    if (fails == 0) {
        ksnprintf(detail, sizeof(detail),
                  "%u spawn/exit cycles (mixed faults), free pages %llu -> %llu -> %llu",
                  (unsigned)rounds, (unsigned long long)m0.free_pages,
                  (unsigned long long)m_mid.free_pages, (unsigned long long)m1.free_pages);
    } else {
        ksnprintf(detail, sizeof(detail), "failure bitmask 0x%x (free %llu -> %llu)",
                  fails, (unsigned long long)m0.free_pages, (unsigned long long)m1.free_pages);
    }
    test_report(fails == 0, "process lifecycle stress", detail);
}

static void test_soak(void)
{
    unsigned fails = 0;
    const size_t size = (size_t)(user_elf_end - user_elf_start);

    wait_threads_idle();
    mem_stats_t m0, m1;
    pmm_stats(&m0);
    const uint64_t irqs0 = thread_user_irqs();
    const uint64_t start = timer_ticks();
    const uint32_t rec = process_exit_record_count();
    uint32_t spawned = 0;
    uint32_t samples = 0;
    uint64_t min_free = ~0ull;

    while (spawned < 24u && timer_ticks() - start < 400u) { /* until 24 spawns or 4 s */
        for (int k = 0; k < 2; k++) {
            const uint32_t sel = (spawned + (uint32_t)k) % 4u;
            const uint32_t mode = sel == 0u ? 0u : (sel == 1u ? 1u : 5u);
            const uint64_t probe = mode == 1u ? (uint64_t)(uintptr_t)&g_test_pass : 0;
            if (process_spawn_user("soak", user_elf_start, size, mode, probe, NULL)) {
                spawned++;
            }
        }
        if (!wait_exit_records(rec + spawned, 100)) fails |= 1u << 0;
        mem_stats_t s;
        pmm_stats(&s);
        if (s.free_pages < min_free) min_free = s.free_pages;
        samples++;
        thread_sleep(1);
    }

    if (!wait_exit_records(rec + spawned, 500)) fails |= 1u << 1;
    wait_threads_idle();
    pmm_stats(&m1);
    if (m1.free_pages != m0.free_pages) fails |= 1u << 2;
    if (thread_user_irqs() <= irqs0) fails |= 1u << 3; /* ring-3 preemption happened */
    if (spawned < 20u) fails |= 1u << 4;
    if (process_exit_record_count() < rec + spawned) fails |= 1u << 1;

    char detail[200];
    if (fails == 0) {
        ksnprintf(detail, sizeof(detail),
                  "%u processes over %llu ms in %u samples (min live free %llu), ring-3 IRQs +%llu, free %llu -> %llu",
                  (unsigned)spawned, (unsigned long long)((timer_ticks() - start) * 10u),
                  (unsigned)samples, (unsigned long long)min_free,
                  (unsigned long long)(thread_user_irqs() - irqs0),
                  (unsigned long long)m0.free_pages, (unsigned long long)m1.free_pages);
    } else {
        ksnprintf(detail, sizeof(detail), "failure bitmask 0x%x (free %llu -> %llu)",
                  fails, (unsigned long long)m0.free_pages, (unsigned long long)m1.free_pages);
    }
    test_report(fails == 0, "concurrency soak", detail);
}

static uint8_t disk_pattern(uint64_t lba, uint64_t off)
{
    return (uint8_t)((lba * 37u + off) & 0xFFu);
}

static void test_storage(void)
{
    static uint8_t buf[BLOCK_MAX_SECTORS * 512] __attribute__((aligned(4096)));
    static uint8_t buf2[BLOCK_MAX_SECTORS * 512] __attribute__((aligned(4096)));
    unsigned fails = 0;

    block_device_t *dev = block_get(0);
    if (dev == NULL) {
        test_report(true, "block storage + virtio-blk", "no block device attached (skipped)");
        return;
    }
    if (dev->sector_size != 512 || dev->sector_count < 1024 || dev->read == NULL ||
        dev->write == NULL) {
        fails |= 1u << 0;
    }

    /* Valid read of sector 0: deterministic pattern written by make_disk.py. */
    if (block_read(dev, 0, 1, buf) != BLOCK_OK) {
        fails |= 1u << 1;
    } else {
        for (uint32_t i = 0; i < 512; i++) {
            if (buf[i] != disk_pattern(0, i)) {
                fails |= 1u << 1;
                break;
            }
        }
    }

    /* Multiple-sector read and pattern verification. */
    if (block_read(dev, 0, 8, buf) != BLOCK_OK) {
        fails |= 1u << 2;
    } else {
        for (uint64_t lba = 0; lba < 8; lba++) {
            for (uint32_t i = 0; i < 512; i++) {
                if (buf[lba * 512 + i] != disk_pattern(lba, i)) {
                    fails |= 1u << 2;
                    break;
                }
            }
        }
    }

    /* Write / read-back verification in the scratch area. */
    const uint64_t scratch = dev->sector_count - 64;
    for (uint32_t i = 0; i < 8 * 512; i++) {
        buf[i] = (uint8_t)(i * 7u + 3u);
    }
    if (block_write(dev, scratch, 8, buf) != BLOCK_OK) {
        fails |= 1u << 3;
    }
    memset(buf2, 0, 8 * 512);
    if (block_read(dev, scratch, 8, buf2) != BLOCK_OK ||
        memcmp(buf, buf2, 8 * 512) != 0) {
        fails |= 1u << 3;
    }

    /* Boundary sector: the very last one. */
    if (block_write(dev, dev->sector_count - 1, 1, buf) != BLOCK_OK ||
        block_read(dev, dev->sector_count - 1, 1, buf2) != BLOCK_OK ||
        memcmp(buf, buf2, 512) != 0) {
        fails |= 1u << 4;
    }

    /* Invalid ranges and lengths are rejected before reaching the device. */
    if (block_read(dev, dev->sector_count, 1, buf) == BLOCK_OK) fails |= 1u << 5;
    if (block_read(dev, dev->sector_count - 1, 2, buf) == BLOCK_OK) fails |= 1u << 5;
    if (block_read(dev, 0, 0, buf) == BLOCK_OK) fails |= 1u << 5;
    if (block_read(dev, 0, BLOCK_MAX_SECTORS + 1, buf) == BLOCK_OK) fails |= 1u << 5;
    if (block_read(dev, 0, 1, NULL) == BLOCK_OK) fails |= 1u << 5;
    if (block_read(dev, ~0ull, 2, buf) == BLOCK_OK) fails |= 1u << 5;

    /* Malformed requests must not touch the buffer. */
    memset(buf, 0x5A, 4096);
    (void)block_read(dev, dev->sector_count, 1, buf);
    (void)block_read(dev, 0, BLOCK_MAX_SECTORS + 1, buf);
    for (uint32_t i = 0; i < 4096; i++) {
        if (buf[i] != 0x5A) {
            fails |= 1u << 6;
            break;
        }
    }

    /* Repeated read/write cycles. */
    for (uint32_t iter = 0; iter < 10; iter++) {
        const uint64_t lba = scratch + 8 + iter * 4;
        for (uint32_t i = 0; i < 4 * 512; i++) {
            buf[i] = (uint8_t)(iter * 31u + i);
        }
        if (block_write(dev, lba, 4, buf) != BLOCK_OK) fails |= 1u << 7;
        memset(buf2, 0, 4 * 512);
        if (block_read(dev, lba, 4, buf2) != BLOCK_OK || memcmp(buf, buf2, 4 * 512) != 0) {
            fails |= 1u << 7;
        }
    }

    char detail[160];
    if (fails == 0) {
        ksnprintf(detail, sizeof(detail),
                  "%llu sectors, %llu requests, %llu bytes, %llu rejected; read/write/boundary/repeat verified",
                  (unsigned long long)dev->sector_count, (unsigned long long)block_requests(),
                  (unsigned long long)block_bytes(), (unsigned long long)block_rejected());
    } else {
        ksnprintf(detail, sizeof(detail), "failure bitmask 0x%x", fails);
    }
    test_report(fails == 0, "block storage + virtio-blk", detail);
}

#define FIXTURE_CASE_SECTORS 128

static void test_partition(void)
{
    unsigned fails = 0;
    partition_table_t table;

    block_device_t *gpt = block_get(1);
    block_device_t *mbr = block_get(2);
    block_device_t *vec = block_get(3);
    if (!gpt || !mbr || !vec) {
        test_report(false, "partition tables", "fixture disks are missing");
        return;
    }

    /* Valid GPT with three FAT partitions. */
    int rc = partition_scan(gpt, &table);
    if (rc != PART_OK) {
        fails |= 1u << 0;
    } else {
        if (table.scheme != PART_SCHEME_GPT) fails |= 1u << 1;
        if (table.count != 3) fails |= 1u << 2;
        if (!table.gpt_primary_ok || !table.gpt_backup_ok || table.gpt_inconsistent) fails |= 1u << 3;
        for (uint32_t i = 0; i < table.count; i++) {
            uint8_t bpb[512];
            if (block_read(&table.parts[i].dev, 0, 1, bpb) != BLOCK_OK ||
                bpb[510] != 0x55 || bpb[511] != 0xAA) {
                fails |= 1u << 4; /* bounded child reads the FAT BPB */
            }
        }
        /* Boundary enforcement on the first partition view. */
        uint8_t bpb[512];
        if (block_read(&table.parts[0].dev, table.parts[0].sector_count, 1, bpb) == BLOCK_OK) fails |= 1u << 5;
        if (block_read(&table.parts[0].dev, ~0ull, 1, bpb) == BLOCK_OK) fails |= 1u << 5;
        if (block_read(&table.parts[0].dev, table.parts[0].sector_count - 1, 1, bpb) != BLOCK_OK) fails |= 1u << 5;
    }

    /* Valid MBR with two partitions. */
    partition_table_t mt;
    rc = partition_scan(mbr, &mt);
    if (rc != PART_OK || mt.scheme != PART_SCHEME_MBR || mt.count != 2) {
        fails |= 1u << 6;
    }

    /* Corrupt vectors: fixed case indices, see tools/make_fs_images.py. */
    static const struct {
        uint32_t index;
        int expected;
    } cases[] = {
        { 0, PART_ERR_CRC },        /* both header CRCs corrupted  */
        { 1, PART_ERR_CRC },        /* both entry arrays corrupted  */
        { 2, PART_ERR_OVERLAP },
        { 3, PART_ERR_RANGE },
        { 4, PART_ERR_SIGNATURE },
        { 5, PART_ERR_RANGE },
        { 6, PART_ERR_OVERLAP },    /* MBR */
        { 7, PART_ERR_RANGE },      /* MBR */
        { 8, PART_ERR_SIGNATURE },  /* MBR */
    };
    for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        partition_t view;
        partition_view_init(&view, vec, (uint64_t)cases[i].index * FIXTURE_CASE_SECTORS,
                            FIXTURE_CASE_SECTORS);
        partition_table_t t;
        int got = partition_scan(&view.dev, &t);
        if (got != cases[i].expected) {
            fails |= 1u << 7;
        }
    }

    /* Primary GPT corrupt, backup valid: scan must succeed via the backup. */
    {
        partition_t view;
        partition_view_init(&view, vec, 12ull * FIXTURE_CASE_SECTORS, FIXTURE_CASE_SECTORS);
        partition_table_t t;
        if (partition_scan(&view.dev, &t) != PART_OK || t.gpt_primary_ok || !t.gpt_backup_ok) {
            fails |= 1u << 8;
        }
    }
    /* Primary and backup disagree: primary wins, inconsistency reported. */
    {
        partition_t view;
        partition_view_init(&view, vec, 13ull * FIXTURE_CASE_SECTORS, FIXTURE_CASE_SECTORS);
        partition_table_t t;
        if (partition_scan(&view.dev, &t) != PART_OK || !t.gpt_inconsistent) {
            fails |= 1u << 9;
        }
    }

    char detail[160];
    if (fails == 0) {
        ksnprintf(detail, sizeof(detail),
                  "GPT 3 partitions (primary+backup), MBR 2 partitions, bounded views enforced, 9 corrupt tables rejected, backup fallback and inconsistency detected");
    } else {
        ksnprintf(detail, sizeof(detail), "failure bitmask 0x%x (gpt %s)", fails,
                  partition_error_name(rc));
    }
    test_report(fails == 0, "partition tables (GPT/MBR)", detail);
}

static void fs_join(char *out, size_t cap, const char *root, const char *name)
{
    if (strcmp(root, "/") == 0) {
        ksnprintf(out, cap, "/%s", name);
    } else {
        ksnprintf(out, cap, "%s/%s", root, name);
    }
}

static int fs_read_file(const char *path, uint8_t *buf, size_t cap, size_t *out_len)
{
    vfs_file_t *file = NULL;
    int rc = vfs_open(path, &file);
    if (rc != VFS_OK) {
        return rc;
    }
    size_t total = 0;
    for (;;) {
        size_t done = 0;
        rc = vfs_read(file, buf + total, cap - total, &done);
        if (rc != VFS_OK) {
            vfs_close(file);
            return rc;
        }
        total += done;
        if (done == 0 || total >= cap) {
            break;
        }
    }
    vfs_close(file);
    *out_len = total;
    return VFS_OK;
}

static unsigned fat_check_tree(const char *root, int kind)
{
    unsigned fails = 0;
    uint8_t buf[8192];
    size_t len = 0;
    char path[128];
    char expect[32];

    /* 8.3 file. */
    ksnprintf(expect, sizeof(expect), "Hello from FAT%d!\n", kind);
    fs_join(path, sizeof(path), root, "HELLO.TXT");
    if (fs_read_file(path, buf, sizeof(buf), &len) != VFS_OK ||
        len != strlen(expect) || memcmp(buf, expect, len) != 0) {
        fails |= 1u << 0;
    }

    /* Nested directory. */
    ksnprintf(expect, sizeof(expect), "nested %d\n", kind);
    fs_join(path, sizeof(path), root, "DIR1");
    char nested[160];
    ksnprintf(nested, sizeof(nested), "%s/NESTED.TXT", path);
    if (fs_read_file(nested, buf, sizeof(buf), &len) != VFS_OK ||
        len != strlen(expect) || memcmp(buf, expect, len) != 0) {
        fails |= 1u << 1;
    }

    /* Empty file. */
    fs_join(path, sizeof(path), root, "EMPTY.TXT");
    if (fs_read_file(path, buf, sizeof(buf), &len) != VFS_OK || len != 0) {
        fails |= 1u << 2;
    }

    /* Long file name. */
    ksnprintf(expect, sizeof(expect), "long %d\n", kind);
    fs_join(path, sizeof(path), root, "A Long File Name.txt");
    if (fs_read_file(path, buf, sizeof(buf), &len) != VFS_OK ||
        len != strlen(expect) || memcmp(buf, expect, len) != 0) {
        fails |= 1u << 3;
    }

    /* Multi-cluster file with a deterministic pattern. */
    fs_join(path, sizeof(path), root, "BIG.BIN");
    if (fs_read_file(path, buf, sizeof(buf), &len) != VFS_OK || len != 5000) {
        fails |= 1u << 4;
    } else {
        for (size_t i = 0; i < len; i++) {
            if (buf[i] != (uint8_t)((i * 7 + 3) & 0xFF)) {
                fails |= 1u << 4;
                break;
            }
        }
    }

    /* Directory listing is bounded and reports entries. */
    uint32_t count = 0;
    while (count < 32) {
        char name[VFS_NAME_MAX];
        uint32_t mode = 0;
        uint64_t ino = 0;
        fs_join(path, sizeof(path), root, "");
        if (vfs_readdir(path, count, name, sizeof(name), &mode, &ino) != VFS_OK) {
            break;
        }
        count++;
    }
    if (count < 5) fails |= 1u << 5;

    /* Missing file. */
    fs_join(path, sizeof(path), root, "NO_SUCH_FILE.TXT");
    if (vfs_open(path, NULL) == VFS_OK) {
        fails |= 1u << 6;
    }
    return fails;
}

static int ensure_test_root(void)
{
    return rootfs_mount();
}

static void test_fs(void)
{
    unsigned fails = 0;
    partition_table_t gpt;
    vfs_stat_t st;

    if (partition_scan(block_get(1), &gpt) != PART_OK || gpt.count < 3) {
        test_report(false, "VFS + FAT12/16/32", "GPT fixture unusable");
        return;
    }

    /* Registration errors. */
    if (block_get(0) && vfs_mount(block_get(0), "/rawtest", "nofs") != VFS_ENOSYS) fails |= 1u << 0;
    /* Mounting the raw pattern disk must fail cleanly (invalid BPB). */
    if (block_get(0) && vfs_mount(block_get(0), "/raw", "fat") == VFS_OK) fails |= 1u << 0;

    if (ensure_test_root() != VFS_OK) {
        test_report(false, "VFS + FAT12/16/32", "cannot mount the FAT16 root");
        return;
    }
    if (vfs_mount(&gpt.parts[0].dev, "/f12", "fat") != VFS_OK) fails |= 1u << 1;
    if (vfs_mount(&gpt.parts[2].dev, "/mnt", "fat") != VFS_OK) fails |= 1u << 1;

    /* Root and metadata. */
    if (vfs_stat("/", &st) != VFS_OK || (st.mode & VFS_MODE_DIR) == 0) fails |= 1u << 2;
    if (vfs_stat("/HELLO.TXT", &st) != VFS_OK || (st.mode & VFS_MODE_FILE) == 0 || st.size != 18) {
        fails |= 1u << 2;
    }
    /* Case-insensitive lookup. */
    if (vfs_stat("/hello.txt", &st) != VFS_OK) fails |= 1u << 2;

    /* Invalid paths and missing entries. */
    if (vfs_stat("relative/path", &st) != VFS_EINVAL) fails |= 1u << 3;
    if (vfs_stat("", &st) != VFS_EINVAL) fails |= 1u << 3;
    if (vfs_stat("/does-not-exist", &st) != VFS_ENOENT) fails |= 1u << 3;
    if (vfs_stat("/HELLO.TXT/x", &st) != VFS_ENOTDIR) fails |= 1u << 3;

    /* File tree checks for all three FAT variants. */
    const unsigned tree_fails =
        fat_check_tree("/", 16) | (fat_check_tree("/f12", 12) << 4) | (fat_check_tree("/mnt", 32) << 8);
    if (tree_fails != 0) fails |= 1u << 4;

    /* Unmount safety: an open file blocks unmount, the root always does. */
    vfs_file_t *file = NULL;
    if (vfs_open("/mnt/HELLO.TXT", &file) != VFS_OK) fails |= 1u << 5;
    if (vfs_unmount("/mnt") != VFS_EBUSY) fails |= 1u << 5;
    if (file) vfs_close(file);
    if (vfs_unmount("/mnt") != VFS_OK) fails |= 1u << 5;
    if (vfs_unmount("/mnt") != VFS_ENOENT) fails |= 1u << 5;
    if (vfs_unmount("/") != VFS_EBUSY) fails |= 1u << 5;

    /* Malformed FAT images: cyclic chain, bad cluster, broken BPB. */
    block_device_t *vec = block_get(3);
    if (vec) {
        /* Case 9: cyclic chain */
        partition_t view;
        partition_view_init(&view, vec, 9ull * FIXTURE_CASE_SECTORS, FIXTURE_CASE_SECTORS);
        if (vfs_mount(&view.dev, "/bad", "fat") == VFS_OK) {
            uint8_t tmp[600];
            size_t got = 0;
            if (fs_read_file("/bad/CYCLE.TXT", tmp, sizeof(tmp), &got) == VFS_OK) fails |= 1u << 6;
            (void)vfs_unmount("/bad");
        } else {
            fails |= 1u << 6;
        }
        /* Case 10: out-of-range cluster */
        partition_view_init(&view, vec, 10ull * FIXTURE_CASE_SECTORS, FIXTURE_CASE_SECTORS);
        if (vfs_mount(&view.dev, "/bad", "fat") == VFS_OK) {
            uint8_t tmp[600];
            size_t got = 0;
            if (fs_read_file("/bad/BAD.TXT", tmp, sizeof(tmp), &got) == VFS_OK) fails |= 1u << 7;
            (void)vfs_unmount("/bad");
        } else {
            fails |= 1u << 7;
        }
        /* Case 11: malformed BPB must not mount */
        partition_view_init(&view, vec, 11ull * FIXTURE_CASE_SECTORS, FIXTURE_CASE_SECTORS);
        if (vfs_mount(&view.dev, "/bad", "fat") == VFS_OK) {
            fails |= 1u << 8;
            (void)vfs_unmount("/bad");
        }
    } else {
        fails |= 1u << 6;
    }

    /* Leave only the root mount: it can never be unmounted. */
    (void)vfs_unmount("/f12");
    if (vfs_mount_count() != 1) fails |= 1u << 9;

    char detail[180];
    if (fails == 0) {
        ksnprintf(detail, sizeof(detail),
                  "FAT12/16/32 mounted, 8.3 + LFN + nested + empty + multi-cluster reads, bad images rejected, unmount safe");
    } else {
        ksnprintf(detail, sizeof(detail), "failure bitmask 0x%x", fails);
    }
    test_report(fails == 0, "VFS + FAT12/16/32", detail);
}

static bool write_process_va(process_t *p, uint64_t va, const void *src, size_t len)
{
    page_flags_t f;
    if (!paging_query_in(p->pml4, va & ~(uint64_t)(PAGE_SIZE - 1u), &f)) {
        return false;
    }
    memcpy((void *)(uintptr_t)(f.phys + (va & (PAGE_SIZE - 1u))), src, len);
    return true;
}

static bool read_process_va(process_t *p, uint64_t va, void *dst, size_t len)
{
    page_flags_t f;
    if (!paging_query_in(p->pml4, va & ~(uint64_t)(PAGE_SIZE - 1u), &f)) {
        return false;
    }
    memcpy(dst, (const void *)(uintptr_t)(f.phys + (va & (PAGE_SIZE - 1u))), len);
    return true;
}

static void test_file_io(void)
{
    unsigned fails = 0;
    partition_table_t gpt;
    if (partition_scan(block_get(1), &gpt) != PART_OK || gpt.count < 3) {
        test_report(false, "file descriptors + file syscalls", "GPT fixture unusable");
        return;
    }
    if (vfs_mount_count() == 0) {
        if (ensure_test_root() != VFS_OK) {
            test_report(false, "file descriptors + file syscalls", "cannot mount the FAT16 root");
            return;
        }
    }

    /* VFS-level write / seek / read / extend / truncate. */
    vfs_file_t *f = NULL;
    if (vfs_open_flags("/IO.TXT", VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &f) != VFS_OK) {
        fails |= 1u << 0;
    } else {
        const char payload[] = "descriptor-io";
        size_t wrote = 0;
        size_t got = 0;
        char rb[32];
        if (vfs_write(f, payload, sizeof(payload) - 1, &wrote) != VFS_OK ||
            wrote != sizeof(payload) - 1) fails |= 1u << 0;
        if (vfs_seek(f, 0) != VFS_OK) fails |= 1u << 0;
        memset(rb, 0, sizeof(rb));
        if (vfs_read(f, rb, sizeof(rb), &got) != VFS_OK || got != sizeof(payload) - 1 ||
            memcmp(rb, payload, got) != 0) fails |= 1u << 0;
        if (vfs_write(f, "XYZ", 3, &wrote) != VFS_OK || wrote != 3) fails |= 1u << 0;
        vfs_close(f);
        vfs_stat_t st;
        if (vfs_stat("/IO.TXT", &st) != VFS_OK || st.size != sizeof(payload) - 1 + 3) {
            fails |= 1u << 0;
        }
    }
    if (vfs_open_flags("/IO.TXT", VFS_O_WRONLY | VFS_O_TRUNC, &f) != VFS_OK) {
        fails |= 1u << 1;
    } else {
        vfs_close(f);
        vfs_stat_t st;
        if (vfs_stat("/IO.TXT", &st) != VFS_OK || st.size != 0) fails |= 1u << 1;
    }

    /* File syscalls inside a private process address space. */
    process_t *p = process_create("file-test");
    if (!p || !process_map_page(p, PAGING_USER_BASE, PTE_WRITE | PTE_NX) ||
        !process_enter(p)) {
        fails |= 1u << 2;
    } else {
        const uint64_t path_va = PAGING_USER_BASE;
        const uint64_t data_va = PAGING_USER_BASE + 0x100;
        const uint64_t stat_va = PAGING_USER_BASE + 0x200;
        const uint64_t dir_va = PAGING_USER_BASE + 0x300;
        const char path[] = "/IO2.TXT";
        const char data[] = "syscall-io";
        write_process_va(p, path_va, path, sizeof(path));
        write_process_va(p, data_va, data, sizeof(data));

        int64_t fd = (int64_t)syscall_dispatch(SYS_OPEN, path_va,
                                               VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, 0, 0, 0, 0);
        if (fd < 3) fails |= 1u << 3;
        if (syscall_dispatch(SYS_WRITE, (uint64_t)fd, data_va, sizeof(data) - 1, 0, 0, 0) != sizeof(data) - 1) {
            fails |= 1u << 3;
        }
        if ((int64_t)syscall_dispatch(SYS_SEEK, (uint64_t)fd, 0, 0, 0, 0, 0) != 0) fails |= 1u << 3;
        char rback[32];
        memset(rback, 0, sizeof(rback));
        if (syscall_dispatch(SYS_READ, (uint64_t)fd, data_va + 0x80, sizeof(data) - 1, 0, 0, 0) != sizeof(data) - 1) {
            fails |= 1u << 3;
        }
        read_process_va(p, data_va + 0x80, rback, sizeof(data) - 1);
        if (memcmp(rback, data, sizeof(data) - 1) != 0) fails |= 1u << 3;
        if (syscall_dispatch(SYS_STAT, path_va, stat_va, 0, 0, 0, 0) != 0) {
            fails |= 1u << 3;
        } else {
            zx_stat_t st;
            read_process_va(p, stat_va, &st, sizeof(st));
            if (st.size != sizeof(data) - 1) fails |= 1u << 3;
        }
        if ((int64_t)syscall_dispatch(SYS_CLOSE, (uint64_t)fd, 0, 0, 0, 0, 0) != 0) fails |= 1u << 4;
        if ((int64_t)syscall_dispatch(SYS_CLOSE, (uint64_t)fd, 0, 0, 0, 0, 0) != ZX_ERR(ZX_EBADF)) fails |= 1u << 4;
        if ((int64_t)syscall_dispatch(SYS_READ, (uint64_t)fd, data_va, 4, 0, 0, 0) != ZX_ERR(ZX_EBADF)) fails |= 1u << 4;
        if ((int64_t)syscall_dispatch(SYS_OPEN, (uint64_t)(uintptr_t)&fails, 0, 0, 0, 0, 0) != ZX_ERR(ZX_EFAULT)) {
            fails |= 1u << 4;
        }
        if ((int64_t)syscall_dispatch(SYS_OPEN, path_va, 0x80000000u, 0, 0, 0, 0) != ZX_ERR(ZX_EINVAL)) {
            fails |= 1u << 4;
        }

        /* getdents on the root directory. */
        const char root_path[] = "/";
        write_process_va(p, path_va, root_path, sizeof(root_path));
        int64_t dirfd = (int64_t)syscall_dispatch(SYS_OPEN, path_va, VFS_O_RDONLY, 0, 0, 0, 0);
        if (dirfd < 3) {
            fails |= 1u << 5;
        } else {
            int64_t n = (int64_t)syscall_dispatch(SYS_GETDENTS, (uint64_t)dirfd, dir_va,
                                                 16 * sizeof(zx_dirent_t), 0, 0, 0);
            if (n < (int64_t)sizeof(zx_dirent_t)) fails |= 1u << 5;
            zx_dirent_t de;
            read_process_va(p, dir_va, &de, sizeof(de));
            if (de.name_len == 0 || de.name_len >= sizeof(de.name)) fails |= 1u << 5;
            (void)syscall_dispatch(SYS_CLOSE, (uint64_t)dirfd, 0, 0, 0, 0, 0);
        }

        /* unlink/rmdir through the syscall interface */
        write_process_va(p, path_va, "/IO2.TXT", 9);
        if ((int64_t)syscall_dispatch(SYS_UNLINK, path_va, 0, 0, 0, 0, 0) != 0) fails |= 1u << 16;
        if ((int64_t)syscall_dispatch(SYS_UNLINK, path_va, 0, 0, 0, 0, 0) != ZX_ERR(ZX_ENOENT)) fails |= 1u << 16;
        write_process_va(p, path_va, "/SYSDIR", 8);
        if ((int64_t)syscall_dispatch(SYS_MKDIR, path_va, 0, 0, 0, 0, 0) != 0) fails |= 1u << 17;
        if ((int64_t)syscall_dispatch(SYS_RMDIR, path_va, 0, 0, 0, 0, 0) != 0) fails |= 1u << 17;

        process_enter(process_kernel());
        process_exit(p);
    }

    /* Re-mount persistence through the block device (same boot). */
    if (vfs_mount(&gpt.parts[2].dev, "/mnt", "fat") != VFS_OK) {
        fails |= 1u << 11;
    } else {
        f = NULL;
        if (vfs_open_flags("/mnt/P.TXT", VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &f) != VFS_OK) {
            fails |= 1u << 6;
        } else {
            size_t wrote = 0;
            const char marker[] = "PERSIST-42";
            if (vfs_write(f, marker, sizeof(marker) - 1, &wrote) != VFS_OK ||
                wrote != sizeof(marker) - 1) fails |= 1u << 12;
            vfs_close(f);
        }
        if (vfs_unmount("/mnt") != VFS_OK) fails |= 1u << 13;
        if (vfs_mount(&gpt.parts[2].dev, "/mnt", "fat") != VFS_OK) {
            fails |= 1u << 14;
        } else {
            char buf[16] = { 0 };
            vfs_file_t *rf = NULL;
            if (vfs_open("/mnt/P.TXT", &rf) != VFS_OK) {
                fails |= 1u << 15;
            } else {
                size_t got = 0;
                if (vfs_read(rf, buf, sizeof(buf), &got) != VFS_OK || got != 10 ||
                    memcmp(buf, "PERSIST-42", 10) != 0) fails |= 1u << 15;
                vfs_close(rf);
            }
            (void)vfs_unmount("/mnt");
        }
    }

    (void)vfs_unmount("/");

    char detail[180];
    if (fails == 0) {
        ksnprintf(detail, sizeof(detail),
                  "fd table + open/read/write/seek/stat/close/getdents, truncate, extend, unmount-blocked, remount persistence");
    } else {
        ksnprintf(detail, sizeof(detail), "failure bitmask 0x%x", fails);
    }
    test_report(fails == 0, "file descriptors + file syscalls", detail);
}
static volatile uint32_t g_fd_owner_done;

static void fd_owner_worker(void *arg)
{
    process_t *p = (process_t *)arg;
    process_enter(p);
    vfs_file_t *f = NULL;
    if (vfs_open("/f12/HELLO.TXT", &f) == VFS_OK) {
        (void)fd_alloc(&p->fds, f);
        vfs_close(f); /* the descriptor keeps its own reference */
    }
    g_fd_owner_done = 1;
    thread_exit();
}

static void test_file_lifecycle(void)
{
    static uint8_t chunk[65536];
    static uint8_t back[65536];
    unsigned fails = 0;
    partition_table_t gpt;

    if (partition_scan(block_get(1), &gpt) != PART_OK || gpt.count < 3) {
        test_report(false, "file lifecycle + ENOSPC + fd limits", "GPT fixture unusable");
        return;
    }
    if (vfs_mount(&gpt.parts[0].dev, "/f12", "fat") != VFS_OK) {
        test_report(false, "file lifecycle + ENOSPC + fd limits", "cannot mount FAT12");
        return;
    }
    for (uint32_t i = 0; i < sizeof(chunk); i++) {
        chunk[i] = (uint8_t)(i * 13u + 7u);
    }

    /* Multi-cluster write, partial reads, extension, boundary and EOF reads,
     * truncation and rewrite. */
    vfs_file_t *f = NULL;
    if (vfs_open_flags("/f12/MULTI.BIN", VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &f) != VFS_OK) {
        fails |= 1u << 0;
    } else {
        size_t wrote = 0;
        size_t got = 0;
        size_t total = 0;
        if (vfs_write(f, chunk, 5000, &wrote) != VFS_OK || wrote != 5000) fails |= 1u << 0;
        if (vfs_seek(f, 0) != VFS_OK) fails |= 1u << 0;
        while (total < 5000) {
            if (vfs_read(f, back + total, 100, &got) != VFS_OK || got == 0) {
                fails |= 1u << 1;
                break;
            }
            total += got;
        }
        if (total != 5000 || memcmp(back, chunk, 5000) != 0) fails |= 1u << 1;

        if (vfs_seek(f, 5000) != VFS_OK) fails |= 1u << 2;
        if (vfs_write(f, chunk + 5000, 3000, &wrote) != VFS_OK || wrote != 3000) fails |= 1u << 2;
        vfs_stat_t st;
        if (vfs_stat("/f12/MULTI.BIN", &st) != VFS_OK || st.size != 8000) fails |= 1u << 2;

        if (vfs_seek(f, 508) != VFS_OK) fails |= 1u << 3;
        if (vfs_read(f, back, 8, &got) != VFS_OK || got != 8 || memcmp(back, chunk + 508, 8) != 0) {
            fails |= 1u << 3; /* read across a cluster boundary */
        }
        if (vfs_seek(f, 8000) != VFS_OK) fails |= 1u << 3;
        if (vfs_read(f, back, 16, &got) != VFS_OK || got != 0) fails |= 1u << 3; /* EOF */
        vfs_close(f);

        if (vfs_open_flags("/f12/MULTI.BIN", VFS_O_RDWR | VFS_O_TRUNC, &f) != VFS_OK) {
            fails |= 1u << 4;
        } else {
            if (vfs_write(f, chunk, 1000, &wrote) != VFS_OK || wrote != 1000) fails |= 1u << 4;
            if (vfs_seek(f, 0) != VFS_OK) fails |= 1u << 4;
            if (vfs_read(f, back, 1000, &got) != VFS_OK || got != 1000 ||
                memcmp(back, chunk, 1000) != 0) fails |= 1u << 4;
            vfs_close(f);
        }
    }

    /* Empty file. */
    if (vfs_open_flags("/f12/EMPTY2.TXT", VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &f) == VFS_OK) {
        size_t got = 123;
        if (vfs_read(f, back, 16, &got) != VFS_OK || got != 0) fails |= 1u << 5;
        vfs_close(f);
    } else {
        fails |= 1u << 5;
    }

    /* Fragmented reuse: A and B allocated, A released, C must reuse A. */
    static const char *const frag_names[3] = { "/f12/FRAG_A.BIN", "/f12/FRAG_B.BIN", "/f12/FRAG_C.BIN" };
    for (int i = 0; i < 3; i++) {
        if (vfs_open_flags(frag_names[i], VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &f) != VFS_OK) {
            fails |= 1u << 6;
            continue;
        }
        size_t wrote = 0;
        if (vfs_write(f, chunk, 2048, &wrote) != VFS_OK || wrote != 2048) fails |= 1u << 6;
        vfs_close(f);
    }
    if (vfs_open_flags("/f12/FRAG_A.BIN", VFS_O_WRONLY | VFS_O_TRUNC, &f) == VFS_OK) {
        vfs_close(f);
    } else {
        fails |= 1u << 6;
    }
    if (vfs_open_flags("/f12/FRAG_C.BIN", VFS_O_RDWR | VFS_O_TRUNC, &f) == VFS_OK) {
        size_t wrote = 0;
        if (vfs_write(f, chunk, 2048, &wrote) != VFS_OK || wrote != 2048) fails |= 1u << 6;
        vfs_close(f);
    } else {
        fails |= 1u << 6;
    }
    if (vfs_open("/f12/FRAG_B.BIN", &f) == VFS_OK) {
        size_t got = 0;
        if (vfs_read(f, back, 2048, &got) != VFS_OK || got != 2048 || memcmp(back, chunk, 2048) != 0) {
            fails |= 1u << 6;
        }
        vfs_close(f);
    } else {
        fails |= 1u << 6;
    }

    /* ENOSPC: fill the FAT12 partition, verify partial data, truncate, reuse. */
    if (vfs_open_flags("/f12/FILL.BIN", VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &f) != VFS_OK) {
        fails |= 1u << 7;
    } else {
        size_t total = 0;
        size_t wrote = 0;
        int rc = VFS_OK;
        while (total < 4u * 1024u * 1024u) {
            rc = vfs_write(f, chunk, 4096, &wrote);
            total += wrote;
            if (rc != VFS_OK || wrote < 4096) {
                break;
            }
        }
        if (rc != VFS_ENOSPC) fails |= 1u << 7;
        if (total == 0) fails |= 1u << 8;
        if (vfs_seek(f, 0) != VFS_OK) {
            fails |= 1u << 8;
        } else {
            size_t got = 0;
            if (vfs_read(f, back, 100, &got) != VFS_OK || got != 100 || memcmp(back, chunk, 100) != 0) {
                fails |= 1u << 8; /* earlier data preserved */
            }
        }
        vfs_close(f);
        if (vfs_open_flags("/f12/FILL.BIN", VFS_O_RDWR | VFS_O_TRUNC, &f) != VFS_OK) {
            fails |= 1u << 9;
        } else {
            size_t wrote2 = 0;
            size_t got2 = 0;
            if (vfs_write(f, chunk, 4096, &wrote2) != VFS_OK || wrote2 != 4096) fails |= 1u << 9;
            if (vfs_seek(f, 0) != VFS_OK) fails |= 1u << 9;
            if (vfs_read(f, back, 4096, &got2) != VFS_OK || got2 != 4096 ||
                memcmp(back, chunk, 4096) != 0) fails |= 1u << 9; /* clusters were released and reused */
            vfs_close(f);
        }
    }

    /* Descriptor exhaustion and lowest-slot reuse. */
    {
        uint32_t n = 0;
        while (n < FD_MAX) {
            vfs_file_t *nf = NULL;
            if (vfs_open("/f12/HELLO.TXT", &nf) != VFS_OK) {
                break;
            }
            int fd = fd_alloc(&process_kernel()->fds, nf);
            vfs_close(nf); /* the descriptor owns its own reference */
            if (fd < 0) {
                break;
            }
            n++;
        }
        if (n != FD_MAX - FD_FIRST) fails |= 1u << 10;
        vfs_file_t *extra = NULL;
        if (vfs_open("/f12/HELLO.TXT", &extra) == VFS_OK) {
            if (fd_alloc(&process_kernel()->fds, extra) != VFS_EMFILE) fails |= 1u << 10;
            vfs_close(extra);
        } else {
            fails |= 1u << 10;
        }
        if (fd_close(&process_kernel()->fds, FD_FIRST) != VFS_OK) fails |= 1u << 11;
        if (fd_close(&process_kernel()->fds, FD_FIRST) != VFS_EINVAL) fails |= 1u << 11;
        vfs_file_t *reuse = NULL;
        if (vfs_open("/f12/HELLO.TXT", &reuse) == VFS_OK) {
            int fd = fd_alloc(&process_kernel()->fds, reuse);
            vfs_close(reuse); /* the descriptor owns its own reference */
            if (fd != FD_FIRST) fails |= 1u << 11;
            if (fd >= 0) (void)fd_close(&process_kernel()->fds, (uint32_t)fd);
        } else {
            fails |= 1u << 11;
        }
        fd_close_all(&process_kernel()->fds);
        if (fd_open_count(&process_kernel()->fds) != 0) fails |= 1u << 11;
    }

    /* A dying process closes its descriptors and drops their references. */
    {
        wait_threads_idle();
        const uint32_t open0 = vfs_open_files();
        process_t *p = process_create("fd-owner");
        g_fd_owner_done = 0;
        if (!p || !thread_create("fd-owner-thread", fd_owner_worker, p)) {
            fails |= 1u << 12;
        } else {
            for (int i = 0; i < 200 && g_fd_owner_done == 0; i++) {
                thread_sleep(1);
            }
            wait_threads_idle();
            if (vfs_open_files() != open0) fails |= 1u << 12;
        }
    }

    (void)vfs_unmount("/f12");

    char detail[190];
    if (fails == 0) {
        ksnprintf(detail, sizeof(detail),
                  "multi-cluster write/extend/truncate, partial reads, cluster-boundary reads, ENOSPC + release/reuse, fd exhaustion + lowest-slot reuse, process fd cleanup");
    } else {
        ksnprintf(detail, sizeof(detail), "failure bitmask 0x%x", fails);
    }
    test_report(fails == 0, "file lifecycle + ENOSPC + fd limits", detail);
}
static int mock_flush_ok(block_device_t *dev)
{
    (void)dev;
    return BLOCK_OK;
}

static int mock_flush_fail(block_device_t *dev)
{
    (void)dev;
    return BLOCK_EIO;
}

static void test_flush(void)
{
    unsigned fails = 0;
    block_device_t *raw = block_get(0);
    if (!raw || !block_supports_flush(raw)) fails |= 1u << 0;

    if (block_flush(raw) != BLOCK_OK) fails |= 1u << 1;

    /* Unsupported device contract. */
    block_device_t fake;
    memset(&fake, 0, sizeof(fake));
    if (block_flush(&fake) != BLOCK_ENOTSUP) fails |= 1u << 2;
    fake.flush = mock_flush_ok;
    fake.supports_flush = false;
    if (block_flush(&fake) != BLOCK_ENOTSUP) fails |= 1u << 2;

    /* Backend error propagation. */
    fake.supports_flush = true;
    if (block_flush(&fake) != BLOCK_OK) fails |= 1u << 3;
    fake.flush = mock_flush_fail;
    if (block_flush(&fake) != BLOCK_EIO) fails |= 1u << 3;

    /* Injected completion error on the real virtio device. */
    virtio_blk_test_flush_error(0, true);
    if (block_flush(raw) != BLOCK_EIO) fails |= 1u << 4;
    virtio_blk_test_flush_error(0, false);
    if (block_flush(raw) != BLOCK_OK) fails |= 1u << 4;

    /* FAT ordering: create+write and truncate each end with a flush. */
    partition_table_t gpt;
    if (partition_scan(block_get(1), &gpt) != PART_OK) {
        fails |= 1u << 5;
    } else {
        if (vfs_mount_count() == 0) {
            if (ensure_test_root() != VFS_OK) fails |= 1u << 5;
        }
        block_device_t *fsdev = rootfs_device();
        vfs_file_t *f = NULL;
        uint64_t before = fsdev->flush_count;
        if (vfs_open_flags("/ORDER.TXT", VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &f) != VFS_OK) {
            fails |= 1u << 5;
        } else {
            size_t wrote = 0;
            if (vfs_write(f, "ordered", 7, &wrote) != VFS_OK) fails |= 1u << 5;
            vfs_close(f);
            if (fsdev->flush_count <= before) fails |= 1u << 6;
            if (!fsdev->last_was_flush) fails |= 1u << 6;
        }

        before = fsdev->flush_count;
        if (vfs_open_flags("/ORDER.TXT", VFS_O_WRONLY | VFS_O_TRUNC, &f) != VFS_OK) {
            fails |= 1u << 7;
        } else {
            vfs_close(f);
            if (fsdev->flush_count <= before) fails |= 1u << 7;
            if (!fsdev->last_was_flush) fails |= 1u << 7;
        }
    }

    /* Timeout injection resets and disables the device, so it runs last. */
    virtio_blk_test_flush_timeout(0, true);
    int rc = block_flush(raw);
    virtio_blk_test_flush_timeout(0, false);
    if (rc != BLOCK_ETIMEDOUT) fails |= 1u << 8;
    if (virtio_blk_present(0)) fails |= 1u << 8;
    if (block_flush(raw) == BLOCK_OK) fails |= 1u << 8;

    char detail[180];
    if (fails == 0) {
        ksnprintf(detail, sizeof(detail),
                  "FLUSH negotiated, real flush ok, unsupported rejected, backend + injected errors propagated, FAT ordering flushed, timeout handled");
    } else {
        ksnprintf(detail, sizeof(detail), "failure bitmask 0x%x", fails);
    }
    test_report(fails == 0, "block flush + write ordering", detail);
}
static void test_mkdir(void)
{
    unsigned fails = 0;
    partition_table_t gpt;
    vfs_stat_t st;
    vfs_file_t *f = NULL;
    char path[64];

    if (partition_scan(block_get(1), &gpt) != PART_OK || gpt.count < 3) {
        test_report(false, "directories (mkdir + extension)", "GPT fixture unusable");
        return;
    }
    if (vfs_mount_count() == 0 && ensure_test_root() != VFS_OK) {
        test_report(false, "directories (mkdir + extension)", "cannot mount FAT16 root");
        return;
    }

    /* Create, nest, resolve. */
    if (vfs_mkdir("/NEWDIR", VFS_MODE_DIR) != VFS_OK) fails |= 1u << 0;
    if (vfs_mkdir("/NEWDIR/SUB1", VFS_MODE_DIR) != VFS_OK) fails |= 1u << 0;
    if (vfs_mkdir("/NEWDIR/SUB1/SUB2", VFS_MODE_DIR) != VFS_OK) fails |= 1u << 0;
    if (vfs_stat("/NEWDIR", &st) != VFS_OK || (st.mode & VFS_MODE_DIR) == 0) fails |= 1u << 1;
    if (vfs_stat("/NEWDIR/SUB1/SUB2", &st) != VFS_OK) fails |= 1u << 1;

    /* A file inside the nested directory. */
    if (vfs_open_flags("/NEWDIR/SUB1/SUB2/IN.TXT", VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &f) != VFS_OK) {
        fails |= 1u << 2;
    } else {
        size_t wrote = 0;
        size_t got = 0;
        char rb[16] = { 0 };
        if (vfs_write(f, "nested", 6, &wrote) != VFS_OK) fails |= 1u << 2;
        if (vfs_seek(f, 0) != VFS_OK) fails |= 1u << 2;
        if (vfs_read(f, rb, sizeof(rb), &got) != VFS_OK || got != 6 || memcmp(rb, "nested", 6) != 0) {
            fails |= 1u << 2;
        }
        vfs_close(f);
    }

    /* Enumeration sees the new entry. */
    bool saw_sub = false;
    for (uint32_t i = 0; i < 64; i++) {
        char name[VFS_NAME_MAX];
        uint32_t mode = 0;
        uint64_t ino = 0;
        if (vfs_readdir("/NEWDIR", i, name, sizeof(name), &mode, &ino) != VFS_OK) break;
        if (strcasecmp(name, "SUB1") == 0) saw_sub = true;
    }
    if (!saw_sub) fails |= 1u << 3;


    /* Duplicates, invalid targets, invalid paths. */
    if (vfs_mkdir("/NEWDIR", VFS_MODE_DIR) != VFS_EEXIST) fails |= 1u << 4;
    if (vfs_mkdir("/HELLO.TXT", VFS_MODE_DIR) != VFS_EEXIST) fails |= 1u << 4;
    if (vfs_mkdir("/HELLO.TXT/X", VFS_MODE_DIR) != VFS_ENOTDIR) fails |= 1u << 4;
    if (vfs_mkdir("relative", VFS_MODE_DIR) != VFS_EINVAL) fails |= 1u << 4;
    if (vfs_mkdir("/NO/SUCH/PARENT", VFS_MODE_DIR) != VFS_ENOENT) fails |= 1u << 4;
    if (vfs_mkdir("/A_VERY_LONG_DIRECTORY_NAME", VFS_MODE_DIR) != VFS_OK) fails |= 1u << 4; /* LFN creation */
    if (vfs_rmdir("/A_VERY_LONG_DIRECTORY_NAME") != VFS_OK) fails |= 1u << 4;

    /* Extension: a fresh cluster-backed directory has 14 usable entries. */
    if (vfs_mkdir("/EXT", VFS_MODE_DIR) != VFS_OK) fails |= 1u << 5;
    for (uint32_t i = 0; i < 20; i++) {
        ksnprintf(path, sizeof(path), "/EXT/F%02u.TXT", (unsigned)i);
        f = NULL;
        if (vfs_open_flags(path, VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &f) != VFS_OK) {
            fails |= 1u << 5;
            continue;
        }
        size_t wrote = 0;
        if (vfs_write(f, &i, sizeof(i), &wrote) != VFS_OK) fails |= 1u << 5;
        vfs_close(f);
    }
    for (uint32_t i = 0; i < 20; i++) {
        ksnprintf(path, sizeof(path), "/EXT/F%02u.TXT", (unsigned)i);
        f = NULL;
        if (vfs_open(path, &f) != VFS_OK) {
            fails |= 1u << 6;
            continue;
        }
        uint32_t val = 0xFFFFFFFFu;
        size_t got = 0;
        if (vfs_read(f, &val, sizeof(val), &got) != VFS_OK || got != sizeof(val) || val != i) {
            fails |= 1u << 6;
        }
        vfs_close(f);
    }


    /* FAT32 root directory extension (the root is cluster-backed). */
    if (vfs_mount(&gpt.parts[2].dev, "/mnt", "fat") != VFS_OK) {
        fails |= 1u << 7;
    } else {
        for (uint32_t i = 0; i < 20; i++) {
            ksnprintf(path, sizeof(path), "/mnt/R%02u.TXT", (unsigned)i);
            f = NULL;
            if (vfs_open_flags(path, VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &f) != VFS_OK) {
                fails |= 1u << 7;
                continue;
            }
            vfs_close(f);
        }
        for (uint32_t i = 0; i < 20; i++) {
            ksnprintf(path, sizeof(path), "/mnt/R%02u.TXT", (unsigned)i);
            if (vfs_stat(path, &st) != VFS_OK) fails |= 1u << 7;
        }
        (void)vfs_unmount("/mnt");
    }


    /* Small FAT12 fixture: 16-entry fixed root + cluster exhaustion. */
    if (block_get(3) == NULL) {
        fails |= 1u << 8;
    } else {
        partition_t view;
        partition_view_init(&view, block_get(3), 14ull * FIXTURE_CASE_SECTORS, FIXTURE_CASE_SECTORS);
        if (vfs_mount(&view.dev, "/small", "fat") != VFS_OK) {
            fails |= 1u << 8;
        } else {
            if (vfs_mkdir("/small/SUB", VFS_MODE_DIR) != VFS_OK) fails |= 1u << 8;

            /* Exhaust the data area first (the root still has free slots),
             * then mkdir in a subdirectory must fail and leave nothing. */
            static uint8_t pattern[4096];
            memset(pattern, 0x66, sizeof(pattern));
            f = NULL;
            if (vfs_open_flags("/small/FILL.BIN", VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &f) == VFS_OK) {
                /* One sector at a time: the final failed write allocates
                 * nothing, so the filesystem is genuinely full afterwards. */
                size_t wrote = 0;
                int rc = VFS_OK;
                uint64_t total = 0;
                while (total < 512u * 1024u) {
                    rc = vfs_write(f, pattern, 512, &wrote);
                    total += wrote;
                    if (rc != VFS_OK) break;
                }
                vfs_close(f);
                if (rc != VFS_ENOSPC || wrote != 0) fails |= 1u << 10;
            } else {
                fails |= 1u << 10;
            }
            if (vfs_mkdir("/small/SUB/D1", VFS_MODE_DIR) != VFS_ENOSPC) fails |= 1u << 11;
            if (vfs_stat("/small/SUB/D1", &st) != VFS_ENOENT) fails |= 1u << 11;

            /* Free the filler: the same mkdir must now succeed. */
            f = NULL;
            if (vfs_open_flags("/small/FILL.BIN", VFS_O_WRONLY | VFS_O_TRUNC, &f) == VFS_OK) {
                vfs_close(f);
            } else {
                fails |= 1u << 12;
            }
            if (vfs_mkdir("/small/SUB/D1", VFS_MODE_DIR) != VFS_OK) fails |= 1u << 12;

            /* Now fill the fixed root: it must refuse to grow. */
            for (int i = 0; i < 4; i++) {
                ksnprintf(path, sizeof(path), "/small/A%d.TXT", i);
                f = NULL;
                if (vfs_open_flags(path, VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &f) == VFS_OK) {
                    vfs_close(f);
                }
            }
            if (vfs_mkdir("/small/TOOMANY", VFS_MODE_DIR) != VFS_ENOSPC) fails |= 1u << 9;
            if (vfs_stat("/small/SUB", &st) != VFS_OK) fails |= 1u << 9;
            if (vfs_stat("/small/F00.TXT", &st) != VFS_OK) fails |= 1u << 9;
            if (vfs_stat("/small/TOOMANY", &st) != VFS_ENOENT) fails |= 1u << 9;
            (void)vfs_unmount("/small");
        }
    }

    /* Durability ordering: a mkdir ends with a flush when supported. */
    if (block_supports_flush(rootfs_device())) {
        const uint64_t before = rootfs_device()->flush_count;
        if (vfs_mkdir("/FLUSHCHK", VFS_MODE_DIR) == VFS_OK) {
            if (rootfs_device()->flush_count <= before || !rootfs_device()->last_was_flush) {
                fails |= 1u << 13;
            }
        } else {
            fails |= 1u << 13;
        }
    }

    char detail[190];
    if (fails == 0) {
        ksnprintf(detail, sizeof(detail),
                  "mkdir + nested resolve, enumeration, duplicates rejected, FAT16/FAT32 extension verified, fixed-root + cluster ENOSPC with rollback and reuse, flush ordered");
    } else {
        ksnprintf(detail, sizeof(detail), "failure bitmask 0x%x", fails);
    }
    test_report(fails == 0, "directories (mkdir + extension)", detail);
}
static void test_unlink(void)
{
    static uint8_t data[5000];
    static uint8_t rb[5000];
    unsigned fails = 0;
    partition_table_t gpt;
    vfs_stat_t st;
    vfs_file_t *f = NULL;

    if (partition_scan(block_get(1), &gpt) != PART_OK || gpt.count < 3) {
        test_report(false, "unlink + rmdir", "GPT fixture unusable");
        return;
    }
    if (vfs_mount_count() == 0 && ensure_test_root() != VFS_OK) {
        test_report(false, "unlink + rmdir", "cannot mount FAT16 root");
        return;
    }

    /* Ordinary file. */
    if (vfs_open_flags("/DEL.TXT", VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &f) != VFS_OK) {
        fails |= 1u << 0;
    } else {
        size_t wrote = 0;
        if (vfs_write(f, "delete me", 9, &wrote) != VFS_OK) fails |= 1u << 0;
        vfs_close(f);
    }
    if (vfs_unlink("/DEL.TXT") != VFS_OK) fails |= 1u << 0;
    if (vfs_stat("/DEL.TXT", &st) != VFS_ENOENT) fails |= 1u << 0;
    if (vfs_unlink("/DEL.TXT") != VFS_ENOENT) fails |= 1u << 0;

    /* Empty file. */
    if (vfs_open_flags("/EMPTYDEL.TXT", VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &f) != VFS_OK) {
        fails |= 1u << 1;
    } else {
        vfs_close(f);
    }
    if (vfs_unlink("/EMPTYDEL.TXT") != VFS_OK) fails |= 1u << 1;

    /* Multi-cluster file, then reuse its clusters. */
    for (uint32_t i = 0; i < sizeof(data); i++) {
        data[i] = (uint8_t)(i * 11u + 5u);
    }
    if (vfs_open_flags("/MULTIDEL.BIN", VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &f) != VFS_OK) {
        fails |= 1u << 2;
    } else {
        size_t wrote = 0;
        if (vfs_write(f, data, sizeof(data), &wrote) != VFS_OK || wrote != sizeof(data)) fails |= 1u << 2;
        vfs_close(f);
    }
    if (vfs_unlink("/MULTIDEL.BIN") != VFS_OK) fails |= 1u << 2;
    if (vfs_open_flags("/REUSE.BIN", VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &f) != VFS_OK) {
        fails |= 1u << 2;
    } else {
        size_t wrote = 0;
        size_t got = 0;
        if (vfs_write(f, data, sizeof(data), &wrote) != VFS_OK || wrote != sizeof(data)) fails |= 1u << 2;
        if (vfs_seek(f, 0) != VFS_OK) fails |= 1u << 2;
        if (vfs_read(f, rb, sizeof(rb), &got) != VFS_OK || got != sizeof(rb) ||
            memcmp(data, rb, sizeof(data)) != 0) fails |= 1u << 2;
        vfs_close(f);
    }
    if (vfs_unlink("/REUSE.BIN") != VFS_OK) fails |= 1u << 2;

    /* Fragmented reuse: A and B allocated, A deleted, C reuses A, B intact. */
    static const char *const frag[3] = { "/FRAGD_A.BIN", "/FRAGD_B.BIN", "/FRAGD_C.BIN" };
    for (int i = 0; i < 3; i++) {
        if (vfs_open_flags(frag[i], VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &f) != VFS_OK) {
            fails |= 1u << 3;
            continue;
        }
        size_t wrote = 0;
        if (vfs_write(f, data, 2048, &wrote) != VFS_OK) fails |= 1u << 3;
        vfs_close(f);
    }
    if (vfs_unlink(frag[0]) != VFS_OK) fails |= 1u << 3;
    if (vfs_open_flags(frag[2], VFS_O_RDWR | VFS_O_TRUNC, &f) == VFS_OK) {
        size_t wrote = 0;
        if (vfs_write(f, data + 2048, 2048, &wrote) != VFS_OK) fails |= 1u << 3;
        vfs_close(f);
    } else {
        fails |= 1u << 3;
    }
    for (int i = 1; i < 3; i++) {
        if (vfs_open(frag[i], &f) != VFS_OK) {
            fails |= 1u << 3;
            continue;
        }
        size_t got = 0;
        const uint8_t *expect = i == 1 ? data : data + 2048;
        if (vfs_read(f, rb, 2048, &got) != VFS_OK || got != 2048 || memcmp(rb, expect, 2048) != 0) {
            fails |= 1u << 3;
        }
        vfs_close(f);
        (void)vfs_unlink(frag[i]);
    }

    /* Directories: empty removal, non-empty rejection, then cleanup. */
    if (vfs_mkdir("/UD", VFS_MODE_DIR) != VFS_OK) fails |= 1u << 4;
    if (vfs_rmdir("/UD") != VFS_OK) fails |= 1u << 4;
    if (vfs_rmdir("/UD") != VFS_ENOENT) fails |= 1u << 4;

    if (vfs_mkdir("/UD2", VFS_MODE_DIR) != VFS_OK) fails |= 1u << 5;
    if (vfs_open_flags("/UD2/X.TXT", VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &f) == VFS_OK) {
        vfs_close(f);
    } else {
        fails |= 1u << 5;
    }
    if (vfs_rmdir("/UD2") != VFS_ENOTEMPTY) fails |= 1u << 5;
    if (vfs_unlink("/UD2/X.TXT") != VFS_OK) fails |= 1u << 5;
    if (vfs_rmdir("/UD2") != VFS_OK) fails |= 1u << 5;

    /* Type mismatches and the root. */
    if (vfs_mkdir("/UD3", VFS_MODE_DIR) != VFS_OK) fails |= 1u << 6;
    if (vfs_unlink("/UD3") != VFS_EINVAL) fails |= 1u << 6;
    if (vfs_rmdir("/UD3") != VFS_OK) fails |= 1u << 6;
    if (vfs_open_flags("/UD4.TXT", VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &f) == VFS_OK) {
        vfs_close(f);
    } else {
        fails |= 1u << 6;
    }
    if (vfs_rmdir("/UD4.TXT") != VFS_EINVAL) fails |= 1u << 6;
    if (vfs_unlink("/UD4.TXT") != VFS_OK) fails |= 1u << 6;
    if (vfs_rmdir("/") != VFS_EBUSY) fails |= 1u << 6;
    if (vfs_unlink("/") != VFS_EBUSY) fails |= 1u << 6;

    /* Open files are never deleted underneath their descriptors. */
    if (vfs_open_flags("/OPEN.TXT", VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &f) != VFS_OK) {
        fails |= 1u << 7;
    } else {
        if (vfs_unlink("/OPEN.TXT") != VFS_EBUSY) fails |= 1u << 7;
        vfs_close(f);
        if (vfs_unlink("/OPEN.TXT") != VFS_OK) fails |= 1u << 7;
    }

    /* A corrupted (cyclic) chain is refused instead of released. */
    if (block_get(3) == NULL) {
        fails |= 1u << 8;
    } else {
        partition_t view;
        partition_view_init(&view, block_get(3), 9ull * FIXTURE_CASE_SECTORS, FIXTURE_CASE_SECTORS);
        if (vfs_mount(&view.dev, "/bad", "fat") != VFS_OK) {
            fails |= 1u << 8;
        } else {
            if (vfs_unlink("/bad/CYCLE.TXT") != VFS_EIO) fails |= 1u << 8;
            (void)vfs_unmount("/bad");
        }
    }

    /* FAT12 and FAT32 basic deletion. */
    int m12 = vfs_mount(&gpt.parts[0].dev, "/f12", "fat");
    if (m12 == VFS_OK) {
        if (vfs_open_flags("/f12/D12.TXT", VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &f) == VFS_OK) {
            vfs_close(f);
        } else {
            fails |= 1u << 12;
        }
        if (vfs_unlink("/f12/D12.TXT") != VFS_OK) fails |= 1u << 13;
        (void)vfs_unmount("/f12");
    } else {
        fails |= 1u << 9;
    }
    int m32 = vfs_mount(&gpt.parts[2].dev, "/mnt", "fat");
    if (m32 == VFS_OK) {
        if (vfs_open_flags("/mnt/D32.TXT", VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &f) == VFS_OK) {
            vfs_close(f);
        } else {
            fails |= 1u << 14;
        }
        if (vfs_unlink("/mnt/D32.TXT") != VFS_OK) fails |= 1u << 15;
        (void)vfs_unmount("/mnt");
    } else {
        fails |= 1u << 9;
    }

    /* Flush ordering, then an injected flush failure (reported, not hidden). */
    if (block_supports_flush(rootfs_device())) {
        if (vfs_open_flags("/FL.TXT", VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &f) == VFS_OK) {
            vfs_close(f);
            const uint64_t before = rootfs_device()->flush_count;
            if (vfs_unlink("/FL.TXT") == VFS_OK) {
                if (rootfs_device()->flush_count <= before || !rootfs_device()->last_was_flush) {
                    fails |= 1u << 10;
                }
            } else {
                fails |= 1u << 10;
            }
        } else {
            fails |= 1u << 10;
        }

        if (vfs_open_flags("/FLERR.TXT", VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &f) == VFS_OK) {
            vfs_close(f);
            virtio_blk_test_flush_error(1, true);
            const int rc = vfs_unlink("/FLERR.TXT");
            virtio_blk_test_flush_error(1, false);
            if (rc != VFS_EIO) fails |= 1u << 11;
            if (vfs_stat("/FLERR.TXT", &st) == VFS_OK) {
                (void)vfs_unlink("/FLERR.TXT");
            }
        } else {
            fails |= 1u << 11;
        }
    }

    char detail[200];
    if (fails == 0) {
        ksnprintf(detail, sizeof(detail),
                  "file/empty/multi-cluster/fragmented deletion, cluster reuse, dir removal + non-empty rejection, open-file protection, cyclic chain refused, FAT12/16/32, flush ordering + injected failure");
    } else {
        ksnprintf(detail, sizeof(detail), "failure bitmask 0x%x", fails);
    }
    test_report(fails == 0, "unlink + rmdir", detail);
}
static bool fat_dir_dotdot(block_device_t *dev, uint32_t cluster, uint32_t *parent_out)
{
    uint8_t bpb[512];
    if (block_read(dev, 0, 1, bpb) != BLOCK_OK) return false;
    uint32_t bps = bpb[11] | (bpb[12] << 8);
    uint32_t spc = bpb[13];
    uint32_t res = bpb[14] | (bpb[15] << 8);
    uint32_t nf = bpb[16];
    uint32_t root = bpb[17] | (bpb[18] << 8);
    uint32_t fatsz = bpb[22] | (bpb[23] << 8);
    if (fatsz == 0) fatsz = bpb[36] | (bpb[37] << 8) | (bpb[38] << 16) | (bpb[39] << 24);
    if (bps != 512 || spc == 0) return false;
    uint32_t rootsec = (root * 32 + bps - 1) / bps;
    uint64_t data = (uint64_t)res + (uint64_t)nf * fatsz + rootsec;
    uint64_t sector = data + (uint64_t)(cluster - 2) * spc;
    uint8_t buf[512];
    if (block_read(dev, sector, 1, buf) != BLOCK_OK) return false;
    for (uint32_t off = 0; off + 32 <= 512; off += 32) {
        if (buf[off] == 0) break;
        if (buf[off] == '.' && buf[off + 1] == '.' && buf[off + 2] == ' ') {
            uint32_t lo = buf[off + 26] | (buf[off + 27] << 8);
            uint32_t hi = (bpb[22] == 0 && bpb[23] == 0) ? (buf[off + 20] | (buf[off + 21] << 8)) : 0;
            *parent_out = lo | (hi << 16);
            return true;
        }
    }
    return false;
}

static void test_rename(void)
{
    static uint8_t data[3000];
    unsigned fails = 0;
    partition_table_t gpt;
    vfs_stat_t st;
    vfs_file_t *f = NULL;

    for (uint32_t i = 0; i < sizeof(data); i++) data[i] = (uint8_t)(i * 5u + 9u);
    if (partition_scan(block_get(1), &gpt) != PART_OK || gpt.count < 3) {
        test_report(false, "rename (file + directory)", "GPT fixture unusable");
        return;
    }
    if (vfs_mount_count() == 0 && ensure_test_root() != VFS_OK) {
        test_report(false, "rename (file + directory)", "cannot mount FAT16 root");
        return;
    }

    /* File rename in the same directory, contents preserved. */
    if (vfs_open_flags("/REN1.TXT", VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &f) == VFS_OK) {
        size_t w = 0;
        vfs_write(f, "rename-content", 14, &w);
        vfs_close(f);
    } else fails |= 1u << 0;
    if (vfs_rename("/REN1.TXT", "/REN2.TXT") != VFS_OK) fails |= 1u << 0;
    if (vfs_stat("/REN1.TXT", &st) != VFS_ENOENT) fails |= 1u << 0;
    if (vfs_open("/REN2.TXT", &f) == VFS_OK) {
        size_t got = 0;
        char buf[32] = { 0 };
        if (vfs_read(f, buf, sizeof(buf), &got) != VFS_OK || got != 14 ||
            memcmp(buf, "rename-content", 14) != 0) fails |= 1u << 0;
        vfs_close(f);
    } else fails |= 1u << 0;

    /* Directory rename in the same directory. */
    if (vfs_mkdir("/RDIR1", VFS_MODE_DIR) != VFS_OK) fails |= 1u << 1;
    if (vfs_open_flags("/RDIR1/A.TXT", VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &f) == VFS_OK) {
        vfs_close(f);
    } else fails |= 1u << 1;
    if (vfs_rename("/RDIR1", "/RDIR2") != VFS_OK) fails |= 1u << 1;
    if (vfs_stat("/RDIR1", &st) != VFS_ENOENT) fails |= 1u << 1;
    if (vfs_stat("/RDIR2/A.TXT", &st) != VFS_OK) fails |= 1u << 1;

    /* Move a file into another directory. */
    if (vfs_mkdir("/MDIR", VFS_MODE_DIR) != VFS_OK) fails |= 1u << 2;
    if (vfs_rename("/REN2.TXT", "/MDIR/REN3.TXT") != VFS_OK) fails |= 1u << 2;
    if (vfs_stat("/REN2.TXT", &st) != VFS_ENOENT) fails |= 1u << 2;
    if (vfs_stat("/MDIR/REN3.TXT", &st) != VFS_OK || st.size != 14) fails |= 1u << 2;

    /* Move a directory with contents and verify the ".." entry structurally. */
    if (vfs_mkdir("/MDIR2", VFS_MODE_DIR) != VFS_OK) fails |= 1u << 3;
    if (vfs_rename("/RDIR2", "/MDIR2/RDIR3") != VFS_OK) fails |= 1u << 3;
    if (vfs_stat("/MDIR2/RDIR3/A.TXT", &st) != VFS_OK) fails |= 1u << 3;
    vfs_stat_t st_dir, st_parent;
    if (vfs_stat("/MDIR2/RDIR3", &st_dir) != VFS_OK || vfs_stat("/MDIR2", &st_parent) != VFS_OK) {
        fails |= 1u << 3;
    } else {
        uint32_t parent = 0;
        if (!fat_dir_dotdot(rootfs_device(), (uint32_t)st_dir.ino, &parent) ||
            parent != (uint32_t)st_parent.ino) fails |= 1u << 3;
    }

    /* An open file survives rename: the descriptor keeps working. */
    if (vfs_open("/MDIR/REN3.TXT", &f) == VFS_OK) {
        if (vfs_rename("/MDIR/REN3.TXT", "/MDIR/REN4.TXT") != VFS_OK) fails |= 1u << 4;
        size_t got = 0;
        char buf[32] = { 0 };
        if (vfs_read(f, buf, sizeof(buf), &got) != VFS_OK || got != 14 ||
            memcmp(buf, "rename-content", 14) != 0) fails |= 1u << 4;
        vfs_close(f);
    } else fails |= 1u << 4;

    /* Error handling. */
    if (vfs_rename("/MISSING.TXT", "/X.TXT") != VFS_ENOENT) fails |= 1u << 5;
    if (vfs_rename("/MDIR/REN4.TXT", "/NO/SUCH/DIR/X.TXT") != VFS_ENOENT) fails |= 1u << 5;
    if (vfs_rename("/MDIR/REN4.TXT", "/HELLO.TXT") != VFS_EEXIST) fails |= 1u << 5;
    if (vfs_rename("relative", "/X.TXT") != VFS_EINVAL) fails |= 1u << 5;
    if (vfs_rename("/", "/ROOT2") != VFS_EBUSY) fails |= 1u << 5;

    /* Ancestry: into itself and into a descendant. */
    if (vfs_mkdir("/MDIR2/RDIR3/SUB", VFS_MODE_DIR) != VFS_OK) fails |= 1u << 6;
    if (vfs_rename("/MDIR2", "/MDIR2/INSIDE") != VFS_EINVAL) fails |= 1u << 6;
    if (vfs_rename("/MDIR2", "/MDIR2/RDIR3/SUB/INNER") != VFS_EINVAL) fails |= 1u << 6;

    /* Multi-cluster file rename keeps its chain and contents. */
    if (vfs_open_flags("/RENBIG.BIN", VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &f) == VFS_OK) {
        size_t w = 0;
        if (vfs_write(f, data, sizeof(data), &w) != VFS_OK || w != sizeof(data)) fails |= 1u << 7;
        vfs_close(f);
    } else fails |= 1u << 7;
    if (vfs_rename("/RENBIG.BIN", "/MDIR/RENBIG2.BIN") != VFS_OK) fails |= 1u << 7;
    if (vfs_open("/MDIR/RENBIG2.BIN", &f) == VFS_OK) {
        static uint8_t rb[3000];
        size_t got = 0;
        if (vfs_read(f, rb, sizeof(rb), &got) != VFS_OK || got != sizeof(data) ||
            memcmp(rb, data, sizeof(data)) != 0) fails |= 1u << 7;
        vfs_close(f);
    } else fails |= 1u << 7;

    /* Mount point is protected. */
    if (vfs_mount(&gpt.parts[2].dev, "/mnt", "fat") == VFS_OK) {
        if (vfs_rename("/mnt", "/mnt2") != VFS_EBUSY) fails |= 1u << 8;
        (void)vfs_unmount("/mnt");
    } else fails |= 1u << 8;

    /* FAT12 and FAT32 basic rename. */
    if (vfs_mount(&gpt.parts[0].dev, "/f12", "fat") == VFS_OK) {
        vfs_file_t *ff = NULL;
        if (vfs_open_flags("/f12/RN12.TXT", VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &ff) == VFS_OK) {
            vfs_close(ff);
        } else fails |= 1u << 9;
        if (vfs_rename("/f12/RN12.TXT", "/f12/RN12B.TXT") != VFS_OK) fails |= 1u << 9;
        (void)vfs_unmount("/f12");
    } else fails |= 1u << 9;
    if (vfs_mount(&gpt.parts[2].dev, "/mnt", "fat") == VFS_OK) {
        vfs_file_t *ff = NULL;
        if (vfs_open_flags("/mnt/RN32.TXT", VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &ff) == VFS_OK) {
            vfs_close(ff);
        } else fails |= 1u << 9;
        if (vfs_rename("/mnt/RN32.TXT", "/mnt/RN32B.TXT") != VFS_OK) fails |= 1u << 9;
        (void)vfs_unmount("/mnt");
    } else fails |= 1u << 9;

    /* Injected flush failure is reported, never hidden. */
    if (vfs_open_flags("/FLR.TXT", VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &f) == VFS_OK) {
        vfs_close(f);
        virtio_blk_test_flush_error(1, true);
        const int rc = vfs_rename("/FLR.TXT", "/FLR2.TXT");
        virtio_blk_test_flush_error(1, false);
        if (rc != VFS_EIO) fails |= 1u << 10;
        if (vfs_stat("/FLR.TXT", &st) == VFS_OK) (void)vfs_unlink("/FLR.TXT");
        if (vfs_stat("/FLR2.TXT", &st) == VFS_OK) (void)vfs_unlink("/FLR2.TXT");
    } else fails |= 1u << 10;

    char detail[210];
    if (fails == 0) {
        ksnprintf(detail, sizeof(detail),
                  "same-dir file/dir rename, cross-dir file/dir moves, dotdot verified, open file survived, errors rejected, FAT12/16/32, flush failure reported");
    } else {
        ksnprintf(detail, sizeof(detail), "failure bitmask 0x%x", fails);
    }
    test_report(fails == 0, "rename (file + directory)", detail);
}
static void test_truncate(void)
{
    static uint8_t data[5000];
    static uint8_t rb[5000];
    unsigned fails = 0;
    partition_table_t gpt;
    vfs_stat_t st;
    vfs_file_t *f = NULL;

    for (uint32_t i = 0; i < sizeof(data); i++) data[i] = (uint8_t)(i * 3u + 1u);
    if (partition_scan(block_get(1), &gpt) != PART_OK || gpt.count < 3) {
        test_report(false, "arbitrary truncation", "GPT fixture unusable");
        return;
    }
    if (vfs_mount_count() == 0 && ensure_test_root() != VFS_OK) {
        test_report(false, "arbitrary truncation", "cannot mount FAT16 root");
        return;
    }

    if (vfs_open_flags("/TRUNC.BIN", VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &f) == VFS_OK) {
        size_t w = 0;
        if (vfs_write(f, data, sizeof(data), &w) != VFS_OK || w != sizeof(data)) fails |= 1u << 0;
        vfs_close(f);
    } else {
        fails |= 1u << 0;
    }

    /* Shrink: retained data and size metadata. */
    if (vfs_truncate("/TRUNC.BIN", 2000) != VFS_OK) fails |= 1u << 1;
    if (vfs_stat("/TRUNC.BIN", &st) != VFS_OK || st.size != 2000) fails |= 1u << 1;
    if (vfs_open("/TRUNC.BIN", &f) == VFS_OK) {
        size_t got = 0;
        if (vfs_read(f, rb, sizeof(rb), &got) != VFS_OK || got != 2000 || memcmp(rb, data, 2000) != 0) {
            fails |= 1u << 1;
        }
        if (vfs_read(f, rb, sizeof(rb), &got) != VFS_OK || got != 0) fails |= 1u << 1;
        vfs_close(f);
    } else {
        fails |= 1u << 1;
    }

    /* Grow: the new range is zero-filled. */
    if (vfs_truncate("/TRUNC.BIN", 3000) != VFS_OK) fails |= 1u << 2;
    if (vfs_stat("/TRUNC.BIN", &st) != VFS_OK || st.size != 3000) fails |= 1u << 2;
    if (vfs_open("/TRUNC.BIN", &f) == VFS_OK) {
        size_t got = 0;
        memset(rb, 0xAA, sizeof(rb));
        if (vfs_read(f, rb, sizeof(rb), &got) != VFS_OK || got != 3000) {
            fails |= 1u << 2;
        } else {
            if (memcmp(rb, data, 2000) != 0) fails |= 1u << 2;
            for (uint32_t i = 2000; i < 3000; i++) {
                if (rb[i] != 0) {
                    fails |= 1u << 2;
                    break;
                }
            }
        }
        vfs_close(f);
    } else {
        fails |= 1u << 2;
    }

    /* Cluster boundary, then zero. */
    if (vfs_truncate("/TRUNC.BIN", 512) != VFS_OK) fails |= 1u << 3;
    if (vfs_stat("/TRUNC.BIN", &st) != VFS_OK || st.size != 512) fails |= 1u << 3;
    if (vfs_truncate("/TRUNC.BIN", 0) != VFS_OK) fails |= 1u << 3;
    if (vfs_stat("/TRUNC.BIN", &st) != VFS_OK || st.size != 0) fails |= 1u << 3;
    if (vfs_open("/TRUNC.BIN", &f) == VFS_OK) {
        size_t got = 1;
        if (vfs_read(f, rb, 16, &got) != VFS_OK || got != 0) fails |= 1u << 3;
        vfs_close(f);
    } else {
        fails |= 1u << 3;
    }

    /* Regrow from zero: all zeros. */
    if (vfs_truncate("/TRUNC.BIN", 100) != VFS_OK) fails |= 1u << 4;
    if (vfs_open("/TRUNC.BIN", &f) == VFS_OK) {
        size_t got = 0;
        memset(rb, 0x55, 16);
        if (vfs_read(f, rb, 16, &got) != VFS_OK || got != 16) fails |= 1u << 4;
        for (int i = 0; i < 16; i++) {
            if (rb[i] != 0) fails |= 1u << 4;
        }
        vfs_close(f);
    } else {
        fails |= 1u << 4;
    }

    /* Released clusters are reusable. */
    if (vfs_open_flags("/AFTER.BIN", VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &f) == VFS_OK) {
        size_t w = 0;
        if (vfs_write(f, data, sizeof(data), &w) != VFS_OK || w != sizeof(data)) fails |= 1u << 5;
        vfs_close(f);
        if (vfs_truncate("/AFTER.BIN", 1000) != VFS_OK) fails |= 1u << 5;
        if (vfs_open("/AFTER.BIN", &f) == VFS_OK) {
            size_t got = 0;
            if (vfs_read(f, rb, sizeof(rb), &got) != VFS_OK || got != 1000 || memcmp(rb, data, 1000) != 0) {
                fails |= 1u << 5;
            }
            vfs_close(f);
        } else {
            fails |= 1u << 5;
        }
        (void)vfs_unlink("/AFTER.BIN");
    } else {
        fails |= 1u << 5;
    }

    /* Invalid targets. */
    if (vfs_truncate("/", 0) != VFS_EINVAL) fails |= 1u << 6;
    if (vfs_truncate("/MISSING.BIN", 0) != VFS_ENOENT) fails |= 1u << 6;
    (void)vfs_unlink("/TRUNC.BIN");

    char detail[160];
    if (fails == 0) {
        ksnprintf(detail, sizeof(detail),
                  "shrink keeps prefix + size, grow zero-fills, boundary and zero, regrow, clusters reused, invalid targets rejected");
    } else {
        ksnprintf(detail, sizeof(detail), "failure bitmask 0x%x", fails);
    }
    test_report(fails == 0, "arbitrary truncation", detail);
}
static void test_lfn(void)
{
    unsigned fails = 0;
    partition_table_t gpt;
    vfs_stat_t st;
    vfs_file_t *f = NULL;
    uint8_t rb[64];
    size_t got = 0;
    char name[VFS_NAME_MAX];

    if (partition_scan(block_get(1), &gpt) != PART_OK || gpt.count < 3) {
        test_report(false, "long file names (write path)", "GPT fixture unusable");
        return;
    }
    if (vfs_mount_count() == 0 && ensure_test_root() != VFS_OK) {
        test_report(false, "long file names (write path)", "cannot mount FAT16 root");
        return;
    }

    /* Create, stat and read an LFN file. */
    const char *lfn = "/A Long Name For LFN.txt";
    if (vfs_open_flags(lfn, VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &f) == VFS_OK) {
        size_t w = 0;
        vfs_write(f, "lfn-data", 8, &w);
        vfs_close(f);
    } else {
        fails |= 1u << 0;
    }
    if (vfs_stat(lfn, &st) != VFS_OK || st.size != 8) fails |= 1u << 0;
    if (fs_read_file(lfn, rb, sizeof(rb), &got) != VFS_OK || got != 8 || memcmp(rb, "lfn-data", 8) != 0) {
        fails |= 1u << 0;
    }

    /* LFN directory with an LFN file inside. */
    if (vfs_mkdir("/Long Directory Name", VFS_MODE_DIR) != VFS_OK) fails |= 1u << 1;
    if (vfs_open_flags("/Long Directory Name/Inner File.txt", VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &f) == VFS_OK) {
        size_t w = 0;
        vfs_write(f, "nested-lfn", 10, &w);
        vfs_close(f);
    } else {
        fails |= 1u << 1;
    }
    if (fs_read_file("/Long Directory Name/Inner File.txt", rb, sizeof(rb), &got) != VFS_OK ||
        got != 10 || memcmp(rb, "nested-lfn", 10) != 0) fails |= 1u << 1;

    /* Rename LFN -> LFN -> 8.3. */
    if (vfs_rename(lfn, "/Renamed Long Name.txt") != VFS_OK) fails |= 1u << 2;
    if (vfs_stat(lfn, &st) != VFS_ENOENT) fails |= 1u << 2;
    if (fs_read_file("/Renamed Long Name.txt", rb, sizeof(rb), &got) != VFS_OK ||
        got != 8 || memcmp(rb, "lfn-data", 8) != 0) fails |= 1u << 2;
    if (vfs_rename("/Renamed Long Name.txt", "/SHORT.TXT") != VFS_OK) fails |= 1u << 2;
    if (fs_read_file("/SHORT.TXT", rb, sizeof(rb), &got) != VFS_OK ||
        got != 8 || memcmp(rb, "lfn-data", 8) != 0) fails |= 1u << 2;

    /* Deleting LFN entries must leave the directory fully readable. */
    if (vfs_unlink("/SHORT.TXT") != VFS_OK) fails |= 1u << 3;
    if (vfs_open_flags("/Delete Long Name.txt", VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &f) == VFS_OK) {
        vfs_close(f);
    } else {
        fails |= 1u << 3;
    }
    if (vfs_unlink("/Delete Long Name.txt") != VFS_OK) fails |= 1u << 3;
    uint32_t count = 0;
    uint32_t mode = 0;
    uint64_t ino = 0;
    while (count < 128 &&
           vfs_readdir("/", count, name, sizeof(name), &mode, &ino) == VFS_OK) {
        count++;
    }
    if (count == 0) fails |= 1u << 3;
    if (vfs_stat("/HELLO.TXT", &st) != VFS_OK) fails |= 1u << 3; /* still resolvable */

    /* LFN directory rename. */
    if (vfs_rename("/Long Directory Name", "/Moved Long Dir") != VFS_OK) fails |= 1u << 4;
    if (fs_read_file("/Moved Long Dir/Inner File.txt", rb, sizeof(rb), &got) != VFS_OK) {
        fails |= 1u << 4;
    }

    /* Malformed LFN sequence (bad checksum) is rejected, not misread. */
    if (block_get(3) != NULL) {
        partition_t view;
        partition_view_init(&view, block_get(3), 15ull * FIXTURE_CASE_SECTORS, FIXTURE_CASE_SECTORS);
        if (vfs_mount(&view.dev, "/badlfn", "fat") == VFS_OK) {
            int rc = vfs_readdir("/badlfn", 0, name, sizeof(name), &mode, &ino);
            if (rc == VFS_OK) fails |= 1u << 5;
            (void)vfs_unmount("/badlfn");
        } else {
            fails |= 1u << 5;
        }
    } else {
        fails |= 1u << 5;
    }

    char detail[180];
    if (fails == 0) {
        ksnprintf(detail, sizeof(detail),
                  "LFN create/stat/read, LFN dir + nested file, LFN rename to LFN and 8.3, LFN delete keeps the directory readable, malformed LFN rejected");
    } else {
        ksnprintf(detail, sizeof(detail), "failure bitmask 0x%x", fails);
    }
    test_report(fails == 0, "long file names (write path)", detail);
}
static void test_fsck(void)
{
    unsigned fails = 0;
    partition_table_t gpt;
    vfs_fsck_t r;

    if (partition_scan(block_get(1), &gpt) != PART_OK || gpt.count < 3) {
        test_report(false, "filesystem integrity checker", "GPT fixture unusable");
        return;
    }
    if (vfs_mount_count() == 0 && ensure_test_root() != VFS_OK) {
        test_report(false, "filesystem integrity checker", "cannot mount FAT16 root");
        return;
    }

    /* A healthy FAT16 and FAT32 volume must be clean. */
    if (vfs_fsck("/", &r) != VFS_OK || !r.clean || r.files == 0 || r.dirs == 0 ||
        r.orphan_clusters != 0 || r.cross_linked != 0 || r.fat_mismatches != 0 ||
        r.used_clusters == 0 || r.free_clusters == 0) {
        fails |= 1u << 0;
    }
    if (vfs_mount(&gpt.parts[2].dev, "/mnt", "fat") == VFS_OK) {
        if (vfs_fsck("/mnt", &r) != VFS_OK || !r.clean) fails |= 1u << 1;
        (void)vfs_unmount("/mnt");
    } else {
        fails |= 1u << 1;
    }

    block_device_t *vec = block_get(3);
    if (vec == NULL) {
        fails |= 1u << 2;
    } else {
        struct { uint32_t index; uint32_t bit; int field; } cases[] = {
            { 16, 2, 0 }, /* orphan  */
            { 17, 3, 1 }, /* cross   */
            { 18, 4, 2 }, /* mismatch*/
            { 9,  5, 3 }, /* cycle   */
        };
        for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
            partition_t view;
            partition_view_init(&view, vec, (uint64_t)cases[i].index * FIXTURE_CASE_SECTORS,
                                FIXTURE_CASE_SECTORS);
            if (vfs_mount(&view.dev, "/bad", "fat") != VFS_OK) {
                fails |= 1u << cases[i].bit;
                continue;
            }
            if (vfs_fsck("/bad", &r) != VFS_OK || r.clean) {
                fails |= 1u << cases[i].bit;
            }
            if (cases[i].field == 0 && r.orphan_clusters == 0) fails |= 1u << cases[i].bit;
            if (cases[i].field == 1 && r.cross_linked == 0) fails |= 1u << cases[i].bit;
            if (cases[i].field == 2 && r.fat_mismatches == 0) fails |= 1u << cases[i].bit;
            if (cases[i].field == 3 && r.invalid_entries == 0 && r.cross_linked == 0) fails |= 1u << cases[i].bit;
            (void)vfs_unmount("/bad");
        }

        /* Detection must not modify the volume. */
        partition_t view;
        partition_view_init(&view, vec, 18ull * FIXTURE_CASE_SECTORS, FIXTURE_CASE_SECTORS);
        uint8_t before[512];
        uint8_t after[512];
        (void)block_read(&view.dev, 3, 1, before);
        if (vfs_mount(&view.dev, "/bad", "fat") == VFS_OK) {
            (void)vfs_fsck("/bad", &r);
            (void)vfs_unmount("/bad");
        }
        (void)block_read(&view.dev, 3, 1, after);
        if (memcmp(before, after, 512) != 0) fails |= 1u << 6;
    }

    char detail[180];
    if (fails == 0) {
        ksnprintf(detail, sizeof(detail),
                  "clean FAT16/FAT32 reported clean; orphan, cross-link, FAT-copy mismatch and cycle detected; volume unmodified");
    } else {
        ksnprintf(detail, sizeof(detail), "failure bitmask 0x%x", fails);
    }
    test_report(fails == 0, "filesystem integrity checker", detail);
}
static void test_vfs_hardening(void)
{
    unsigned fails = 0;
    partition_table_t gpt;
    vfs_stat_t st;
    vfs_file_t *f = NULL;
    mem_stats_t m0, m1;

    if (partition_scan(block_get(1), &gpt) != PART_OK || gpt.count < 3) {
        test_report(false, "VFS hardening", "GPT fixture unusable");
        return;
    }
    if (vfs_mount_count() == 0 && ensure_test_root() != VFS_OK) {
        test_report(false, "VFS hardening", "cannot mount FAT16 root");
        return;
    }

    /* Duplicate creation is rejected instead of shadowing the entry. */
    if (vfs_open_flags("/DUP.TXT", VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &f) == VFS_OK) {
        vfs_close(f);
    } else {
        fails |= 1u << 0;
    }
    if (vfs_create("/DUP.TXT", VFS_MODE_FILE) != VFS_EEXIST) fails |= 1u << 0;
    if (vfs_open("/DUP.TXT", &f) == VFS_OK) {
        vfs_close(f);
    } else {
        fails |= 1u << 0;
    }
    (void)vfs_unlink("/DUP.TXT");

    /* An open directory blocks unmount. */
    if (vfs_mount(&gpt.parts[2].dev, "/mnt", "fat") != VFS_OK) fails |= 1u << 1;
    if (vfs_open("/mnt/DIR1", &f) != VFS_OK) fails |= 1u << 1;
    if (vfs_unmount("/mnt") != VFS_EBUSY) fails |= 1u << 1;
    if (f) vfs_close(f);
    if (vfs_unmount("/mnt") != VFS_OK) fails |= 1u << 1;

    /* Mount/lookup/open/unmount must not leak heap objects. */
    wait_threads_idle();
    pmm_stats(&m0);
    for (int i = 0; i < 10; i++) {
        if (vfs_mount(&gpt.parts[2].dev, "/mnt", "fat") != VFS_OK) {
            fails |= 1u << 2;
            break;
        }
        if (vfs_stat("/mnt/DIR1/NESTED.TXT", &st) != VFS_OK) fails |= 1u << 2;
        if (vfs_open("/mnt/HELLO.TXT", &f) == VFS_OK) vfs_close(f); else fails |= 1u << 2;
        if (vfs_unmount("/mnt") != VFS_OK) {
            fails |= 1u << 2;
            break;
        }
    }
    pmm_stats(&m1);
    if (m1.heap_live_allocs != m0.heap_live_allocs) fails |= 1u << 3;

    /* Basic argument validation. */
    if (vfs_stat(NULL, &st) != VFS_EINVAL) fails |= 1u << 4;
    if (vfs_open("/", &f) == VFS_OK && vfs_read(f, &st, 1, (size_t *)&m0) == VFS_EINVAL) {
        /* reading a directory through the file interface is rejected */
        vfs_close(f);
    } else {
        fails |= 1u << 4;
    }

    char detail[180];
    if (fails == 0) {
        ksnprintf(detail, sizeof(detail),
                  "duplicate create rejected, open directory blocks unmount, 10 mount cycles leak no heap objects, invalid args rejected");
    } else {
        ksnprintf(detail, sizeof(detail), "failure bitmask 0x%x (heap %llu -> %llu)", fails,
                  (unsigned long long)m0.heap_live_allocs, (unsigned long long)m1.heap_live_allocs);
    }
    test_report(fails == 0, "VFS hardening", detail);
}
static void test_fs_stress(void)
{
    static uint8_t data[3000];
    static uint8_t rb[3000];
    unsigned fails = 0;
    partition_table_t gpt;
    vfs_stat_t st;
    vfs_fsck_t chk;
    vfs_file_t *f = NULL;
    mem_stats_t m0, m1;

    if (partition_scan(block_get(1), &gpt) != PART_OK || gpt.count < 3) {
        test_report(false, "filesystem stress + integrity", "GPT fixture unusable");
        return;
    }
    if (vfs_mount_count() == 0 && ensure_test_root() != VFS_OK) {
        test_report(false, "filesystem stress + integrity", "cannot mount FAT16 root");
        return;
    }

    wait_threads_idle();
    pmm_stats(&m0);
    for (uint32_t i = 0; i < 30; i++) {
        const size_t sz = (i * 317u) % sizeof(data);
        for (uint32_t k = 0; k < sz; k++) {
            data[k] = (uint8_t)(i * 13u + k);
        }
        char name[32];
        char name2[32];
        ksnprintf(name, sizeof(name), "/S%02u.TXT", (unsigned)i);
        if (vfs_open_flags(name, VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &f) != VFS_OK) {
            fails |= 1u << 0;
            continue;
        }
        size_t w = 0;
        if (sz && vfs_write(f, data, sz, &w) != VFS_OK) fails |= 1u << 0;
        vfs_close(f);

        if (vfs_stat(name, &st) != VFS_OK || st.size != sz) fails |= 1u << 1;
        if (sz) {
            size_t got = 0;
            if (fs_read_file(name, rb, sizeof(rb), &got) != VFS_OK || got != sz ||
                memcmp(rb, data, sz) != 0) fails |= 1u << 2;
        }

        ksnprintf(name2, sizeof(name2), "/R%02u.TXT", (unsigned)i);
        if (vfs_rename(name, name2) != VFS_OK) fails |= 1u << 3;
        if (vfs_truncate(name2, sz / 2) != VFS_OK) fails |= 1u << 4;
        if (vfs_stat(name2, &st) != VFS_OK || st.size != sz / 2) fails |= 1u << 4;
        if (vfs_unlink(name2) != VFS_OK) fails |= 1u << 5;

        if ((i % 5) == 0) {
            ksnprintf(name, sizeof(name), "/D%02u", (unsigned)i);
            if (vfs_mkdir(name, VFS_MODE_DIR) != VFS_OK) fails |= 1u << 6;
            if (vfs_rmdir(name) != VFS_OK) fails |= 1u << 6;
        }
    }
    pmm_stats(&m1);
    if (m1.heap_live_allocs != m0.heap_live_allocs) fails |= 1u << 7;
    /* No cluster or directory-entry leaks are allowed after the cycles. */
    if (vfs_fsck("/", &chk) != VFS_OK || !chk.clean) fails |= 1u << 8;

    char detail[190];
    if (fails == 0) {
        ksnprintf(detail, sizeof(detail),
                  "30 mixed create/write/read/rename/truncate/delete cycles (+dirs), heap flat, fsck clean (no cluster leaks)");
    } else {
        ksnprintf(detail, sizeof(detail), "failure bitmask 0x%x", fails);
    }
    test_report(fails == 0, "filesystem stress + integrity", detail);
}
static void test_vfs_exec(void)
{
    unsigned fails = 0;
    partition_table_t gpt;
    vfs_file_t *f = NULL;
    mem_stats_t m0, m1;

    if (partition_scan(block_get(1), &gpt) != PART_OK || gpt.count < 3) {
        test_report(false, "ELF execution from VFS", "GPT fixture unusable");
        return;
    }
    if (vfs_mount_count() == 0 && ensure_test_root() != VFS_OK) {
        test_report(false, "ELF execution from VFS", "cannot mount FAT16 root");
        return;
    }

    wait_threads_idle();
    pmm_stats(&m0);

    /* A real ELF64 file on FAT executes in ring 3 (mode 5 exits immediately). */
    uint32_t rec = process_exit_record_count();
    if (process_spawn_path("/HELLO.ELF", "vfs-exec", 5, 0, NULL) != VFS_OK) fails |= 1u << 0;
    if (!wait_exit_records(rec + 1, 300) || !record_is_normal(process_exit_record(rec))) {
        fails |= 1u << 0;
    }

    /* Missing file. */
    if (process_spawn_path("/MISSING.ELF", "x", 0, 0, NULL) != VFS_ENOENT) fails |= 1u << 1;

    /* Empty file. */
    if (vfs_open_flags("/EMPTY.ELF", VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &f) == VFS_OK) {
        vfs_close(f);
    }
    if (process_spawn_path("/EMPTY.ELF", "x", 0, 0, NULL) != VFS_ENOEXEC) fails |= 1u << 2;

    /* Garbage header. */
    static const uint8_t garbage[64] = { 0x7F, 'E', 'L', 'F', 1, 2, 3, 4 };
    if (vfs_open_flags("/BAD.ELF", VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &f) == VFS_OK) {
        size_t w = 0;
        vfs_write(f, garbage, sizeof(garbage), &w);
        vfs_close(f);
    }
    if (process_spawn_path("/BAD.ELF", "x", 0, 0, NULL) != VFS_ENOEXEC) fails |= 1u << 3;

    /* Truncated but valid-prefix ELF. */
    uint8_t head[512];
    size_t hlen = 0;
    if (vfs_open("/HELLO.ELF", &f) == VFS_OK) {
        vfs_read(f, head, sizeof(head), &hlen);
        vfs_close(f);
    }
    if (vfs_open_flags("/TRUNC.ELF", VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &f) == VFS_OK) {
        size_t w = 0;
        vfs_write(f, head, hlen, &w);
        vfs_close(f);
    }
    if (process_spawn_path("/TRUNC.ELF", "x", 0, 0, NULL) != VFS_ENOEXEC) fails |= 1u << 4;

    /* Invalid entry point (patched e_entry = 0). */
    {
        vfs_file_t *src = NULL;
        if (vfs_open("/HELLO.ELF", &src) == VFS_OK) {
            size_t size = (size_t)src->dentry->inode->size;
            uint8_t *img = (uint8_t *)kmalloc(size);
            size_t total = 0;
            if (img) {
                while (total < size) {
                    size_t got = 0;
                    if (vfs_read(src, img + total, size - total, &got) != VFS_OK || got == 0) break;
                    total += got;
                }
            }
            vfs_close(src);
            if (img && total == size) {
                memset(img + 24, 0, 8);
                if (vfs_open_flags("/BADENTRY.ELF", VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &f) == VFS_OK) {
                    size_t w = 0;
                    vfs_write(f, img, size, &w);
                    vfs_close(f);
                }
                if (process_spawn_path("/BADENTRY.ELF", "x", 0, 0, NULL) != VFS_ENOEXEC) fails |= 1u << 5;
            } else {
                fails |= 1u << 5;
            }
            kfree(img);
        } else {
            fails |= 1u << 5;
        }
    }

    /* Directory is not executable. */
    if (process_spawn_path("/DIR1", "x", 0, 0, NULL) != VFS_EINVAL) fails |= 1u << 6;

    /* Size bound: 5 x 64 KiB exceeds the 256 KiB executable limit. */
    {
        static uint8_t chunk[65536];
        memset(chunk, 0x90, sizeof(chunk));
        if (vfs_open_flags("/HUGE.ELF", VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC, &f) == VFS_OK) {
            size_t w = 0;
            for (int i = 0; i < 5; i++) {
                vfs_write(f, chunk, sizeof(chunk), &w);
            }
            vfs_close(f);
        }
        if (process_spawn_path("/HUGE.ELF", "x", 0, 0, NULL) != VFS_ENOMEM) fails |= 1u << 7;
        (void)vfs_unlink("/HUGE.ELF");
    }

    /* Repeated failures must not leak pages or processes. */
    const uint64_t free_before = m0.free_pages;
    for (int i = 0; i < 10; i++) {
        (void)process_spawn_path("/BAD.ELF", "x", 0, 0, NULL);
        (void)process_spawn_path("/TRUNC.ELF", "x", 0, 0, NULL);
    }
    wait_threads_idle();
    pmm_stats(&m1);
    if (free_before - m1.free_pages > 4) fails |= 1u << 8;
    if (process_count() != 1) fails |= 1u << 8;
    if (vfs_open_files() != 0) fails |= 1u << 8;

    (void)vfs_unlink("/EMPTY.ELF");
    (void)vfs_unlink("/BAD.ELF");
    (void)vfs_unlink("/TRUNC.ELF");
    (void)vfs_unlink("/BADENTRY.ELF");

    char detail[190];
    if (fails == 0) {
        ksnprintf(detail, sizeof(detail),
                  "ELF64 from FAT ran in ring 3 (%llu free pages before, %llu after 20 failed loads), missing/empty/garbage/truncated/bad-entry/directory/oversize rejected",
                  (unsigned long long)free_before, (unsigned long long)m1.free_pages);
    } else {
        ksnprintf(detail, sizeof(detail), "failure bitmask 0x%x", fails);
    }
    test_report(fails == 0, "ELF execution from VFS", detail);
}
static uint32_t newest_child(uint32_t parent_pid)
{
    uint32_t best = 0;
    for (uint32_t i = 1; i < PROCESS_MAX; i++) {
        const process_t *c = process_at(i);
        if (c->state != PROCESS_UNUSED && c->parent_pid == parent_pid && c->pid > best) {
            best = c->pid;
        }
    }
    return best;
}

static void test_process_lifecycle(void)
{
    const size_t elf_size = (size_t)(user_elf_end - user_elf_start);
    unsigned fails = 0;
    mem_stats_t m0, m1;
    uint64_t status = 0;
    uint32_t child = 0;

    wait_threads_idle();
    pmm_stats(&m0);

    process_t *parent = process_create("life-parent");
    if (parent == NULL || !process_enter(parent)) {
        test_report(false, "process lifecycle + wait", "cannot create/enter the parent process");
        return;
    }
    const uint32_t ppid = parent->pid;

    /* Blocking wait: the child sleeps before exiting. */
    if (!process_spawn_user("kid-sleep", user_elf_start, elf_size, 8, 0, NULL)) {
        fails |= 1u << 0;
    } else {
        const uint32_t kid = newest_child(ppid);
        if (kid == 0 || process_wait((int64_t)kid, &status, &child) != VFS_OK) {
            fails |= 1u << 0;
        } else if (child != kid || status != kid) {
            fails |= 1u << 0;
        }
    }

    /* Wait after the child has already exited. */
    if (!process_spawn_user("kid-fast", user_elf_start, elf_size, 5, 0, NULL)) {
        fails |= 1u << 1;
    } else {
        const uint32_t kid = newest_child(ppid);
        thread_sleep(2);
        if (process_wait((int64_t)kid, &status, &child) != VFS_OK || child != kid || status != kid) {
            fails |= 1u << 1;
        }
    }

    /* Multiple children, wait-any three times. */
    for (int i = 0; i < 3; i++) {
        if (!process_spawn_user("kid-multi", user_elf_start, elf_size, i == 1 ? 8 : 5, 0, NULL)) {
            fails |= 1u << 2;
        }
    }
    for (int i = 0; i < 3; i++) {
        if (process_wait((int64_t)~0ull, &status, &child) != VFS_OK) {
            fails |= 1u << 2;
        }
    }

    /* A faulted child reports the fault-marked status. */
    if (!process_spawn_user("kid-fault", user_elf_start, elf_size, 1, 0, NULL)) {
        fails |= 1u << 3;
    } else {
        const uint32_t kid = newest_child(ppid);
        if (process_wait((int64_t)kid, &status, &child) != VFS_OK ||
            (status & 0x8000000000000000ull) == 0) {
            fails |= 1u << 3;
        }
    }

    /* Invalid waits. */
    if (process_wait(9999, &status, &child) != VFS_ECHILD) fails |= 1u << 4;
    if (process_wait((int64_t)ppid, &status, &child) != VFS_EINVAL) fails |= 1u << 4;

    /* Repeated spawn/wait cycles. */
    for (int i = 0; i < 10; i++) {
        if (!process_spawn_user("kid-cycle", user_elf_start, elf_size, 5, 0, NULL)) {
            fails |= 1u << 5;
            break;
        }
        const uint32_t kid = newest_child(ppid);
        if (process_wait((int64_t)kid, &status, &child) != VFS_OK) {
            fails |= 1u << 5;
            break;
        }
    }

    /* SYS_WAIT through the dispatcher with a real user status page. */
    if (!process_map_page(parent, PAGING_USER_BASE, PTE_WRITE | PTE_NX)) {
        fails |= 1u << 6;
    } else {
        if (!process_spawn_user("kid-sys", user_elf_start, elf_size, 5, 0, NULL)) {
            fails |= 1u << 6;
        } else {
            const uint32_t kid = newest_child(ppid);
            const int64_t rc = (int64_t)syscall_dispatch(SYS_WAIT, kid, PAGING_USER_BASE, 0, 0, 0, 0);
            uint64_t got = 0;
            read_process_va(parent, PAGING_USER_BASE, &got, sizeof(got));
            if (rc != (int64_t)kid || got != kid) fails |= 1u << 6;
        }
        if ((int64_t)syscall_dispatch(SYS_WAIT, 9999, PAGING_USER_BASE, 0, 0, 0, 0) != ZX_ERR(ZX_ECHILD)) {
            fails |= 1u << 6;
        }
    }

    /* Parent exit while a child is still running: the child is orphaned and
     * must be reclaimed without leaking. */
    process_t *parent2 = process_create("life-parent2");
    if (parent2 == NULL || !process_enter(parent2)) {
        fails |= 1u << 7;
    } else {
        uint64_t canary = 0;
        if (!process_spawn_user("kid-orphan", user_elf_start, elf_size, 4, 0, &canary)) {
            fails |= 1u << 7;
        }
        const uint32_t orphan = newest_child(parent2->pid);
        process_enter(process_kernel());
        if (!process_exit(parent2)) fails |= 1u << 7;
        process_t *oc = find_process(orphan);
        if (oc == NULL || !write_canary(oc, SPIN_STOP_MAGIC)) fails |= 1u << 7;
    }

    /* Table exhaustion: hold every slot, the next spawn must fail cleanly. */
    process_t *parent3 = process_create("life-parent3");
    uint32_t held[PROCESS_MAX];
    uint32_t held_count = 0;
    if (parent3 == NULL || !process_enter(parent3)) {
        fails |= 1u << 8;
    } else {
        for (uint32_t i = 0; i < PROCESS_MAX; i++) {
            if (!process_spawn_user("kid-hold", user_elf_start, elf_size, 4, 0, NULL)) {
                break;
            }
            held[held_count++] = newest_child(parent3->pid);
        }
        if (held_count == 0 || process_spawn_user("kid-over", user_elf_start, elf_size, 4, 0, NULL)) {
            fails |= 1u << 8;
        }
        for (uint32_t i = 0; i < held_count; i++) {
            process_t *c = find_process(held[i]);
            if (c) (void)write_canary(c, SPIN_STOP_MAGIC);
        }
        for (uint32_t i = 0; i < held_count; i++) {
            if (process_wait((int64_t)held[i], &status, &child) != VFS_OK) fails |= 1u << 8;
        }
        process_enter(process_kernel());
        process_exit(parent3);
    }

    process_enter(process_kernel());
    process_exit(parent);

    /* Everything returns to baseline: no leaked PCBs, threads, fds or heap. */
    wait_threads_idle();
    pmm_stats(&m1);
    if (process_count() != 1) fails |= 1u << 9;
    if (m1.heap_live_allocs != m0.heap_live_allocs) fails |= 1u << 9;
    if (vfs_open_files() != 0) fails |= 1u << 9;

    char detail[190];
    if (fails == 0) {
        ksnprintf(detail, sizeof(detail),
                  "parent/child, blocking + post-exit wait, wait-any, fault status, invalid waits, 10 cycles, orphan child, table exhaustion, zero leaks");
    } else {
        ksnprintf(detail, sizeof(detail), "failure bitmask 0x%x", fails);
    }
    test_report(fails == 0, "process lifecycle + wait", detail);
}
static void test_args(void)
{
    unsigned fails = 0;

    /* --- validation limits (kernel side, no process created) --- */
    const char *a9[9] = { "a", "b", "c", "d", "e", "f", "g", "h", "i" };
    const char *e9[9] = { "A=1", "B=2", "C=3", "D=4", "E=5", "F=6", "G=7", "H=8", "I=9" };
    static char maxstr[PROCESS_ARG_STR_MAX + 1];
    static char limitstr[PROCESS_ARG_STR_MAX];
    static char envbuf[PROCESS_ARG_STR_MAX];
    memset(maxstr, 'x', sizeof(maxstr) - 1); /* 128 chars: one over the limit */
    memset(limitstr, 'z', sizeof(limitstr) - 1); /* 127 chars: exactly at the per-string limit */
    envbuf[0] = 'K';
    envbuf[1] = '=';
    memset(envbuf + 2, 'y', sizeof(envbuf) - 3);

    if (process_validate_args(9, a9, 0, NULL) != VFS_EINVAL) fails |= 1u << 0;
    if (process_validate_args(0, NULL, 9, e9) != VFS_EINVAL) fails |= 1u << 0;
    if (process_validate_args(1, a9, 0, NULL) != VFS_OK) fails |= 1u << 0; /* one arg is fine */
    {
        const char *longv[1] = { maxstr };
        if (process_validate_args(1, longv, 0, NULL) != VFS_EINVAL) fails |= 1u << 0;
    }
    {
        const char *nullv[1] = { NULL };
        if (process_validate_args(1, nullv, 0, NULL) != VFS_EINVAL) fails |= 1u << 0;
    }
    {
        const char *badenv1[1] = { "NOEQUALS" };
        const char *badenv2[1] = { "=value" };
        const char *badenv3[1] = { "1BAD=x" };
        const char *ok_env[1] = { "EMPTY=" };
        if (process_validate_args(0, NULL, 1, badenv1) != VFS_EINVAL) fails |= 1u << 0;
        if (process_validate_args(0, NULL, 1, badenv2) != VFS_EINVAL) fails |= 1u << 0;
        if (process_validate_args(0, NULL, 1, badenv3) != VFS_EINVAL) fails |= 1u << 0;
        if (process_validate_args(0, NULL, 1, ok_env) != VFS_OK) fails |= 1u << 0;
    }
    {
        /* exactly at the combined limit, then one byte over */
        const char *eight[8] = { limitstr, limitstr, limitstr, limitstr, limitstr, limitstr, limitstr, limitstr };
        if (process_validate_args(8, eight, 0, NULL) != VFS_OK) fails |= 1u << 1;
        const char *env1[1] = { "A=" };
        if (process_validate_args(8, eight, 1, env1) != VFS_EINVAL) fails |= 1u << 1;
    }

    /* --- initial stack layout, verified by the kernel itself --- */
    process_t *p = process_create("args-layout");
    if (p == NULL) {
        fails |= 1u << 2;
    } else {
        const uint64_t stack_base = PAGING_USER_BASE + PAGING_USER_WINDOW - USER_STACK_PAGES * PAGE_SIZE;
        bool ok = true;
        for (uint32_t i = 0; i < USER_STACK_PAGES; i++) {
            if (!process_map_page(p, stack_base + (uint64_t)i * PAGE_SIZE, PTE_WRITE | PTE_NX)) {
                ok = false;
            }
        }
        p->stack_top = stack_base + USER_STACK_PAGES * PAGE_SIZE;
        const char *av[3] = { "/ARGS.ELF", "alpha", "beta gamma" };
        const char *ev[2] = { "OS=ZenoxOS", "EMPTY=" };
        if (!ok || process_setup_args(p, 3, av, 2, ev) != VFS_OK) {
            fails |= 1u << 2;
        } else {
            const uint64_t rsp = p->initial_rsp;
            if ((rsp & 15u) != 8u) fails |= 1u << 3; /* documented alignment */
            uint64_t argc = 0;
            uint64_t aptr[4] = { 0 };
            uint64_t eptr[3] = { 0 };
            char s[32];
            read_process_va(p, rsp, &argc, 8);
            read_process_va(p, rsp + 8, aptr, sizeof(aptr));
            read_process_va(p, rsp + 8 + sizeof(aptr), eptr, sizeof(eptr));
            if (argc != 3 || aptr[3] != 0 || eptr[2] != 0) {
                kprintf("[args] rsp=%p argc=%llu a3=%llx e2=%llx\n", (void *)(uintptr_t)rsp,
                        (unsigned long long)argc, (unsigned long long)aptr[3], (unsigned long long)eptr[2]);
                fails |= 1u << 3;
            }
            memset(s, 0, sizeof(s));
            read_process_va(p, aptr[1], s, 6);
            if (memcmp(s, "alpha", 6) != 0) fails |= 1u << 3;
            memset(s, 0, sizeof(s));
            read_process_va(p, aptr[2], s, 11);
            if (memcmp(s, "beta gamma", 11) != 0) fails |= 1u << 3;
            memset(s, 0, sizeof(s));
            read_process_va(p, eptr[1], s, 7);
            if (memcmp(s, "EMPTY=", 7) != 0) fails |= 1u << 3;
        }
        process_exit(p);
    }

    /* --- end to end in ring 3 through the VFS executable path --- */
    if (vfs_mount_count() == 0) {
        partition_table_t gpt;
        if (partition_scan(block_get(1), &gpt) == PART_OK && gpt.count >= 1) {
            (void)ensure_test_root();
        }
    }

    static const struct {
        uint32_t argc;
        const char *argv[4];
        uint32_t envc;
        const char *envp[3];
    } cases[] = {
        { 1, { "/ARGS.ELF", NULL, NULL, NULL }, 0, { NULL, NULL, NULL } },
        { 3, { "/ARGS.ELF", "alpha", "beta gamma", NULL }, 2, { "OS=ZenoxOS", "EMPTY=", NULL } },
        { 2, { "/ARGS.ELF", "", NULL, NULL }, 1, { "K=V", NULL, NULL } },
        { 2, { "/ARGS.ELF", "with space", NULL, NULL }, 0, { NULL, NULL, NULL } },
    };
    for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        const uint32_t rec = process_exit_record_count();
        if (process_spawn_path_args("/ARGS.ELF", "args-exec", cases[i].argc, cases[i].argv,
                                    cases[i].envc, cases[i].envp, NULL) != VFS_OK) {
            fails |= 1u << 4;
            continue;
        }
        if (!wait_exit_records(rec + 1, 300)) {
            fails |= 1u << 4;
            continue;
        }
        const process_exit_record_t *r = process_exit_record(rec);
        if (r == NULL || !r->valid || r->status != 0) fails |= 1u << 4;
    }

    /* --- repeated execution does not leak pages --- */
    mem_stats_t m1, m2;
    wait_threads_idle();
    pmm_stats(&m1);
    {
        const uint32_t rec = process_exit_record_count();
        if (process_spawn_path_args("/ARGS.ELF", "args-rep", 2, cases[1].argv + 1,
                                    2, cases[1].envp, NULL) == VFS_OK) {
            (void)wait_exit_records(rec + 1, 300);
        }
    }
    wait_threads_idle();
    pmm_stats(&m2);
    if (m1.free_pages != m2.free_pages) fails |= 1u << 5;
    if (process_count() != 1) fails |= 1u << 5;

    char detail[190];
    if (fails == 0) {
        ksnprintf(detail, sizeof(detail),
                  "limits (counts/length/combined/env format), stack layout + alignment verified, ring-3 argc/argv/envp verified for 4 cases, no page leak");
    } else {
        ksnprintf(detail, sizeof(detail), "failure bitmask 0x%x", fails);
    }
    test_report(fails == 0, "arguments + environment", detail);
}
static void test_user_runtime(void)
{
    unsigned fails = 0;
    if (vfs_mount_count() == 0 && ensure_test_root() != VFS_OK) {
        test_report(false, "user-space runtime", "cannot mount the root filesystem");
        return;
    }
    const uint32_t rec = process_exit_record_count();
    if (process_spawn_path_args("/LIBTEST.ELF", "libtest", 0, NULL, 0, NULL, NULL) != VFS_OK) {
        fails |= 1u << 0;
    } else if (!wait_exit_records(rec + 1, 300)) {
        fails |= 1u << 1;
    } else {
        const process_exit_record_t *r = process_exit_record(rec);
        if (r == NULL || !r->valid || r->status != 0) {
            fails |= 1u << 2;
        }
    }
    char detail[170];
    if (fails == 0) {
        ksnprintf(detail, sizeof(detail),
                  "libtest in ring 3: string/memory, heap (incl. overflow + failure), numeric, printf, syscalls, file I/O all passed");
    } else {
        ksnprintf(detail, sizeof(detail), "failure bitmask 0x%x", fails);
    }
    test_report(fails == 0, "user-space runtime", detail);
}
static volatile uint32_t g_pipe_reader_done;
static volatile uint32_t g_pipe_writer_done;
static volatile uint64_t g_pipe_read_value;

static void pipe_reader_worker(void *arg)
{
    char buf[8];
    uint64_t done = 0;
    if (pipe_read((pipe_t *)arg, buf, 4, &done, false) == PIPE_OK && done == 4) {
        uint32_t v;
        memcpy(&v, buf, 4);
        g_pipe_read_value = v;
    }
    g_pipe_reader_done = 1;
}

static void pipe_writer_worker(void *arg)
{
    char data[512];
    memset(data, 0x3C, sizeof(data));
    uint64_t done = 0;
    if (pipe_write((pipe_t *)arg, data, sizeof(data), &done) == PIPE_OK &&
        done == sizeof(data)) {
        g_pipe_writer_done = 1;
    }
}

static void test_pipe(void)
{
    static uint8_t buf[PIPE_BUFFER_SIZE + 512];
    uint64_t done = 0;
    unsigned fails = 0;

    /* Basic write/read and EOF. */
    pipe_t *p = pipe_create();
    if (p == NULL) {
        test_report(false, "pipes + IPC", "pipe pool exhausted");
        return;
    }
    pipe_ref_read(p);
    pipe_ref_write(p);
    if (pipe_write(p, "hello", 5, &done) != PIPE_OK || done != 5) fails |= 1u << 0;
    memset(buf, 0, 8);
    if (pipe_read(p, buf, 8, &done, false) != PIPE_OK || done != 5 || memcmp(buf, "hello", 5) != 0) {
        fails |= 1u << 0;
    }
    pipe_close_write(p);
    if (pipe_read(p, buf, 8, &done, false) != PIPE_OK || done != 0) fails |= 1u << 1; /* EOF */
    pipe_close_read(p);

    /* Broken pipe: the read end is gone. */
    pipe_t *q = pipe_create();
    if (q == NULL) {
        fails |= 1u << 2;
    } else {
        pipe_ref_read(q);
        pipe_ref_write(q);
        pipe_close_read(q);
        if (pipe_write(q, "x", 1, &done) != PIPE_EPIPE) fails |= 1u << 2;
        pipe_close_write(q);
    }

    /* Blocking read: the reader sleeps until data arrives. */
    pipe_t *b = pipe_create();
    if (b == NULL) {
        fails |= 1u << 3;
    } else {
        pipe_ref_read(b);
        pipe_ref_write(b);
        g_pipe_reader_done = 0;
        g_pipe_read_value = 0;
        if (thread_create("pipe-reader", pipe_reader_worker, b) == NULL) fails |= 1u << 3;
        thread_sleep(2);
        if (g_pipe_reader_done) fails |= 1u << 3; /* still blocked: correct */
        if (pipe_write(b, "wxyz", 4, &done) != PIPE_OK) fails |= 1u << 3;
        for (int i = 0; i < 50 && !g_pipe_reader_done; i++) {
            thread_sleep(1);
        }
        if (!g_pipe_reader_done || g_pipe_read_value != 0x7A797877u) fails |= 1u << 3;
        pipe_close_read(b);
        pipe_close_write(b);
    }

    /* Full-buffer blocking: the writer sleeps until space is freed. */
    pipe_t *c = pipe_create();
    if (c == NULL) {
        fails |= 1u << 4;
    } else {
        pipe_ref_read(c);
        pipe_ref_write(c);
        memset(buf, 0x11, PIPE_BUFFER_SIZE);
        if (pipe_write(c, buf, PIPE_BUFFER_SIZE, &done) != PIPE_OK ||
            done != PIPE_BUFFER_SIZE) fails |= 1u << 4;
        g_pipe_writer_done = 0;
        if (thread_create("pipe-writer", pipe_writer_worker, c) == NULL) fails |= 1u << 4;
        thread_sleep(2);
        if (g_pipe_writer_done) fails |= 1u << 4; /* blocked on a full pipe */
        if (pipe_read(c, buf, 512, &done, false) != PIPE_OK || done != 512) fails |= 1u << 4;
        for (int i = 0; i < 50 && !g_pipe_writer_done; i++) {
            thread_sleep(1);
        }
        if (!g_pipe_writer_done) fails |= 1u << 4;
        pipe_close_read(c);
        pipe_close_write(c);
    }

    /* dup2 owns an independent reference. */
    {
        fd_table_t table;
        fd_table_init(&table);
        pipe_t *d = pipe_create();
        if (d == NULL) {
            fails |= 1u << 5;
        } else {
            int rfd = fd_alloc_kind(&table, FD_KIND_PIPE_R, d);
            int wfd = fd_alloc_kind(&table, FD_KIND_PIPE_W, d);
            pipe_ref_read(d);
            pipe_ref_write(d);
            if (rfd < 0 || wfd < 0) fails |= 1u << 5;
            if (fd_dup2(&table, (uint32_t)wfd, 9) != 9) fails |= 1u << 5;
            (void)fd_close(&table, (uint32_t)wfd);
            if (pipe_write_refs(d) != 1) fails |= 1u << 5; /* only fd 9 */
            if (fd_entry(&table, 9)->kind != FD_KIND_PIPE_W) fails |= 1u << 5;
            (void)fd_close(&table, 9);
            (void)fd_close(&table, (uint32_t)rfd);
            if (pipe_write_refs(d) != 0 || pipe_read_refs(d) != 0) fails |= 1u << 5;
            fd_close_all(&table);
        }
    }

    /* A ring-3 child writing to a pipe; its exit closes the write end. */
    if (ensure_test_root() != VFS_OK) {
        fails |= 1u << 6;
    } else {
        pipe_t *e = pipe_create();
        if (e == NULL) {
            fails |= 1u << 6;
        } else {
            pipe_ref_read(e);
            pipe_ref_write(e);
            int pfd = fd_alloc_kind(&process_kernel()->fds, FD_KIND_PIPE_W, e);
            if (pfd < 0) {
                fails |= 1u << 6;
            } else {
                pipe_ref_write(e);
                process_spawn_opts_t opts;
                const char *av[2] = { "/HELLO.ELF", NULL };
                memset(&opts, 0, sizeof(opts));
                opts.argc = 1;
                opts.argv = av;
                opts.stdin_fd = -1;
                opts.stdout_fd = pfd;
                if (process_spawn_path_opts("/HELLO.ELF", "pipe-child", &opts, NULL) != VFS_OK) {
                    fails |= 1u << 6;
                }
                (void)fd_close(&process_kernel()->fds, (uint32_t)pfd);
                pipe_close_write(e); /* the parent keeps only the read end */
                uint64_t status = 0;
                uint32_t child = 0;
                (void)process_wait((int64_t)~0ull, &status, &child);
                uint64_t total = 0;
                while (total < sizeof(buf)) {
                    if (pipe_read(e, buf + total, sizeof(buf) - total, &done, false) != PIPE_OK || done == 0) {
                        break;
                    }
                    total += done;
                }
                if (total == 0) fails |= 1u << 6;
                buf[total < sizeof(buf) ? total : sizeof(buf) - 1] = 0;
                if (strstr((const char *)buf, "ZENOX user") == NULL) fails |= 1u << 6;
                pipe_close_read(e);
            }
        }
    }

    /* dup2(fd, fd): same descriptor, no reference change, still usable. */
    {
        fd_table_t table;
        fd_table_init(&table);
        pipe_t *x = pipe_create();
        if (x == NULL) {
            fails |= 1u << 7;
        } else {
            int rfd = fd_alloc_kind(&table, FD_KIND_PIPE_R, x);
            pipe_ref_read(x);
            int wfd = fd_alloc_kind(&table, FD_KIND_PIPE_W, x);
            pipe_ref_write(x);
            if (rfd < 0 || wfd < 0 || fd_dup2(&table, (uint32_t)wfd, (uint32_t)wfd) != wfd) fails |= 1u << 7;
            if (pipe_write_refs(x) != 1 || pipe_read_refs(x) != 1) fails |= 1u << 7;
            if (fd_entry(&table, (uint32_t)wfd)->kind != FD_KIND_PIPE_W) fails |= 1u << 7;
            if (fd_dup2(&table, (uint32_t)wfd, 99) != VFS_EINVAL) fails |= 1u << 7;
            if (fd_dup2(&table, 99, (uint32_t)wfd) != VFS_EINVAL) fails |= 1u << 7;
            (void)fd_close(&table, (uint32_t)rfd);
            (void)fd_close(&table, (uint32_t)wfd);
            fd_close_all(&table);
        }
    }

    /* Pool baseline: all eight pipes are creatable and reusable. */
    {
        pipe_t *hold[PIPE_MAX];
        uint32_t n = 0;
        for (; n < PIPE_MAX; n++) {
            hold[n] = pipe_create();
            if (hold[n] == NULL) {
                break;
            }
        }
        if (n != PIPE_MAX) fails |= 1u << 8;
        if (pipe_create() != NULL) fails |= 1u << 8; /* pool exhausted, as expected */
        for (uint32_t i = 0; i < n; i++) {
            pipe_ref_read(hold[i]);
            pipe_close_read(hold[i]);
        }
        pipe_t *again = pipe_create();
        if (again == NULL) fails |= 1u << 8;
        pipe_abandon(again);
    }

    /* Throughput measurement: 64 KiB through one pipe, written and read in
     * 512-byte synchronous pairs. */
    {
        pipe_t *tp = pipe_create();
        if (tp == NULL) {
            fails |= 1u << 9;
        } else {
            pipe_ref_read(tp);
            pipe_ref_write(tp);
            uint8_t chunk[512];
            memset(chunk, 0x5A, sizeof(chunk));
            const uint64_t khz = timer_tsc_khz();
            const uint64_t t0 = rdtsc();
            uint64_t moved = 0;
            for (int i = 0; i < 128; i++) {
                if (pipe_write(tp, chunk, sizeof(chunk), &done) != PIPE_OK || done != sizeof(chunk)) break;
                if (pipe_read(tp, buf, sizeof(chunk), &done, false) != PIPE_OK || done != sizeof(chunk)) break;
                moved += sizeof(chunk);
            }
            const uint64_t t1 = rdtsc();
            if (moved != 128u * 512u) fails |= 1u << 9;
            if (khz != 0) {
                const uint64_t us = (t1 - t0) * 1000u / khz;
                kprintf("[pipe] %llu KiB round trip in %llu us\n",
                        (unsigned long long)(moved / 1024u), (unsigned long long)us);
            }
            pipe_close_read(tp);
            pipe_close_write(tp);
        }
    }

    char detail[170];
    if (fails == 0) {
        ksnprintf(detail, sizeof(detail),
                  "write/read, EOF, broken pipe, blocking reader/writer, dup2 references + same-fd, pool reuse, ring-3 child output + exit cleanup all verified");
    } else {
        ksnprintf(detail, sizeof(detail), "failure bitmask 0x%x", fails);
    }
    test_report(fails == 0, "pipes + IPC", detail);
}
#define FB_TEST_W 8
#define FB_TEST_H 4
#define FB_TEST_AREA (FB_TEST_W * FB_TEST_H * 4)
#define FB_SENTINEL 0xA5

static uint8_t g_fb_ram[FB_TEST_AREA + 128];

static bool fb_bytes_are(const fb_t *fb, int x, int y, const uint8_t expect[4])
{
    uint32_t v = 0;
    if (!fb_get_pixel(fb, x, y, &v)) {
        return false;
    }
    uint8_t got[4];
    memcpy(got, &v, 4);
    return memcmp(got, expect, 4) == 0;
}

static void test_fb(void)
{
    unsigned fails = 0;
    fb_t fb;
    uint8_t *ram = g_fb_ram + 64;
    const uint64_t size = FB_TEST_AREA;

    memset(g_fb_ram, FB_SENTINEL, sizeof(g_fb_ram));

    /* --- invalid configurations --- */
    if (fb_init_ram(&fb, NULL, size, FB_TEST_W, FB_TEST_H, FB_TEST_W * 4, FB_FORMAT_RGB, 0, 0, 0)) fails |= 1u << 0;
    if (fb_init_ram(&fb, ram, size, 0, FB_TEST_H, 0, FB_FORMAT_RGB, 0, 0, 0)) fails |= 1u << 0;
    if (fb_init_ram(&fb, ram, size, FB_TEST_W, 0, FB_TEST_W * 4, FB_FORMAT_RGB, 0, 0, 0)) fails |= 1u << 0;
    if (fb_init_ram(&fb, ram, size, FB_TEST_W, FB_TEST_H, FB_TEST_W * 4 - 4, FB_FORMAT_RGB, 0, 0, 0)) fails |= 1u << 0;
    if (fb_init_ram(&fb, ram, size - 4, FB_TEST_W, FB_TEST_H, FB_TEST_W * 4, FB_FORMAT_RGB, 0, 0, 0)) fails |= 1u << 0;
    if (fb_init_ram(&fb, ram, size, FB_TEST_W, FB_TEST_H, FB_TEST_W * 4, (fb_format_t)9, 0, 0, 0)) fails |= 1u << 0;
    /* absurd geometry is rejected through the 64-bit checks */
    if (fb_init_ram(&fb, ram, ~0ull, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFCu, FB_FORMAT_RGB, 0, 0, 0)) fails |= 1u << 1;
    if (fb_init_ram(&fb, ram, 4096, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFCu, FB_FORMAT_RGB, 0, 0, 0)) fails |= 1u << 1;
    /* channel masks are validated */
    if (fb_init_ram(&fb, ram, size, 8, 4, 32, FB_FORMAT_MASK, 0, 0xFF00, 0xFF)) fails |= 1u << 2;
    if (fb_init_ram(&fb, ram, size, 8, 4, 32, FB_FORMAT_MASK, 0xFFFF, 0xFF00, 0xFF)) fails |= 1u << 2;
    if (fb_init_ram(&fb, ram, size, 8, 4, 32, FB_FORMAT_MASK, 0x1010, 0xFF00, 0xFF)) fails |= 1u << 2;

    /* --- RGB: memory order R, G, B, X --- */
    static const struct { uint32_t rgb; uint8_t bytes[4]; } rgb_cases[] = {
        { 0x000000, { 0x00, 0x00, 0x00, 0x00 } },
        { 0xFFFFFF, { 0xFF, 0xFF, 0xFF, 0x00 } },
        { 0xFF0000, { 0xFF, 0x00, 0x00, 0x00 } },
        { 0x00FF00, { 0x00, 0xFF, 0x00, 0x00 } },
        { 0x0000FF, { 0x00, 0x00, 0xFF, 0x00 } },
        { 0x123456, { 0x12, 0x34, 0x56, 0x00 } },
    };
    if (!fb_init_ram(&fb, ram, size, FB_TEST_W, FB_TEST_H, FB_TEST_W * 4, FB_FORMAT_RGB, 0, 0, 0)) fails |= 1u << 3;
    for (uint32_t i = 0; i < sizeof(rgb_cases) / sizeof(rgb_cases[0]); i++) {
        memset(ram, 0, size);
        if (!fb_put_pixel(&fb, 1, 1, rgb_cases[i].rgb) || !fb_bytes_are(&fb, 1, 1, rgb_cases[i].bytes)) {
            fails |= 1u << 3;
        }
    }

    /* --- BGR: memory order B, G, R, X --- */
    static const struct { uint32_t rgb; uint8_t bytes[4]; } bgr_cases[] = {
        { 0x000000, { 0x00, 0x00, 0x00, 0x00 } },
        { 0xFFFFFF, { 0xFF, 0xFF, 0xFF, 0x00 } },
        { 0xFF0000, { 0x00, 0x00, 0xFF, 0x00 } },
        { 0x00FF00, { 0x00, 0xFF, 0x00, 0x00 } },
        { 0x0000FF, { 0xFF, 0x00, 0x00, 0x00 } },
        { 0x123456, { 0x56, 0x34, 0x12, 0x00 } },
    };
    if (!fb_init_ram(&fb, ram, size, FB_TEST_W, FB_TEST_H, FB_TEST_W * 4, FB_FORMAT_BGR, 0, 0, 0)) fails |= 1u << 4;
    for (uint32_t i = 0; i < sizeof(bgr_cases) / sizeof(bgr_cases[0]); i++) {
        memset(ram, 0, size);
        if (!fb_put_pixel(&fb, 1, 1, bgr_cases[i].rgb) || !fb_bytes_are(&fb, 1, 1, bgr_cases[i].bytes)) {
            fails |= 1u << 4;
        }
    }

    /* --- bitmask (value layout R=00FF0000 G=0000FF00 B=000000FF) --- */
    static const struct { uint32_t rgb; uint8_t bytes[4]; } mask_cases[] = {
        { 0xFFFFFF, { 0xFF, 0xFF, 0xFF, 0x00 } },
        { 0xFF0000, { 0x00, 0x00, 0xFF, 0x00 } },
        { 0x00FF00, { 0x00, 0xFF, 0x00, 0x00 } },
        { 0x0000FF, { 0xFF, 0x00, 0x00, 0x00 } },
        { 0x123456, { 0x56, 0x34, 0x12, 0x00 } },
    };
    if (!fb_init_ram(&fb, ram, size, FB_TEST_W, FB_TEST_H, FB_TEST_W * 4, FB_FORMAT_MASK,
                     0x00FF0000, 0x0000FF00, 0x000000FF)) fails |= 1u << 5;
    for (uint32_t i = 0; i < sizeof(mask_cases) / sizeof(mask_cases[0]); i++) {
        memset(ram, 0, size);
        if (!fb_put_pixel(&fb, 2, 0, mask_cases[i].rgb) || !fb_bytes_are(&fb, 2, 0, mask_cases[i].bytes)) {
            fails |= 1u << 5;
        }
    }

    /* --- pack/unpack round trip in every channel layout --- */
    {
        static const uint32_t colors[] = { 0x000000, 0xFFFFFF, 0xFF0000, 0x00FF00, 0x0000FF, 0x123456, 0xABCDEF };
        struct { fb_format_t fmt; uint32_t rm, gm, bm; } layouts[] = {
            { FB_FORMAT_RGB, 0, 0, 0 },
            { FB_FORMAT_BGR, 0, 0, 0 },
            { FB_FORMAT_MASK, 0x00FF0000, 0x0000FF00, 0x000000FF },
            { FB_FORMAT_MASK, 0x000000FF, 0x0000FF00, 0x00FF0000 },
        };
        for (uint32_t l = 0; l < sizeof(layouts) / sizeof(layouts[0]); l++) {
            if (!fb_init_ram(&fb, ram, size, FB_TEST_W, FB_TEST_H, FB_TEST_W * 4, layouts[l].fmt,
                             layouts[l].rm, layouts[l].gm, layouts[l].bm)) fails |= 1u << 10;
            for (uint32_t i = 0; i < sizeof(colors) / sizeof(colors[0]); i++) {
                if (fb_unpack(&fb, fb_pack(&fb, colors[i])) != colors[i]) fails |= 1u << 10;
            }
        }
    }

    /* --- nonstandard pitch (width 3, pitch 32) --- */
    memset(ram, 0, size);
    if (!fb_init_ram(&fb, ram, size, 3, FB_TEST_H, 32, FB_FORMAT_RGB, 0, 0, 0)) fails |= 1u << 6;
    if (fb_offset(&fb, 2, 1) != 1u * 32u + 2u * 4u) fails |= 1u << 6;
    if (!fb_put_pixel(&fb, 2, 1, 0xFF0000)) fails |= 1u << 6;
    if (ram[40] != 0xFF || ram[41] != 0 || ram[42] != 0 || ram[36] != 0 || ram[44] != 0) fails |= 1u << 6;

    /* --- out of bounds and clipping --- */
    if (fb_put_pixel(&fb, -1, 0, 0xFFFFFF) || fb_put_pixel(&fb, 3, 0, 0xFFFFFF) ||
        fb_put_pixel(&fb, 0, FB_TEST_H, 0xFFFFFF) || fb_put_pixel(&fb, 0, -1, 0xFFFFFF)) fails |= 1u << 7;
    if (fb_offset(&fb, 3, 0) != ~0ull || fb_offset(&fb, 0, FB_TEST_H) != ~0ull) fails |= 1u << 7;
    if (!fb_fill_rect(&fb, -2, -2, 4, 4, 0x00FF00)) fails |= 1u << 7; /* clipped to 2x2 */
    if (ram[0] != 0 || ram[1] != 0xFF) fails |= 1u << 7;
    if (ram[2 * 32 + 2 * 4 + 1] == 0xFF) fails |= 1u << 7; /* x=2 untouched by the clipped rect */
    (void)fb_fill_rect(&fb, 0, 0, 100000, 100000, 0x0000FF); /* fully clipped, no OOB write */

    /* --- sentinel isolation: nothing outside the buffer was written --- */
    for (uint32_t i = 0; i < 64; i++) {
        if (g_fb_ram[i] != FB_SENTINEL || g_fb_ram[64 + size + i] != FB_SENTINEL) {
            fails |= 1u << 8;
            break;
        }
    }

    /* --- the live framebuffer was never touched --- */
    const zx_framebuffer_t *live = gfx_info();
    if (live != NULL && live->valid && live->base != 0) {
        const uintptr_t lb = (uintptr_t)live->base;
        const uintptr_t le = lb + (uintptr_t)live->size;
        const uintptr_t tb = (uintptr_t)g_fb_ram;
        const uintptr_t te = tb + sizeof(g_fb_ram);
        if (!(te <= lb || tb >= le)) fails |= 1u << 9; /* test buffer must not overlap the display */
    }

    char detail[180];
    if (fails == 0) {
        ksnprintf(detail, sizeof(detail),
                  "RGB/BGR/mask byte order, black/white/R/G/B/mixed, pitch != width, OOB + clipping, sentinels intact, RAM-backed only");
    } else {
        ksnprintf(detail, sizeof(detail), "failure bitmask 0x%x", fails);
    }
    test_report(fails == 0, "framebuffer manager + formats", detail);
}
#define RND_W 32
#define RND_H 16
#define RND_BYTES (RND_W * RND_H * 4)
#define RND_SENTINEL 0x5A

static uint8_t g_rnd_ram[RND_BYTES + 128];
static uint8_t g_rnd_src[40 * 4 + 128]; /* pitch 40 x height 4 */

static uint32_t rnd_raw(const fb_t *fb, int x, int y)
{
    uint32_t v = 0;
    memcpy(&v, fb->base + (uint64_t)y * fb->pitch + (uint64_t)x * 4u, 4);
    return v;
}

static void test_render(void)
{
    unsigned fails = 0;
    fb_t fb;
    uint8_t *ram = g_rnd_ram + 64;
    memset(g_rnd_ram, RND_SENTINEL, sizeof(g_rnd_ram));
    memset(ram, 0, RND_BYTES);
    if (!fb_init_ram(&fb, ram, RND_BYTES, RND_W, RND_H, RND_W * 4, FB_FORMAT_RGB, 0, 0, 0)) fails |= 1u << 0;

    /* pixel */
    if (!gfx_ctx_put_pixel(&fb, 3, 2, 0xFF0000)) fails |= 1u << 0;
    if (rnd_raw(&fb, 3, 2) != 0x000000FFu) fails |= 1u << 0; /* memory R,G,B,X */
    if (gfx_ctx_put_pixel(&fb, -1, 0, 0xFFFFFF) || gfx_ctx_put_pixel(&fb, RND_W, 0, 0xFFFFFF) ||
        gfx_ctx_put_pixel(&fb, 0, RND_H, 0xFFFFFF) || gfx_ctx_put_pixel(&fb, 0, -1, 0xFFFFFF)) fails |= 1u << 0;

    /* filled rectangle with clipping */
    memset(ram, 0, RND_BYTES);
    if (!gfx_ctx_fill_rect(&fb, 2, 2, 4, 3, 0x00FF00)) fails |= 1u << 1;
    for (int y = 2; y < 5; y++) for (int x = 2; x < 6; x++) if (rnd_raw(&fb, x, y) != 0x0000FF00u) fails |= 1u << 1;
    if (rnd_raw(&fb, 1, 2) != 0 || rnd_raw(&fb, 6, 2) != 0 || rnd_raw(&fb, 2, 1) != 0 || rnd_raw(&fb, 2, 5) != 0) fails |= 1u << 1;
    if (gfx_ctx_fill_rect(&fb, 0, 0, 0, 5, 0xFFFFFF)) fails |= 1u << 1;
    if (gfx_ctx_fill_rect(&fb, 100, 100, 5, 5, 0xFFFFFF)) fails |= 1u << 1;
    if (!gfx_ctx_fill_rect(&fb, -5, -5, 7, 7, 0x0000FF)) fails |= 1u << 1;
    if (rnd_raw(&fb, 0, 0) != 0x00FF0000u || rnd_raw(&fb, 1, 1) != 0x00FF0000u) fails |= 1u << 1; /* blue */
    if (rnd_raw(&fb, 2, 0) != 0) fails |= 1u << 1;

    /* horizontal and vertical lines */
    memset(ram, 0, RND_BYTES);
    if (!gfx_ctx_hline(&fb, 1, 1, 5, 0xFFFFFF)) fails |= 1u << 2;
    for (int x = 1; x < 6; x++) if (rnd_raw(&fb, x, 1) != 0x00FFFFFFu) fails |= 1u << 2;
    if (!gfx_ctx_vline(&fb, 3, 3, 4, 0xFFFFFF)) fails |= 1u << 2;
    for (int y = 3; y < 7; y++) if (rnd_raw(&fb, 3, y) != 0x00FFFFFFu) fails |= 1u << 2;
    if (gfx_ctx_hline(&fb, 0, 0, 0, 0xFFFFFF)) fails |= 1u << 2;
    if (gfx_ctx_hline(&fb, -10, 2, 5, 0xFFFFFF)) fails |= 1u << 2;

    /* lines: diagonal, reversed, steep, horizontal */
    memset(ram, 0, RND_BYTES);
    if (!gfx_ctx_line(&fb, 0, 0, 5, 5, 0xFFFFFF)) fails |= 1u << 3;
    for (int i = 0; i <= 5; i++) if (rnd_raw(&fb, i, i) != 0x00FFFFFFu) fails |= 1u << 3;
    if (rnd_raw(&fb, 1, 0) != 0) fails |= 1u << 3;
    memset(ram, 0, RND_BYTES);
    if (!gfx_ctx_line(&fb, 5, 5, 0, 0, 0xFFFFFF)) fails |= 1u << 3; /* reversed endpoints */
    for (int i = 0; i <= 5; i++) if (rnd_raw(&fb, i, i) != 0x00FFFFFFu) fails |= 1u << 3;
    memset(ram, 0, RND_BYTES);
    if (!gfx_ctx_line(&fb, 2, 0, 3, 9, 0xFFFFFF)) fails |= 1u << 3; /* steep */
    for (int y = 0; y <= 9; y++) {
        bool row = false;
        for (int x = 0; x < 6; x++) if (rnd_raw(&fb, x, y) != 0) row = true;
        if (!row) fails |= 1u << 3;
    }

    /* lines clipped at the boundaries */
    memset(ram, 0, RND_BYTES);
    if (!gfx_ctx_line(&fb, -10, 5, 40, 5, 0xFFFFFF)) fails |= 1u << 4;
    for (int x = 0; x < RND_W; x++) if (rnd_raw(&fb, x, 5) != 0x00FFFFFFu) fails |= 1u << 4;
    memset(ram, 0, RND_BYTES);
    if (!gfx_ctx_line(&fb, -5, -5, 40, 40, 0xFFFFFF)) fails |= 1u << 4;
    for (int i = 0; i < RND_H; i++) if (rnd_raw(&fb, i, i) != 0x00FFFFFFu) fails |= 1u << 4;
    if (gfx_ctx_line(&fb, -10, -10, -5, -5, 0xFFFFFF)) fails |= 1u << 4;

    /* rectangle outline: border only */
    memset(ram, 0, RND_BYTES);
    if (!gfx_ctx_rect_outline(&fb, 2, 2, 6, 4, 0xFFFFFF)) fails |= 1u << 5;
    for (int x = 2; x < 8; x++) if (rnd_raw(&fb, x, 2) != 0x00FFFFFFu || rnd_raw(&fb, x, 5) != 0x00FFFFFFu) fails |= 1u << 5;
    for (int y = 3; y < 5; y++) if (rnd_raw(&fb, 2, y) != 0x00FFFFFFu || rnd_raw(&fb, 7, y) != 0x00FFFFFFu) fails |= 1u << 5;
    if (rnd_raw(&fb, 4, 3) != 0 || rnd_raw(&fb, 5, 4) != 0) fails |= 1u << 5;
    if (gfx_ctx_rect_outline(&fb, 0, 0, 0, 5, 0xFFFFFF)) fails |= 1u << 5;
    if (!gfx_ctx_rect_outline(&fb, 1, 1, 1, 1, 0xFFFFFF) || rnd_raw(&fb, 1, 1) != 0x00FFFFFFu) fails |= 1u << 5;

    /* blit between different dimensions, pitches and formats */
    {
        fb_t src;
        uint8_t *sram = g_rnd_src + 64;
        memset(g_rnd_src, RND_SENTINEL, sizeof(g_rnd_src));
        memset(sram, 0, 8 * 4 * 4);
        if (!fb_init_ram(&src, sram, 40 * 4, 8, 4, 40, FB_FORMAT_RGB, 0, 0, 0)) fails |= 1u << 6;
        for (int y = 0; y < 4; y++) {
            for (int x = 0; x < 8; x++) {
                uint32_t v = 0x1000u + (uint32_t)(y * 8 + x);
                memcpy(sram + y * 40 + x * 4, &v, 4);
            }
        }
        memset(ram, 0, RND_BYTES);
        if (!gfx_ctx_blit(&fb, 10, 3, &src, 1, 1, 4, 2)) fails |= 1u << 6;
        for (int y = 0; y < 2; y++) {
            for (int x = 0; x < 4; x++) {
                if (rnd_raw(&fb, 10 + x, 3 + y) != 0x1000u + (uint32_t)((y + 1) * 8 + (x + 1))) fails |= 1u << 6;
            }
        }
        if (rnd_raw(&fb, 9, 3) != 0 || rnd_raw(&fb, 14, 3) != 0 || rnd_raw(&fb, 10, 2) != 0 || rnd_raw(&fb, 10, 5) != 0) fails |= 1u << 6;

        memset(ram, 0, RND_BYTES);
        if (!gfx_ctx_blit(&fb, -2, -1, &src, 0, 0, 4, 3)) fails |= 1u << 6;
        if (rnd_raw(&fb, 0, 0) != 0x1000u + 1u * 8u + 2u) fails |= 1u << 6;

        /* converting blit into a BGR destination */
        fb_t bgr;
        if (!fb_init_ram(&bgr, ram, RND_BYTES, RND_W, RND_H, RND_W * 4, FB_FORMAT_BGR, 0, 0, 0)) fails |= 1u << 6;
        else {
            uint32_t v = 0x000000FFu; /* memory R byte only */
            memcpy(sram, &v, 4);
            memset(ram, 0, RND_BYTES);
            if (!gfx_ctx_blit(&bgr, 0, 0, &src, 0, 0, 1, 1)) fails |= 1u << 6;
            if (rnd_raw(&bgr, 0, 0) != 0x00FF0000u) fails |= 1u << 6; /* red moved to byte 2 */
        }
        for (uint32_t i = 0; i < 64; i++) if (g_rnd_src[i] != RND_SENTINEL) fails |= 1u << 6;
    }

    /* overlapping blits in one context, both directions */
    {
        static uint32_t before[RND_H][RND_W];
        memset(ram, 0, RND_BYTES);
        for (int y = 0; y < 8; y++) for (int x = 0; x < 16; x++) {
            uint32_t v = (uint32_t)(y * 100 + x);
            memcpy(ram + y * fb.pitch + x * 4, &v, 4);
        }
        for (int y = 0; y < RND_H; y++) for (int x = 0; x < RND_W; x++) before[y][x] = rnd_raw(&fb, x, y);
        if (!gfx_ctx_blit(&fb, 4, 3, &fb, 2, 2, 6, 3)) fails |= 1u << 7;
        for (int y = 0; y < RND_H; y++) for (int x = 0; x < RND_W; x++) {
            uint32_t expect = before[y][x];
            if (x >= 4 && x < 10 && y >= 3 && y < 6) expect = before[y - 1][x - 2];
            if (rnd_raw(&fb, x, y) != expect) fails |= 1u << 7;
        }
        for (int y = 0; y < RND_H; y++) for (int x = 0; x < RND_W; x++) before[y][x] = rnd_raw(&fb, x, y);
        if (!gfx_ctx_blit(&fb, 2, 2, &fb, 4, 3, 6, 3)) fails |= 1u << 7;
        for (int y = 0; y < RND_H; y++) for (int x = 0; x < RND_W; x++) {
            uint32_t expect = before[y][x];
            if (x >= 2 && x < 8 && y >= 2 && y < 5) expect = before[y + 1][x + 2];
            if (rnd_raw(&fb, x, y) != expect) fails |= 1u << 7;
        }
    }

    /* invalid contexts */
    {
        fb_t bad;
        fb_reset(&bad);
        if (gfx_ctx_put_pixel(&bad, 0, 0, 0) || gfx_ctx_fill_rect(&bad, 0, 0, 1, 1, 0) ||
            gfx_ctx_line(&bad, 0, 0, 1, 1, 0) || gfx_ctx_rect_outline(&bad, 0, 0, 1, 1, 0) ||
            gfx_ctx_hline(&bad, 0, 0, 1, 0) || gfx_ctx_blit(&bad, 0, 0, &fb, 0, 0, 1, 1) ||
            gfx_ctx_blit(&fb, 0, 0, &bad, 0, 0, 1, 1) ||
            gfx_ctx_blend_pixel(&bad, 0, 0, 0, 128) || gfx_ctx_blend_rect(&bad, 0, 0, 1, 1, 0, 128)) fails |= 1u << 8;
    }

    /* alpha blending: 0 transparent, 255 opaque, 128 partial */
    memset(ram, 0, RND_BYTES);
    (void)gfx_ctx_put_pixel(&fb, 5, 5, 0x0000FF); /* blue destination */
    if (!gfx_ctx_blend_pixel(&fb, 5, 5, 0xFF0000, 0)) fails |= 1u << 9;
    if (rnd_raw(&fb, 5, 5) != 0x00FF0000u) fails |= 1u << 9; /* untouched blue */
    if (!gfx_ctx_blend_pixel(&fb, 5, 5, 0xFF0000, 255)) fails |= 1u << 9;
    if (rnd_raw(&fb, 5, 5) != 0x000000FFu) fails |= 1u << 9; /* fully red */
    memset(ram, 0, RND_BYTES);
    (void)gfx_ctx_put_pixel(&fb, 6, 6, 0x0000FF);
    if (!gfx_ctx_blend_pixel(&fb, 6, 6, 0xFF0000, 128)) fails |= 1u << 9;
    {
        uint32_t v = rnd_raw(&fb, 6, 6);
        uint32_t r = v & 0xFFu;
        uint32_t g = (v >> 8) & 0xFFu;
        uint32_t b = (v >> 16) & 0xFFu;
        if (r != 128u || g != 0u || b != 127u) fails |= 1u << 9;
    }
    memset(ram, 0, RND_BYTES);
    if (!gfx_ctx_blend_rect(&fb, 1, 1, 4, 4, 0xFFFFFF, 255)) fails |= 1u << 9;
    if (rnd_raw(&fb, 1, 1) != 0x00FFFFFFu || rnd_raw(&fb, 4, 4) != 0x00FFFFFFu) fails |= 1u << 9;
    if (rnd_raw(&fb, 5, 5) != 0) fails |= 1u << 9;

    /* BGR destination blending keeps the same logical color */
    {
        fb_t bgfb;
        if (!fb_init_ram(&bgfb, ram, RND_BYTES, RND_W, RND_H, RND_W * 4, FB_FORMAT_BGR, 0, 0, 0)) fails |= 1u << 10;
        memset(ram, 0, RND_BYTES);
        (void)gfx_ctx_put_pixel(&bgfb, 1, 1, 0x0000FF);
        if (!gfx_ctx_blend_pixel(&bgfb, 1, 1, 0xFF0000, 128)) fails |= 1u << 10;
        uint32_t v = rnd_raw(&bgfb, 1, 1);
        uint32_t b = v & 0xFFu;
        uint32_t g = (v >> 8) & 0xFFu;
        uint32_t r = (v >> 16) & 0xFFu;
        if (r != 128u || g != 0u || b != 127u) fails |= 1u << 10;
    }

    /* sentinels around the test buffer are intact */
    for (uint32_t i = 0; i < 64; i++) {
        if (g_rnd_ram[i] != RND_SENTINEL || g_rnd_ram[64 + RND_BYTES + i] != RND_SENTINEL) {
            fails |= 1u << 11;
            break;
        }
    }

    char detail[180];
    if (fails == 0) {
        ksnprintf(detail, sizeof(detail),
                  "pixel/rect/lines(all octants, clipped)/outline/blit(pitch, dims, formats, overlap)/blend(0,255,128, RGB+BGR) exact, sentinels intact");
    } else {
        ksnprintf(detail, sizeof(detail), "failure bitmask 0x%x", fails);
    }
    test_report(fails == 0, "rendering primitives", detail);
}
#define BB_W 32
#define BB_H 16
#define BB_DISP_PITCH 160
#define BB_BACK_PITCH 144
#define BB_DISP_BYTES (BB_DISP_PITCH * BB_H)
#define BB_BACK_BYTES (BB_BACK_PITCH * BB_H)
#define BB_SENTINEL 0x3C

static uint8_t g_bb_disp[BB_DISP_BYTES + 128];
static uint8_t g_bb_back[BB_BACK_BYTES + 128];

static uint32_t bb_get(const fb_t *fb, int x, int y)
{
    uint32_t v = 0;
    memcpy(&v, fb->base + (uint64_t)y * fb->pitch + (uint64_t)x * 4u, 4);
    return v;
}

static void bb_setup(fb_t *disp, fb_t *back, fb_format_t dfmt)
{
    memset(g_bb_disp, BB_SENTINEL, sizeof(g_bb_disp));
    memset(g_bb_back, BB_SENTINEL, sizeof(g_bb_back));
    memset(g_bb_disp + 64, 0, BB_DISP_BYTES);
    memset(g_bb_back + 64, 0, BB_BACK_BYTES);
    (void)fb_init_ram(disp, g_bb_disp + 64, BB_DISP_BYTES, BB_W, BB_H, BB_DISP_PITCH, dfmt, 0, 0, 0);
    (void)fb_init_ram(back, g_bb_back + 64, BB_BACK_BYTES, BB_W, BB_H, BB_BACK_PITCH, FB_FORMAT_RGB, 0, 0, 0);
}

static void test_backbuffer(void)
{
    unsigned fails = 0;
    fb_t disp;
    fb_t back;

    /* Full-screen presentation between different pitches. */
    bb_setup(&disp, &back, FB_FORMAT_RGB);
    for (int y = 0; y < BB_H; y++) {
        (void)gfx_ctx_hline(&back, 0, y, BB_W, ZX_RGB(y, y, y));
    }
    if (!fb_present(&disp, &back)) fails |= 1u << 0;
    for (int y = 0; y < BB_H && !(fails & (1u << 0)); y++) {
        const uint32_t expect = (uint32_t)y | ((uint32_t)y << 8) | ((uint32_t)y << 16);
        for (int x = 0; x < BB_W; x++) {
            if (bb_get(&disp, x, y) != expect) fails |= 1u << 0;
        }
        for (uint32_t pad = BB_W * 4u; pad < BB_DISP_PITCH; pad++) {
            if (disp.base[(uint64_t)y * disp.pitch + pad] != 0) fails |= 1u << 0;
        }
    }

    /* Partial presentation from damage, then damage cleared. */
    bb_setup(&disp, &back, FB_FORMAT_RGB);
    fb_damage_enable(&back, true);
    (void)gfx_ctx_fill_rect(&back, 5, 4, 3, 2, 0xFF0000);
    if (back.damage_count != 1 || !fb_damage_pending(&back)) fails |= 1u << 1;
    if (!fb_present(&disp, &back)) fails |= 1u << 1;
    if (back.damage_count != 0 || back.damage_overflow) fails |= 1u << 1;
    for (int y = 0; y < BB_H; y++) {
        for (int x = 0; x < BB_W; x++) {
            const bool inside = x >= 5 && x < 8 && y >= 4 && y < 6;
            const uint32_t v = bb_get(&disp, x, y);
            if (inside && v != 0x000000FFu) fails |= 1u << 1;
            if (!inside && v != 0) fails |= 1u << 1;
        }
    }
    /* Nothing pending: presentation is a successful no-op. */
    if (!fb_present(&disp, &back)) fails |= 1u << 1;

    /* Damage registration, clipping and merging. */
    bb_setup(&disp, &back, FB_FORMAT_RGB);
    fb_damage_enable(&back, true);
    fb_damage_add(&back, -10, -10, 15, 15);
    if (back.damage_count != 1 || back.damage[0].x != 0 || back.damage[0].y != 0 ||
        back.damage[0].w != 5 || back.damage[0].h != 5) fails |= 1u << 2;
    fb_damage_add(&back, 5, 0, 4, 5); /* adjacent: merges */
    if (back.damage_count != 1 || back.damage[0].w != 9) fails |= 1u << 2;
    fb_damage_add(&back, 20, 10, 5, 5);
    if (back.damage_count != 2) fails |= 1u << 2;
    /* a bridging rectangle merges two separate regions into one */
    fb_damage_clear(&back);
    fb_damage_add(&back, 0, 0, 2, 2);
    fb_damage_add(&back, 10, 0, 2, 2);
    if (back.damage_count != 2) fails |= 1u << 14;
    fb_damage_add(&back, 2, 0, 8, 2);
    if (back.damage_count != 1 || back.damage[0].w != 12 || back.damage[0].h != 2) fails |= 1u << 14;
    fb_damage_clear(&back);
    fb_damage_add(&back, 0, 0, 2, 2);
    fb_damage_add(&back, 20, 10, 5, 5);
    if (back.damage_count != 2) fails |= 1u << 2;
    fb_damage_add(&back, 1000, 1000, 5, 5); /* fully outside: ignored */
    if (back.damage_count != 2) fails |= 1u << 2;
    fb_damage_clear(&back);
    if (fb_damage_pending(&back)) fails |= 1u << 2;
    /* A non-tracking context records nothing. */
    fb_damage_enable(&back, false);
    fb_damage_add(&back, 1, 1, 2, 2);
    if (back.damage_count != 0) fails |= 1u << 2;

    /* Capacity overflow degrades to full-screen presentation. */
    bb_setup(&disp, &back, FB_FORMAT_RGB);
    fb_damage_enable(&back, true);
    for (int i = 0; i < FB_DAMAGE_MAX; i++) {
        fb_damage_add(&back, i * 2, 0, 1, 1);
    }
    if (back.damage_count != FB_DAMAGE_MAX) fails |= 1u << 3;
    fb_damage_add(&back, 31, 15, 1, 1);
    if (!back.damage_overflow) fails |= 1u << 3;
    (void)gfx_ctx_hline(&back, 0, 8, BB_W, 0x00FF00);
    if (!fb_present(&disp, &back)) fails |= 1u << 3;
    if (bb_get(&disp, 0, 8) != 0x0000FF00u || bb_get(&disp, 31, 8) != 0x0000FF00u) fails |= 1u << 3;

    /* Failed presentation keeps the pending damage. */
    bb_setup(&disp, &back, FB_FORMAT_RGB);
    fb_damage_enable(&back, true);
    (void)gfx_ctx_put_pixel(&back, 2, 2, 0xFFFFFF);
    fb_t bad;
    fb_reset(&bad);
    if (fb_present(&bad, &back)) fails |= 1u << 4;
    if (back.damage_count != 1) fails |= 1u << 4;
    if (fb_present(&disp, &back) != true || back.damage_count != 0) fails |= 1u << 4;

    /* Invalid contexts are rejected. */
    if (fb_present(NULL, &back) || fb_present(&disp, NULL) ||
        fb_present(&bad, NULL)) fails |= 1u << 5;
    if (fb_copy_rect(&disp, -1, 0, &back, 0, 0, 2, 2)) fails |= 1u << 5;
    if (fb_copy_rect(&disp, BB_W - 1, 0, &back, 0, 0, 2, 2)) fails |= 1u << 5;

    /* Presentation converts between channel layouts. */
    bb_setup(&disp, &back, FB_FORMAT_BGR);
    (void)gfx_ctx_put_pixel(&back, 1, 1, 0xFF0000);
    if (!fb_present(&disp, &back)) fails |= 1u << 6;
    if (bb_get(&disp, 1, 1) != 0x00FF0000u) fails |= 1u << 6; /* red at byte 2 */

    /* Live back-buffer lifecycle: draw goes to the back buffer, the live
     * framebuffer is untouched, release returns the pages. */
    {
        mem_stats_t m0, m1;
        gfx_backbuffer_release(); /* the boot already enabled it */
        wait_threads_idle();
        pmm_stats(&m0);
        uint8_t *const live_base = (uint8_t *)gfx_context()->base;
        uint8_t live_before[4];
        memcpy(live_before, live_base, 4);
        if (!gfx_backbuffer_init()) {
            fails |= 1u << 7;
        } else {
            if (!gfx_using_backbuffer()) fails |= 1u << 7;
            const fb_t *active = gfx_context();
            if (active->base == live_base) fails |= 1u << 7;
            gfx_fill_rect(0, 0, 2, 2, 0xFF00FF);
            uint32_t backv = 0;
            memcpy(&backv, active->base, 4);
            if (backv != fb_pack(active, 0xFF00FF)) fails |= 1u << 7;
            if (memcmp(live_before, live_base, 4) != 0) fails |= 1u << 7;
            gfx_backbuffer_release();
            if (gfx_using_backbuffer()) fails |= 1u << 7;
            if (!gfx_present()) fails |= 1u << 7; /* direct mode: no-op success */
        }
        pmm_stats(&m1);
        if (m1.alloc_pages != m0.alloc_pages) fails |= 1u << 7;
        /* repeated initialization and release must not lose pages */
        for (int i = 0; i < 4; i++) {
            if (!gfx_backbuffer_init()) fails |= 1u << 7;
            gfx_backbuffer_release();
        }
        pmm_stats(&m1);
        if (m1.alloc_pages != m0.alloc_pages) fails |= 1u << 7;
        (void)gfx_backbuffer_init(); /* restore double buffering */
    }

    /* Sentinels around both RAM buffers are intact. */
    for (uint32_t i = 0; i < 64; i++) {
        if (g_bb_disp[i] != BB_SENTINEL || g_bb_disp[64 + BB_DISP_BYTES + i] != BB_SENTINEL ||
            g_bb_back[i] != BB_SENTINEL || g_bb_back[64 + BB_BACK_BYTES + i] != BB_SENTINEL) {
            fails |= 1u << 8;
            break;
        }
    }

    char detail[180];
    if (fails == 0) {
        ksnprintf(detail, sizeof(detail),
                  "full/partial present with independent pitches, damage add/clip/merge/capacity overflow, failure retention, format conversion, live lifecycle + page release");
    } else {
        ksnprintf(detail, sizeof(detail), "failure bitmask 0x%x", fails);
    }
    test_report(fails == 0, "back buffer + presentation + damage", detail);
}
typedef struct {
    int draws;
    int scrolls;
    int clears;
    int cursor_calls;
    int presents;
    char last_ch;
    int last_row;
    int last_col;
    uint32_t last_fg;
    int clear_col;
    int clear_count;
    int cur_row;
    int cur_col;
} term_mock_t;

static term_mock_t g_mock;

static void mock_draw(void *ctx, int row, int col, char ch, uint32_t fg, uint32_t bg)
{
    term_mock_t *m = (term_mock_t *)ctx;
    (void)bg;
    m->draws++;
    m->last_ch = ch;
    m->last_row = row;
    m->last_col = col;
    m->last_fg = fg;
}

static void mock_clear_cells(void *ctx, int row, int col, int count, uint32_t bg)
{
    term_mock_t *m = (term_mock_t *)ctx;
    (void)row;
    (void)bg;
    m->clear_col = col;
    m->clear_count = count;
}

static void mock_scroll(void *ctx, int lines, uint32_t bg)
{
    term_mock_t *m = (term_mock_t *)ctx;
    (void)lines;
    (void)bg;
    m->scrolls++;
}

static void mock_clear_screen(void *ctx, uint32_t bg)
{
    term_mock_t *m = (term_mock_t *)ctx;
    (void)bg;
    m->clears++;
}

static void mock_cursor(void *ctx, int row, int col)
{
    term_mock_t *m = (term_mock_t *)ctx;
    m->cursor_calls++;
    m->cur_row = row;
    m->cur_col = col;
}

static void mock_present(void *ctx)
{
    term_mock_t *m = (term_mock_t *)ctx;
    m->presents++;
}

static const terminal_backend_t g_mock_ops = {
    .draw_cell = mock_draw,
    .clear_cells = mock_clear_cells,
    .scroll_up = mock_scroll,
    .clear_screen = mock_clear_screen,
    .cursor = mock_cursor,
    .present = mock_present,
};

static int g_backend_presents;

static void count_present(void *ctx)
{
    (void)ctx;
    g_backend_presents++;
}

static uint32_t ram_pixel(const fb_t *fb, int x, int y)
{
    uint32_t v = 0;
    memcpy(&v, fb->base + (uint64_t)y * fb->pitch + (uint64_t)x * 4u, 4);
    return v;
}

static void test_terminal(void)
{
    unsigned fails = 0;
    terminal_t term;

    /* ---------------- terminal core with a mock backend ---------------- */
    memset(&g_mock, 0, sizeof(g_mock));
    terminal_init(&term, &g_mock_ops, &g_mock, 20, 5);
    if (term.cols != 20 || term.rows != 5) fails |= 1u << 0;
    terminal_putc(&term, 'A');
    if (g_mock.draws != 1 || g_mock.last_ch != 'A' || g_mock.last_row != 0 || g_mock.last_col != 0) fails |= 1u << 1;
    if (g_mock.cur_row != 0 || g_mock.cur_col != 1 || g_mock.presents != 1) fails |= 1u << 1;
    terminal_putc(&term, '\n');
    if (term.cur_row != 1 || term.cur_col != 0) fails |= 1u << 1;
    terminal_putc(&term, '\b');
    if (term.cur_col != 0) fails |= 1u << 1;

    terminal_init(&term, &g_mock_ops, &g_mock, 20, 5);
    for (int i = 0; i < 20; i++) {
        terminal_putc(&term, 'x');
    }
    if (term.cur_row != 1 || term.cur_col != 0) fails |= 1u << 2; /* wrap */

    memset(&g_mock, 0, sizeof(g_mock));
    terminal_init(&term, &g_mock_ops, &g_mock, 20, 2);
    terminal_putc(&term, '\n');
    terminal_putc(&term, '\n');
    if (g_mock.scrolls != 1 || term.cur_row != 1) fails |= 1u << 3;
    terminal_putc(&term, '\n');
    if (g_mock.scrolls != 2 || term.cur_row != 1) fails |= 1u << 3;

    memset(&g_mock, 0, sizeof(g_mock));
    terminal_init(&term, &g_mock_ops, &g_mock, 20, 5);
    terminal_putc(&term, '\t');
    if (g_mock.draws != 8 || term.cur_col != 8) fails |= 1u << 4; /* tab stop */
    terminal_putc(&term, 'x');
    terminal_putc(&term, '\t');
    if (term.cur_col != 16) fails |= 1u << 4;

    terminal_init(&term, &g_mock_ops, &g_mock, 20, 5);
    terminal_putc(&term, 'A');
    terminal_clear(&term);
    if (g_mock.clears != 1 || term.cur_row != 0 || term.cur_col != 0) fails |= 1u << 5;
    terminal_move_cursor(&term, 2, 5);
    terminal_clear_line(&term);
    if (g_mock.clear_col != 5 || g_mock.clear_count != 15) fails |= 1u << 5;
    terminal_move_cursor(&term, 99, 99);
    if (term.cur_row != 4 || term.cur_col != 19) fails |= 1u << 5;

    terminal_set_color(&term, 0xFF0000);
    terminal_putc(&term, 'Z');
    if (g_mock.last_fg != 0xFF0000u || terminal_color(&term) != 0xFF0000u) fails |= 1u << 6;

    memset(&g_mock, 0, sizeof(g_mock));
    terminal_init(&term, &g_mock_ops, &g_mock, 0, 0); /* inert without dimensions */
    terminal_putc(&term, 'A');
    terminal_clear(&term);
    if (g_mock.draws != 0 || g_mock.clears != 0) fails |= 1u << 7;

    /* ---------------- backend over a RAM framebuffer ---------------- */
    static uint8_t ram[64 * 64 * 4 + 128];
    memset(ram, 0x5A, sizeof(ram));
    fb_t rfb;
    if (!fb_init_ram(&rfb, ram + 64, 64 * 64 * 4, 64, 64, 64 * 4, FB_FORMAT_RGB, 0, 0, 0)) fails |= 1u << 8;

    g_backend_presents = 0;
    con_backend_t b;
    con_backend_init(&b, &rfb, &rfb, 0, 0, 8, 4, 0, 0, count_present);
    terminal_t tt;
    terminal_init(&tt, &g_con_backend_ops, &b, 8, 4);
    terminal_set_color(&tt, 0xFFFFFF);
    terminal_set_background(&tt, ZX_COLOR_BG);
    terminal_putc(&tt, 'A');
    /* 'A' row 2 of the font is 0x18: pixels x=3,4 at y=2. */
    if (ram_pixel(&rfb, 3, 2) != fb_pack(&rfb, 0xFFFFFF)) fails |= 1u << 8;
    if (ram_pixel(&rfb, 0, 0) != fb_pack(&rfb, ZX_COLOR_BG)) fails |= 1u << 8;
    if (g_backend_presents != 1) fails |= 1u << 8; /* presented after the update */

    const uint32_t accent = fb_pack(&rfb, ZX_COLOR_ACCENT);
    if (ram_pixel(&rfb, 8, 15) != accent) fails |= 1u << 9; /* cursor under (0,1) */
    terminal_move_cursor(&tt, 1, 1);
    if (ram_pixel(&rfb, 8, 15) != fb_pack(&rfb, ZX_COLOR_BG)) fails |= 1u << 9; /* old cursor erased */
    if (ram_pixel(&rfb, 8, 31) != accent) fails |= 1u << 9; /* new cursor drawn */

    terminal_move_cursor(&tt, 0, 0);
    terminal_clear_line(&tt);
    if (ram_pixel(&rfb, 3, 2) != fb_pack(&rfb, ZX_COLOR_BG)) fails |= 1u << 10; /* row cleared */

    g_backend_presents = 0;
    b.direct = true;
    terminal_putc(&tt, 'B');
    b.direct = false;
    if (g_backend_presents != 0) fails |= 1u << 11; /* panic path never presents */

    /* Status bars are outside the terminal area and stay untouched. */
    con_backend_t bb;
    con_backend_init(&bb, &rfb, &rfb, 0, 16, 8, 2, 16, 8, count_present);
    con_backend_draw_bars(&bb);
    if (ram_pixel(&rfb, 10, 14) != fb_pack(&rfb, ZX_COLOR_BAR)) fails |= 1u << 12;
    static uint8_t bar_before[16 * 64 * 4];
    memcpy(bar_before, rfb.base, sizeof(bar_before));
    terminal_t bt;
    terminal_init(&bt, &g_con_backend_ops, &bb, 8, 2);
    terminal_set_color(&bt, 0xFFFFFF);
    terminal_set_background(&bt, ZX_COLOR_BG);
    terminal_putc(&bt, 'C');
    if (memcmp(bar_before, rfb.base, sizeof(bar_before)) != 0) fails |= 1u << 12;

    /* Sentinels around the RAM buffer. */
    for (uint32_t i = 0; i < 64; i++) {
        if (ram[i] != 0x5A || ram[64 + 64 * 64 * 4 + i] != 0x5A) {
            fails |= 1u << 13;
            break;
        }
    }

    /* ---------------- integration with the live console ---------------- */
    if (console_cols() <= 0 || console_rows() <= 0) fails |= 1u << 14;
    con_write("T");
    if (gfx_using_backbuffer() && fb_damage_pending((fb_t *)gfx_context())) {
        fails |= 1u << 14; /* presented, so no pending damage */
    }
    if (gfx_using_backbuffer() && gfx_context()->base == gfx_live_context()->base) {
        fails |= 1u << 15; /* panic target is independent of the back buffer */
    }

    char detail[190];
    if (fails == 0) {
        ksnprintf(detail, sizeof(detail),
                  "terminal advance/newline/wrap/scroll/tab/clear/attributes/degenerate, backend glyph+cursor+clear+direct+bars on RAM fb, damage drained");
    } else {
        ksnprintf(detail, sizeof(detail), "failure bitmask 0x%x", fails);
    }
    test_report(fails == 0, "terminal core + console backend", detail);
}
static void test_benchmarks(void)
{
    static gfx_bench_result_t results[GFX_BENCH_MAX];
    unsigned fails = 0;
    uint64_t khz = 0;

    const uint32_t n = gfx_bench_run(results, GFX_BENCH_MAX, 4, &khz);
    if (n < 8) fails |= 1u;
    if (khz == 0) fails |= 2u;
    for (uint32_t i = 0; i < n; i++) {
        if (!results[i].valid || results[i].cycles == 0 || results[i].iterations == 0 ||
            results[i].name == NULL) fails |= 4u;
    }

    /* Invalid inputs are rejected, not crashed on. */
    if (gfx_bench_run(NULL, GFX_BENCH_MAX, 4, &khz) != 0) fails |= 8u;
    if (gfx_bench_run(results, 0, 4, &khz) != 0) fails |= 8u;
    /* scale 0 is treated as 1 */
    if (gfx_bench_run(results, 1, 0, &khz) != 1 || !results[0].valid) fails |= 16u;
    /* An unavailable timing source degrades to zero, never divides by zero. */
    if (gfx_bench_ns_per_op(1000, 10, 0) != 0 || gfx_bench_mib_per_s(1000, 10, 0) != 0) fails |= 32u;
    if (gfx_bench_ns_per_op(1000, 0, 1000) != 0 || gfx_bench_mib_per_s(0, 10, 1000) != 0) fails |= 32u;
    /* Known conversions: 2310 cycles at 2310 kHz = 1 ms; 1 MiB in 1 ms = 1000 MiB/s. */
    if (gfx_bench_ns_per_op(2310, 1, 2310) != 1000000ull) fails |= 64u;
    if (gfx_bench_mib_per_s(1048576, 1000, 1000) != 1000ull) fails |= 64u;

    char detail[170];
    if (fails == 0) {
        ksnprintf(detail, sizeof(detail),
                  "%u benchmarks executed and output-validated (TSC %llu kHz), invalid inputs and missing timing source handled",
                  (unsigned)n, (unsigned long long)khz);
    } else {
        ksnprintf(detail, sizeof(detail), "failure bitmask 0x%x", fails);
    }
    test_report(fails == 0, "rendering benchmarks", detail);
}
static void test_mouse(void)
{
    mouse_decoder_t dec;
    mouse_packet_t pkt;
    unsigned fails = 0;

    /* Assembles a packet over three bytes. */
    mouse_decoder_init(&dec);
    if (mouse_decode(&dec, 0x08, &pkt) != 0) fails |= 1u;
    if (mouse_decode(&dec, 5, &pkt) != 0) fails |= 1u;
    if (mouse_decode(&dec, 3, &pkt) != 1) fails |= 1u;
    if (pkt.dx != 5 || pkt.dy != 3 || pkt.buttons != 0) fails |= 1u;

    /* Negative movement is sign extended from the flag bits. */
    mouse_decoder_init(&dec);
    (void)mouse_decode(&dec, 0x38, &pkt); /* sync + X sign + Y sign */
    (void)mouse_decode(&dec, 0xF0, &pkt);
    if (mouse_decode(&dec, 0x10, &pkt) != 1) fails |= 2u;
    if (pkt.dx != -16 || pkt.dy != -240) fails |= 2u;

    /* Zero movement. */
    mouse_decoder_init(&dec);
    (void)mouse_decode(&dec, 0x08, &pkt);
    (void)mouse_decode(&dec, 0, &pkt);
    if (mouse_decode(&dec, 0, &pkt) != 1 || pkt.dx != 0 || pkt.dy != 0) fails |= 4u;

    /* Button transitions. */
    mouse_decoder_init(&dec);
    (void)mouse_decode(&dec, 0x09, &pkt);
    (void)mouse_decode(&dec, 0, &pkt);
    if (mouse_decode(&dec, 0, &pkt) != 1 || pkt.buttons != INPUT_BTN_LEFT) fails |= 8u;
    (void)mouse_decode(&dec, 0x0A, &pkt);
    (void)mouse_decode(&dec, 0, &pkt);
    if (mouse_decode(&dec, 0, &pkt) != 1 || pkt.buttons != INPUT_BTN_RIGHT) fails |= 8u;
    (void)mouse_decode(&dec, 0x0C, &pkt);
    (void)mouse_decode(&dec, 0, &pkt);
    if (mouse_decode(&dec, 0, &pkt) != 1 || pkt.buttons != INPUT_BTN_MIDDLE) fails |= 8u;

    /* Overflow flags. */
    mouse_decoder_init(&dec);
    (void)mouse_decode(&dec, 0x48, &pkt);
    (void)mouse_decode(&dec, 0, &pkt);
    if (mouse_decode(&dec, 0, &pkt) != 1 || !pkt.overflow_x || pkt.overflow_y) fails |= 16u;
    mouse_decoder_init(&dec);
    (void)mouse_decode(&dec, 0x88, &pkt);
    (void)mouse_decode(&dec, 0, &pkt);
    if (mouse_decode(&dec, 0, &pkt) != 1 || pkt.overflow_x || !pkt.overflow_y) fails |= 16u;

    /* Resynchronization: a first byte without the sync bit is dropped, and the
     * next well-formed packet still decodes. */
    mouse_decoder_init(&dec);
    if (mouse_decode(&dec, 0x07, &pkt) != -1) fails |= 32u;
    (void)mouse_decode(&dec, 0x08, &pkt);
    (void)mouse_decode(&dec, 1, &pkt);
    if (mouse_decode(&dec, 2, &pkt) != 1 || pkt.dx != 1 || pkt.dy != 2) fails |= 32u;

    /* Incomplete packets produce nothing. */
    mouse_decoder_init(&dec);
    if (mouse_decode(&dec, 0x08, &pkt) != 0 || mouse_decode(&dec, 1, &pkt) != 0) fails |= 64u;

    char detail[170];
    if (fails == 0) {
        ksnprintf(detail, sizeof(detail),
                  "3-byte assembly, signed deltas, zero move, button transitions, overflow flags, resync, incomplete packets");
    } else {
        ksnprintf(detail, sizeof(detail), "failure bitmask 0x%x", fails);
    }
    test_report(fails == 0, "mouse packet decoding", detail);
}

static void test_input_ring(void)
{
    input_event_t ev;
    unsigned fails = 0;

    while (input_pop(&ev)) {
    }
    if (input_pop(&ev) != 0) fails |= 1u;

    input_push_key('a', 1);
    if (input_pop(&ev) != 1 || ev.type != INPUT_EV_KEY || ev.code != 'a' || ev.value != 1) fails |= 2u;
    if (input_pop(&ev) != 0) fails |= 2u;

    for (uint32_t i = 0; i < 10; i++) {
        input_push_key((uint16_t)('0' + i), 1);
    }
    for (uint32_t i = 0; i < 10; i++) {
        if (input_pop(&ev) != 1 || ev.code != '0' + i) fails |= 4u;
    }

    /* Wraparound of the ring indices. */
    for (uint32_t k = 0; k < 200; k++) {
        input_push_key(0x41, 1);
        if (input_pop(&ev) != 1) fails |= 8u;
    }

    /* Full ring: the newest events are dropped and counted, queued ones stay
     * intact and ordered. */
    while (input_pop(&ev)) {
    }
    const uint32_t before = input_overflow_count();
    for (uint32_t i = 0; i < INPUT_RING_SIZE + 8; i++) {
        input_push_key((uint16_t)i, 1);
    }
    if (input_pending() != INPUT_RING_SIZE - 1) fails |= 16u;
    if (input_overflow_count() != before + 9) fails |= 16u;
    for (uint32_t i = 0; i < INPUT_RING_SIZE - 1; i++) {
        if (input_pop(&ev) != 1 || ev.code != i) fails |= 16u;
    }
    if (input_pop(&ev) != 0) fails |= 16u;

    /* Keyboard and pointer events coexist in one ring. */
    input_pointer_update(3, 4, INPUT_BTN_LEFT);
    input_push_key('z', 0);
    input_pointer_update(0, 0, 0);
    if (input_pop(&ev) != 1 || ev.type != INPUT_EV_POINTER || ev.dx != 3 || ev.dy != 4) fails |= 32u;
    if (input_pop(&ev) != 1 || ev.type != INPUT_EV_BUTTON || ev.code != INPUT_BTN_LEFT || ev.value != 1) fails |= 32u;
    if (input_pop(&ev) != 1 || ev.type != INPUT_EV_KEY || ev.code != 'z' || ev.value != 0) fails |= 32u;
    if (input_pop(&ev) != 1 || ev.type != INPUT_EV_POINTER || ev.buttons != 0) fails |= 32u;
    if (input_pop(&ev) != 1 || ev.type != INPUT_EV_BUTTON || ev.code != INPUT_BTN_LEFT || ev.value != 0) fails |= 32u;

    char detail[170];
    if (fails == 0) {
        ksnprintf(detail, sizeof(detail),
                  "empty, single, ordered batch, wraparound, overflow (newest dropped, count), keyboard+pointer coexistence");
    } else {
        ksnprintf(detail, sizeof(detail), "failure bitmask 0x%x", fails);
    }
    test_report(fails == 0, "input event ring", detail);
}

static void test_pointer(void)
{
    static uint8_t pram[64 * 48 * 4 + 128];
    static uint8_t clean[64 * 48 * 4];
    fb_t rfb;
    pointer_t ptr;
    unsigned fails = 0;
    uint32_t v = 0;

    memset(pram, 0x5A, sizeof(pram));
    memset(pram + 64, 0, 64 * 48 * 4);
    if (!fb_init_ram(&rfb, pram + 64, 64 * 48 * 4, 64, 48, 64 * 4, FB_FORMAT_RGB, 0, 0, 0)) fails |= 1u;
    memcpy(clean, rfb.base, sizeof(clean));

    pointer_init(&ptr, &rfb, 10, 10);
    if (ptr.x != 10 || ptr.y != 10) fails |= 1u;
    pointer_composite(&ptr);
    if (!fb_get_pixel(&rfb, 10, 10, &v) || v != fb_pack(&rfb, 0x000000)) fails |= 2u; /* outline */
    if (!fb_get_pixel(&rfb, 11, 12, &v) || v != fb_pack(&rfb, 0xFFFFFF)) fails |= 2u; /* fill */

    /* Move: the old area is restored pixel-exactly. */
    pointer_move(&ptr, 20, 10); /* non-overlapping, so the restore is exact */
    pointer_redraw(&ptr);
    if (ptr.x != 30 || ptr.y != 20) fails |= 4u;
    for (int r = 0; r < POINTER_H; r++) {
        for (int c = 0; c < POINTER_W; c++) {
            const uint32_t old = *(uint32_t *)(rfb.base + (uint64_t)(10 + r) * rfb.pitch + (uint64_t)(10 + c) * 4u);
            const uint32_t ref = *(uint32_t *)(clean + (uint64_t)(10 + r) * rfb.pitch + (uint64_t)(10 + c) * 4u);
            if (old != ref) fails |= 4u;
        }
    }

    /* Every edge clamps. */
    pointer_move(&ptr, -1000, -1000);
    if (ptr.x != 0 || ptr.y != 0) fails |= 8u;
    pointer_move(&ptr, 100000, 100000);
    if (ptr.x != 64 - POINTER_W || ptr.y != 48 - POINTER_H) fails |= 8u;
    pointer_set(&ptr, 0x7FFFFFFF, 0x7FFFFFFF);
    if (ptr.x != 64 - POINTER_W || ptr.y != 48 - POINTER_H) fails |= 8u;
    pointer_set(&ptr, -0x7FFFFFFF, -0x7FFFFFFF);
    if (ptr.x != 0 || ptr.y != 0) fails |= 8u;

    /* Repeated movement never corrupts the saved background. */
    for (int i = 0; i < 200; i++) {
        pointer_move(&ptr, (i % 7) - 3, (i % 5) - 2);
        pointer_redraw(&ptr);
    }
    pointer_hide(&ptr);
    if (memcmp(rfb.base, clean, sizeof(clean)) != 0) fails |= 16u;

    /* Damage is registered for the overlay and for the move. */
    fb_damage_enable(&rfb, true);
    pointer_composite(&ptr);
    pointer_move(&ptr, 3, 3);
    pointer_redraw(&ptr);
    if (!fb_damage_pending(&rfb)) fails |= 32u;
    fb_damage_clear(&rfb);
    pointer_hide(&ptr);
    fb_damage_enable(&rfb, false);

    /* A different pitch is honored (width 16, pitch 16*4 + 8). */
    static uint8_t pram2[16 * 16 * 4 + 512];
    fb_t pfb;
    memset(pram2, 0, sizeof(pram2));
    if (!fb_init_ram(&pfb, pram2, sizeof(pram2), 16, 16, 16 * 4 + 8, FB_FORMAT_RGB, 0, 0, 0)) fails |= 64u;
    pointer_t p2;
    pointer_init(&p2, &pfb, 2, 2);
    pointer_composite(&p2);
    if (!fb_get_pixel(&pfb, 2, 2, &v) || v != fb_pack(&pfb, 0x000000)) fails |= 64u;
    if (!fb_get_pixel(&pfb, 3, 4, &v) || v != fb_pack(&pfb, 0xFFFFFF)) fails |= 64u;

    /* Sentinels around the RAM buffer. */
    for (uint32_t i = 0; i < 64; i++) {
        if (pram[i] != 0x5A || pram[64 + 64 * 48 * 4 + i] != 0x5A) {
            fails |= 128u;
            break;
        }
    }

    char detail[180];
    if (fails == 0) {
        ksnprintf(detail, sizeof(detail),
                  "init, sprite pixels, move restores old area, all edges clamp, 200 moves, hide leaves a clean buffer, damage, pitch != width, sentinels");
    } else {
        ksnprintf(detail, sizeof(detail), "failure bitmask 0x%x", fails);
    }
    test_report(fails == 0, "pointer overlay", detail);
}
static void test_shm_display(void)
{
    unsigned fails = 0;
    mem_stats_t m0, m1;
    shm_result_t r;

    wait_threads_idle();
    pmm_stats(&m0);

    /* --- shared memory --- */
    if (shm_create(0, paging_kernel_root(), 0, &r) != SHM_EINVAL) fails |= 1u << 0;
    if (shm_create(SHM_MAX_BYTES + 1u, paging_kernel_root(), 0, &r) != SHM_EINVAL) fails |= 1u << 0;
    if (shm_map(0xDEADBEEFull, paging_kernel_root(), 0, &r) != SHM_EBADF) fails |= 1u << 1;

    if (shm_create(3u * PAGE_SIZE, paging_kernel_root(), 0, &r) != SHM_OK) {
        fails |= 1u << 2;
    } else {
        const uint64_t handle = r.handle;
        uint8_t *p = (uint8_t *)(uintptr_t)r.address;
        if (r.size != 3u * PAGE_SIZE || r.refs != 1) fails |= 1u << 2;
        memcpy(p, "hello", 6);
        if (memcmp(p, "hello", 6) != 0) fails |= 1u << 2;

        process_t *proc = process_create("shm-user");
        if (proc == NULL) {
            fails |= 1u << 3;
        } else {
            if (shm_map(handle, proc->pml4, proc->pid, &r) != SHM_OK || r.refs != 2) fails |= 1u << 3;
            process_enter(proc);
            if (memcmp((const void *)(uintptr_t)r.address, "hello", 6) != 0) fails |= 1u << 3;
            process_enter(process_kernel());
            if (shm_unmap(handle, proc->pml4, proc->pid) != SHM_OK) fails |= 1u << 4;
            if (shm_map(handle, proc->pml4, proc->pid, &r) != SHM_OK) fails |= 1u << 4;
            process_exit(proc);
            (void)shm_info(handle, &r);
            if (r.refs != 1) fails |= 1u << 4;
        }
        if (shm_unmap(handle, paging_kernel_root(), 0) != SHM_OK) fails |= 1u << 5;
        if (shm_info(handle, &r) != SHM_EBADF) fails |= 1u << 5;
    }

    /* Pool bound and stale-handle protection. */
    uint64_t handles[SHM_MAX_OBJECTS];
    uint32_t made = 0;
    for (; made < SHM_MAX_OBJECTS; made++) {
        if (shm_create(PAGE_SIZE, paging_kernel_root(), 0, &r) != SHM_OK) break;
        handles[made] = r.handle;
    }
    if (made != SHM_MAX_OBJECTS) fails |= 1u << 6;
    if (shm_create(PAGE_SIZE, paging_kernel_root(), 0, &r) != SHM_EMFILE) fails |= 1u << 6;
    for (uint32_t i = 0; i < made; i++) {
        (void)shm_unmap(handles[i], paging_kernel_root(), 0);
    }
    if (shm_create(PAGE_SIZE, paging_kernel_root(), 0, &r) != SHM_OK) {
        fails |= 1u << 6;
    } else {
        const uint64_t reused = r.handle;
        bool stale_ok = true;
        for (uint32_t i = 0; i < made; i++) {
            if ((handles[i] & 0xFFFFFFFFu) == (reused & 0xFFFFFFFFu) &&
                shm_info(handles[i], &r) != SHM_EBADF) stale_ok = false;
        }
        if (!stale_ok) {
            kprintf("[shm] stale handle survived: reused=%llx old0=%llx\n",
                    (unsigned long long)reused, (unsigned long long)handles[0]);
            fails |= 1u << 7;
        }
        (void)shm_unmap(reused, paging_kernel_root(), 0);
    }
    pmm_stats(&m1);
    if (m1.alloc_pages != m0.alloc_pages) fails |= 1u << 8;

    /* --- display output --- */
    display_info_t di;
    if (display_info(0, &di) != DISPLAY_OK || di.width == 0 || di.bpp != 4 ||
        di.pitch < di.width * 4 || di.owned != 0) fails |= 1u << 9;
    if (display_acquire(0, &di) != DISPLAY_OK || di.owned != 1) {
        fails |= 1u << 10;
    } else {
        shm_result_t sr;
        if (shm_create(PAGE_SIZE, paging_kernel_root(), 0, &sr) == SHM_OK) {
            uint8_t *src = (uint8_t *)(uintptr_t)sr.address;
            memset(src, 0xFF, 16 * 4);
            const int px = 8;
            const int py = 8;
            fb_t *live = (fb_t *)gfx_live_context();
            uint8_t saved[4][16];
            for (int row = 0; row < 4; row++) {
                memcpy(saved[row], live->base + (uint64_t)(py + row) * live->pitch + (uint64_t)px * 4u, 16);
            }
            if (display_present(0, sr.address, 16, (uint32_t)live->format, px, py, 4, 4) != DISPLAY_OK) {
                fails |= 1u << 11;
            }
            for (int row = 0; row < 4; row++) {
                const uint32_t *q = (const uint32_t *)(const void *)(live->base + (uint64_t)(py + row) * live->pitch + (uint64_t)px * 4u);
                for (int col = 0; col < 4; col++) {
                    if (q[col] != 0xFFFFFFFFu) fails |= 1u << 11;
                }
                memcpy(live->base + (uint64_t)(py + row) * live->pitch + (uint64_t)px * 4u, saved[row], 16);
            }
            if (display_present(0, sr.address, 8, (uint32_t)live->format, px, py, 4, 4) != DISPLAY_EINVAL) fails |= 1u << 12;
            if (display_present(0, sr.address, 16, (uint32_t)live->format, (int32_t)di.width - 2, py, 4, 4) != DISPLAY_EINVAL) fails |= 1u << 12;
            if (display_present(0, sr.address, 16, 99, px, py, 4, 4) != DISPLAY_EINVAL) fails |= 1u << 12;
            if (display_present(0, 0x1000, 16, (uint32_t)live->format, px, py, 4, 4) != DISPLAY_EINVAL) fails |= 1u << 12;
            if (display_present(12345, sr.address, 16, (uint32_t)live->format, px, py, 4, 4) != DISPLAY_EPERM) fails |= 1u << 13;
            (void)shm_unmap(sr.handle, paging_kernel_root(), 0);
        } else {
            fails |= 1u << 11;
        }
        /* Measured partial-present throughput (QEMU/TCG) on a 128x32 region,
         * saved and restored exactly. */
        shm_result_t big;
        if (shm_create(16u * PAGE_SIZE, paging_kernel_root(), 0, &big) == SHM_OK) {
            const int bw = 128;
            const int bh = 32;
            uint8_t *bsrc = (uint8_t *)(uintptr_t)big.address;
            memset(bsrc, 0x40, (size_t)bw * bh * 4u);
            static uint8_t saved_rows[32][128 * 4];
            fb_t *lf = (fb_t *)gfx_live_context();
            for (int row = 0; row < bh; row++) {
                memcpy(saved_rows[row], lf->base + (uint64_t)(400 + row) * lf->pitch + 400u * 4u, (size_t)bw * 4u);
            }
            const uint64_t t0 = rdtsc();
            const int prc = display_present(0, big.address, (uint32_t)bw * 4u, (uint32_t)lf->format,
                                           400, 400, bw, bh);
            const uint64_t t1 = rdtsc();
            for (int row = 0; row < bh; row++) {
                memcpy(lf->base + (uint64_t)(400 + row) * lf->pitch + 400u * 4u, saved_rows[row], (size_t)bw * 4u);
            }
            if (prc != DISPLAY_OK) fails |= 1u << 15;
            const uint64_t khz = timer_tsc_khz();
            if (khz != 0) {
                const uint64_t us = (t1 - t0) * 1000u / khz;
                kprintf("[display] %llu KiB present in %llu us\n",
                        (unsigned long long)((bw * bh * 4) / 1024), (unsigned long long)us);
            }
            (void)shm_unmap(big.handle, paging_kernel_root(), 0);
        } else {
            fails |= 1u << 15;
        }
        if (display_release(0) != DISPLAY_OK) fails |= 1u << 14;
    }
    if (display_info(0, &di) != DISPLAY_OK || di.owned != 0) fails |= 1u << 14;

    char detail[190];
    if (fails == 0) {
        ksnprintf(detail, sizeof(detail),
                  "create/map across processes visible, exit cleanup, refs, pool bound, stale handles, present verified + restored, invalid requests rejected, ownership");
    } else {
        ksnprintf(detail, sizeof(detail), "failure bitmask 0x%x", fails);
    }
    test_report(fails == 0, "shared memory + display", detail);
}
static int cmd_selftest(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    g_test_pass = 0;
    g_test_fail = 0;

    kprintf("\n");
    con_set_color(ZX_COLOR_ACCENT);
    kprintf("ZENOX kernel self-tests\n");
    con_reset_color();

    test_strings();
    test_framebuffer();
    test_pmm();
    test_heap();
    test_idt();
    test_timer();
    test_rtc();
    test_cpu();
    test_io();
    test_paging();
    test_protection();
    test_acpi();
    test_apic();
    test_smp();
    test_threads();
    test_preemption();
    test_sleep();
    test_mutex();
    test_wait_queue();
    test_process();
    test_tss();
    test_syscall();
    test_elf();
    test_usermode();
    test_simultaneous();
    test_syscall_fuzz();
    test_return_context();
    test_stress();
    test_soak();
    test_storage();
    test_fb();
    test_render();
    test_backbuffer();
    test_mouse();
    test_input_ring();
    test_pointer();
    test_shm_display();
    test_terminal();
    test_benchmarks();
    test_partition();
    test_fs();
    test_file_io();
    test_file_lifecycle();
    test_flush();
    test_mkdir();
    test_unlink();
    test_rename();
    test_pipe();
    test_truncate();
    test_lfn();
    test_fsck();
    test_vfs_hardening();
    test_fs_stress();
    test_vfs_exec();
    test_process_lifecycle();
    test_args();
    test_user_runtime();

    int cpp_failures = cpp_selftest();
    char cpp_detail[64];
    if (cpp_failures == 0) {
        ksnprintf(cpp_detail, sizeof(cpp_detail), "vtable, template, constexpr, new/delete");
    } else {
        ksnprintf(cpp_detail, sizeof(cpp_detail), "failure bitmask 0x%x", (unsigned)cpp_failures);
    }
    test_report(cpp_failures == 0, "C++ freestanding runtime", cpp_detail);

    kprintf("\n");
    if (g_test_fail == 0) {
        con_set_color(ZX_COLOR_GREEN);
    } else {
        con_set_color(ZX_COLOR_RED);
    }
    kprintf("SELFTEST COMPLETE: %d passed, %d failed\n", g_test_pass, g_test_fail);
    con_reset_color();
    refresh_status();
    return g_test_fail;
}

/* ================================================================== */
/* Line editor                                                         */
/* ================================================================== */
#define PROMPT_LEN   7 /* "zenox> " */
#define HIST_MAX     8
#define LINE_MAX     255
#define ARG_MAX      16

static char   g_line[LINE_MAX + 1];
static size_t g_line_len;
static size_t g_line_pos;
static int    g_prompt_row;
static int    g_serial_prev_len;

static char g_hist[HIST_MAX][LINE_MAX + 1];
static int  g_hist_count;
static int  g_hist_browse;
static char g_hist_scratch[LINE_MAX + 1];

static size_t line_max_len(void)
{
    int cols = console_cols();
    size_t max = (size_t)(cols - PROMPT_LEN - 2);
    if (max > LINE_MAX) {
        max = LINE_MAX;
    }
    return max;
}

static void print_prompt(void)
{
    con_set_color(ZX_COLOR_ACCENT);
    con_write("zenox");
    con_set_color(ZX_COLOR_TEXT);
    con_write("> ");
    g_prompt_row = console_cursor_row();
    g_serial_prev_len = 0;
}

static void fb_redraw_line(void)
{
    con_move_cursor(g_prompt_row, PROMPT_LEN);
    for (size_t i = 0; i < g_line_len; i++) {
        con_fb_putc(g_line[i], ZX_COLOR_TEXT);
    }
    con_clear_eol();
    con_move_cursor(g_prompt_row, (int)(PROMPT_LEN + g_line_pos));
}

static void serial_redraw_line(void)
{
    serial_write("\r");
    serial_write("zenox> ");
    serial_write(g_line);
    for (int i = (int)g_line_len; i < g_serial_prev_len; i++) {
        serial_putc(' ');
    }
    for (size_t i = g_line_pos; i < g_line_len; i++) {
        serial_putc('\b');
    }
    g_serial_prev_len = (int)g_line_len;
}

static void history_add(const char *s)
{
    if (g_hist_count > 0 && strcmp(g_hist[g_hist_count - 1], s) == 0) {
        return;
    }
    if (g_hist_count < HIST_MAX) {
        strcpy(g_hist[g_hist_count++], s);
    } else {
        memmove(g_hist[0], g_hist[1], (HIST_MAX - 1) * sizeof(g_hist[0]));
        strcpy(g_hist[HIST_MAX - 1], s);
    }
}

static void history_load(int index)
{
    const char *src = index >= g_hist_count ? g_hist_scratch : g_hist[index];
    size_t n = strlen(src);
    size_t max = line_max_len();
    if (n > max) {
        n = max;
    }
    memcpy(g_line, src, n);
    g_line_len = n;
    g_line[n] = '\0';
    g_line_pos = n;
    fb_redraw_line();
    serial_redraw_line();
}

static void history_nav(int dir)
{
    if (g_hist_count == 0) {
        return;
    }
    if (dir < 0) {
        if (g_hist_browse == g_hist_count) {
            strcpy(g_hist_scratch, g_line);
        }
        if (g_hist_browse > 0) {
            g_hist_browse--;
            history_load(g_hist_browse);
        }
    } else if (g_hist_browse < g_hist_count) {
        g_hist_browse++;
        history_load(g_hist_browse);
    }
}

static void line_insert(char c)
{
    if (g_line_len >= line_max_len()) {
        return;
    }
    if (g_line_pos == g_line_len) {
        g_line[g_line_len++] = c;
        g_line_pos++;
        g_line[g_line_len] = '\0';
        con_fb_putc(c, ZX_COLOR_TEXT);
        serial_putc(c);
        g_serial_prev_len++;
    } else {
        memmove(&g_line[g_line_pos + 1], &g_line[g_line_pos], g_line_len - g_line_pos + 1);
        g_line[g_line_pos] = c;
        g_line_len++;
        g_line_pos++;
        fb_redraw_line();
        serial_redraw_line();
    }
}

static void line_backspace(void)
{
    if (g_line_pos == 0) {
        return;
    }
    bool at_end = (g_line_pos == g_line_len);
    memmove(&g_line[g_line_pos - 1], &g_line[g_line_pos], g_line_len - g_line_pos + 1);
    g_line_len--;
    g_line_pos--;
    fb_redraw_line();
    if (at_end) {
        if (g_serial_prev_len > 0) {
            serial_write("\b \b");
            g_serial_prev_len--;
        }
    } else {
        serial_redraw_line();
    }
}

static void line_delete(void)
{
    if (g_line_pos >= g_line_len) {
        return;
    }
    memmove(&g_line[g_line_pos], &g_line[g_line_pos + 1], g_line_len - g_line_pos);
    g_line_len--;
    fb_redraw_line();
    serial_redraw_line();
}

static void line_move_pos(size_t new_pos)
{
    g_line_pos = new_pos;
    con_move_cursor(g_prompt_row, (int)(PROMPT_LEN + g_line_pos));
}

static void line_kill_to_end(void)
{
    g_line_len = g_line_pos;
    g_line[g_line_len] = '\0';
    fb_redraw_line();
    serial_redraw_line();
}

static void line_clear(void)
{
    g_line_len = 0;
    g_line_pos = 0;
    g_line[0] = '\0';
    fb_redraw_line();
    serial_redraw_line();
}

static void line_ctrl_c(void)
{
    con_write("^C\n");
    g_serial_prev_len = 0;
    g_line_len = 0;
    g_line_pos = 0;
    g_line[0] = '\0';
    print_prompt();
}

static void line_ctrl_l(void)
{
    serial_write("\r\n");
    console_clear();
    refresh_status();
    print_prompt();
    fb_redraw_line();
    serial_redraw_line();
}

static void tab_complete(void)
{
    if (g_line_pos != g_line_len) {
        return;
    }
    for (size_t i = 0; i < g_line_len; i++) {
        if (g_line[i] == ' ') {
            return;
        }
    }

    const char *matches[32];
    int count = 0;
    for (size_t i = 0; i < CMD_COUNT && count < 32; i++) {
        if (g_line_len == 0) {
            matches[count++] = g_cmds[i].name;
        } else if (strncmp(g_cmds[i].name, g_line, g_line_len) == 0) {
            matches[count++] = g_cmds[i].name;
        } else if (g_cmds[i].alias && strncmp(g_cmds[i].alias, g_line, g_line_len) == 0) {
            matches[count++] = g_cmds[i].alias;
        }
    }
    if (count == 0) {
        return;
    }
    if (count == 1) {
        const char *s = matches[0];
        for (size_t i = g_line_len; s[i]; i++) {
            line_insert(s[i]);
        }
        return;
    }

    size_t lcp = strlen(matches[0]);
    for (int k = 1; k < count; k++) {
        size_t j = 0;
        while (j < lcp && matches[k][j] && matches[k][j] == matches[0][j]) {
            j++;
        }
        lcp = j;
    }
    if (lcp > g_line_len) {
        for (size_t i = g_line_len; i < lcp; i++) {
            line_insert(matches[0][i]);
        }
        return;
    }

    /* Ambiguous: list the candidates on a fresh line and redraw the prompt. */
    con_putc('\n');
    for (int k = 0; k < count; k++) {
        con_set_color(ZX_COLOR_ACCENT);
        con_write(matches[k]);
        con_reset_color();
        con_write(k + 1 == count ? "\n" : "  ");
    }
    print_prompt();
    fb_redraw_line();
    serial_redraw_line();
}

/* ================================================================== */
/* Command execution                                                   */
/* ================================================================== */
static int tokenize(char *s, char *argv[], int max_args)
{
    int argc = 0;
    char *p = s;
    while (*p) {
        while (*p == ' ' || *p == '\t') {
            p++;
        }
        if (*p == '\0') {
            break;
        }
        if (argc >= max_args) {
            break;
        }
        if (*p == '"') {
            p++;
            argv[argc++] = p;
            while (*p && *p != '"') {
                p++;
            }
            if (*p == '"') {
                *p++ = '\0';
            }
        } else {
            argv[argc++] = p;
            while (*p && *p != ' ' && *p != '\t') {
                p++;
            }
            if (*p) {
                *p++ = '\0';
            }
        }
    }
    return argc;
}

static void execute_line(void)
{
    g_line[g_line_len] = '\0';
    con_putc('\n');
    g_serial_prev_len = 0;
    g_hist_browse = g_hist_count;

    char copy[LINE_MAX + 1];
    strcpy(copy, g_line);
    char *argv[ARG_MAX];
    int argc = tokenize(g_line, argv, ARG_MAX);
    if (argc == 0) {
        return;
    }
    history_add(copy);

    const cmd_t *cmd = find_cmd(argv[0]);
    if (!cmd) {
        con_set_color(ZX_COLOR_RED);
        kprintf("Unknown command '%s'. ", argv[0]);
        con_reset_color();
        kprintf("Type 'help' to see the available commands.\n");
        return;
    }
    (void)cmd->fn(argc, argv);
    refresh_status();
}

static int next_event(void)
{
    return console_input_event();
}

void shell_run(void)
{
    uint64_t last_sec = ~(uint64_t)0;

    kprintf("Welcome to ");
    con_set_color(ZX_COLOR_ACCENT);
    kprintf("%s v%s \"%s\"", ZENOX_NAME, ZENOX_VERSION, ZENOX_CODENAME);
    con_reset_color();
    kprintf("!\n");
    kprintf("Type 'help' to list commands, 'about' for system details, or 'selftest' to verify the kernel.\n\n");

    for (;;) {
        g_line_len = 0;
        g_line_pos = 0;
        g_line[0] = '\0';
        g_hist_browse = g_hist_count;
        print_prompt();

        for (;;) {
            int ev = next_event();
            if (ev == KEY_NONE) {
                uint64_t sec = timer_seconds();
                if (sec != last_sec) {
                    last_sec = sec;
                    refresh_status();
                }
                irq_note_idle();
                cpu_hlt();
                continue;
            }
            if (ev == '\n') {
                execute_line();
                break;
            }
            if (ev == '\t') {
                tab_complete();
            } else if (ev == '\b') {
                line_backspace();
            } else if (ev == KEY_DELETE) {
                line_delete();
            } else if (ev == KEY_LEFT) {
                if (g_line_pos > 0) line_move_pos(g_line_pos - 1);
            } else if (ev == KEY_RIGHT) {
                if (g_line_pos < g_line_len) line_move_pos(g_line_pos + 1);
            } else if (ev == KEY_HOME) {
                line_move_pos(0);
            } else if (ev == KEY_END) {
                line_move_pos(g_line_len);
            } else if (ev == KEY_UP) {
                history_nav(-1);
            } else if (ev == KEY_DOWN) {
                history_nav(1);
            } else if (ev == 0x03) { /* Ctrl+C */
                line_ctrl_c();
            } else if (ev == 0x0C) { /* Ctrl+L */
                line_ctrl_l();
            } else if (ev == 0x01) { /* Ctrl+A */
                line_move_pos(0);
            } else if (ev == 0x05) { /* Ctrl+E */
                line_move_pos(g_line_len);
            } else if (ev == 0x15) { /* Ctrl+U */
                line_clear();
            } else if (ev == 0x0B) { /* Ctrl+K */
                line_kill_to_end();
            } else if (ev >= 0x20 && ev < 0x7F) {
                line_insert((char)ev);
            }
        }
    }
}
