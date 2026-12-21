#include "bootinfo.h"
#include "kernel.h"
#include "version.h"
#include "io.h"
#include "serial.h"
#include "gfx.h"
#include "console.h"
#include "memory.h"
#include "cpu.h"
#include "paging.h"
#include "acpi.h"
#include "apic.h"
#include "irq.h"
#include "smp.h"
#include "thread.h"
#include "process.h"
#include "pci.h"
#include "block.h"
#include "virtio_blk.h"
#include "pipe.h"
#include "shm.h"
#include "display.h"
#include "input.h"
#include "mouse.h"
#include "vfs.h"
#include "fat.h"
#include "syscall.h"
#include "timer.h"
#include "rootfs.h"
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

void kernel_launch_user_shell(void)
{
    if (rootfs_mount() != VFS_OK) {
        kprintf("user shell: no root filesystem - kernel shell only\n");
        return;
    }
    if (process_spawn_path("/SHELL.ELF", "ushell", 0, 0, NULL) != VFS_OK) {
        kprintf("user shell: /SHELL.ELF unavailable - kernel shell only\n");
        return;
    }
    uint64_t status = 0;
    uint32_t child = 0;
    (void)process_wait((int64_t)~0ull, &status, &child);
    kprintf("\nuser shell exited (status 0x%llx) - kernel shell recovered\n",
            (unsigned long long)status);
}

void kernel_main(const boot_info_t *info)
{
    /* Entered from zenox_entry (src/arch/entry.asm) on the guarded kernel stack. */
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

    /* ACPI discovery runs before paging so firmware tables stay reachable. */
    if (acpi_init(g_boot.acpi_rsdp)) {
        const acpi_info_t *ai = acpi_get();
        ksnprintf(line, sizeof(line),
                  "ACPI: RSDP r%u, %u tables (%u invalid), %u CPUs, %u IOAPIC, HPET %s",
                  (unsigned)ai->rsdp_revision, (unsigned)ai->tables_seen,
                  (unsigned)ai->tables_invalid, (unsigned)ai->cpu_count,
                  (unsigned)ai->ioapic_count, ai->hpet_valid ? "yes" : "no");
    } else {
        ksnprintf(line, sizeof(line), "ACPI: no usable RSDP - legacy platform fallback");
    }
    boot_ok(line);

    /* ---- paging and protection ----
     * ACPI data is resolved above while firmware memory is still reachable;
     * from here on only RAM descriptors and the framebuffer are mapped. */
    if (!paging_init(&g_boot)) {
        serial_write("FATAL: paging initialization failed.\r\n");
        for (;;) {
            cpu_hlt();
        }
    }
    paging_stats_t ps;
    paging_stats(&ps);
    ksnprintf(line, sizeof(line),
              "paging: 4-level, CR3 %p, %llu 2MiB + %llu 4KiB pages, %llu tables",
              (void *)(uintptr_t)paging_cr3(),
              (unsigned long long)ps.mapped_2m, (unsigned long long)ps.mapped_4k,
              (unsigned long long)ps.tables);
    boot_ok(line);
    boot_ok("W^X kernel image (RX text, RO data, RW NX bss), stack guard page armed");

    if (gfx_backbuffer_init()) {
        boot_ok("graphics: double buffered (PMM-backed, damage tracked)");
    } else {
        boot_ok("graphics: direct framebuffer (back buffer unavailable)");
    }

    pci_init();
    block_init();
    pipe_init();
    shm_init();
    display_init();
    vfs_init();
    (void)fat_register();

    if (apic_init(acpi_get())) {
        boot_ok("APIC: xAPIC + IOAPIC online, 8259 PIC masked");
    } else {
        boot_ok("APIC unavailable - legacy 8259 PIC configuration");
    }
    smp_init(acpi_get());
    {
        const smp_info_t *si = smp_get();
        ksnprintf(line, sizeof(line),
                  "SMP: %u CPUs in MADT (%u enabled), %u online (BSP), secondaries parked",
                  (unsigned)si->cpu_count, (unsigned)si->enabled_count,
                  (unsigned)si->online_count);
        boot_ok(line);
    }
    irq_init();
    thread_init();
    process_init();
    if (apic_active()) {
        irq_attach_vector(IRQ_VECTOR_APIC_ERROR, "apic-error", apic_error_handler, IRQ_CTRL_APIC);
    }

    timer_init();
    keyboard_init();
    input_init(); /* ring, pointer overlay and worker before any producer */
    serial_enable_irq();
    irq_attach_isa(1, "ps2-keyboard", keyboard_on_irq);
    irq_attach_isa(4, "com1", serial_on_irq);
    irq_unmask_isa(1);
    irq_unmask_isa(4);
    if (mouse_init()) {
        irq_attach_isa(12, "ps2-mouse", mouse_on_irq);
        irq_unmask_isa(12);
        boot_ok("PS/2 mouse (IRQ12) online - pointer active");
    } else {
        boot_ok("PS/2 mouse unavailable - keyboard and serial input only");
    }

    uint32_t disks = virtio_blk_init();
    if (disks > 0) {
        ksnprintf(line, sizeof(line),
                  "storage: %u virtio-blk device(s), first %llu sectors (%llu MiB), queue %u, VIRTIO 1.0 over PCI MMIO",
                  (unsigned)disks,
                  (unsigned long long)(block_get(0) ? block_get(0)->sector_count : 0),
                  (unsigned long long)(block_get(0) ? (block_get(0)->sector_count * 512u >> 20) : 0),
                  (unsigned)virtio_blk_queue_size(0));
    } else {
        ksnprintf(line, sizeof(line), "storage: no virtio-blk device (%s)", virtio_blk_error(0));
    }
    boot_ok(line);

    syscall_init();

    boot_ok("GDT loaded, IDT installed (256 gates), 8259 PIC remapped");
    boot_ok("PS/2 keyboard (IRQ1), COM1 (IRQ4) routed through the interrupt registry");

    cpu_sti();

    uint64_t khz = timer_tsc_khz();
    ksnprintf(line, sizeof(line), "timer: %s, TSC ~%llu.%03llu MHz",
              timer_uses_tsc_deadline() ? "TSC-deadline one-shot" :
              timer_uses_apic() ? "APIC periodic" : "PIT 100 Hz",
              (unsigned long long)(khz / 1000u), (unsigned long long)(khz % 1000u));
    boot_ok(line);

    sched_start();
    kprintf("\n");
    kernel_launch_user_shell();
    shell_run();
}
