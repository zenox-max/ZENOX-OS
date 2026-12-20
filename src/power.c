#include "power.h"
#include "acpi.h"
#include "io.h"
#include "console.h"

void power_off(void)
{
    /* ACPI S5: SLP_TYP = 0 on QEMU/Bochs, SLP_EN = bit 13 -> 0x2000. The PM1a
     * control port was resolved from the FADT before paging was enabled. */
    const acpi_info_t *acpi = acpi_get();
    if (acpi->pm1a_valid) {
        outw(acpi->pm1a_cnt_port, 0x2000);
        for (volatile uint32_t i = 0; i < 2000000u; i++) {
        }
    }

    static const uint16_t fallback_ports[] = { 0x0604, 0xB004, 0x4004 };
    for (size_t i = 0; i < sizeof(fallback_ports) / sizeof(fallback_ports[0]); i++) {
        outw(fallback_ports[i], 0x2000);
        for (volatile uint32_t d = 0; d < 2000000u; d++) {
        }
    }

    kprintf("\n[!!] ACPI power off failed - halting CPU.\n");
    for (;;) {
        cpu_cli();
        cpu_hlt();
    }
}

void power_reboot(void)
{
    const acpi_info_t *acpi = acpi_get();

    /* Preferred: the FADT reset register, but only when it is an I/O port
     * (a memory-mapped reset register is not guaranteed to be mapped). */
    if (acpi->reset_valid && acpi->reset_space == 1 && acpi->reset_address <= 0xFFFFu) {
        outb((uint16_t)acpi->reset_address, acpi->reset_value);
        for (volatile uint32_t i = 0; i < 2000000u; i++) {
        }
    }

    cpu_cli();

    /* 8042 keyboard-controller reset line. */
    for (int i = 0; i < 100000 && (inb(0x64) & 0x02u); i++) {
    }
    outb(0x64, 0xFE);

    /* PCI reset control register (ICH/Q35 style). */
    outb(0xCF9, 0x02);
    outb(0xCF9, 0x06);

    /* Triple fault as a last resort. */
    struct __attribute__((packed)) {
        uint16_t limit;
        uint64_t base;
    } null_idtr = { 0, 0 };
    __asm__ volatile("lidt %0; int3" : : "m"(null_idtr));

    for (;;) {
        cpu_hlt();
    }
}
