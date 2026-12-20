#include "smp.h"
#include "apic.h"
#include "memory.h"
#include "string.h"

static smp_info_t g_smp;
static cpu_info_t g_cpus[ZENOX_MAX_CPUS];

#define AP_STACK_SIZE  (64u * 1024u)
#define AP_GUARD_SIZE  PAGE_SIZE

void smp_init(const acpi_info_t *acpi)
{
    memset(&g_smp, 0, sizeof(g_smp));
    memset(g_cpus, 0, sizeof(g_cpus));

    uint32_t bsp_id = apic_id();
    g_smp.cpu_count = acpi->cpu_count;

    for (uint32_t i = 0; i < acpi->cpu_count && g_smp.cpu_count <= ZENOX_MAX_CPUS; i++) {
        if (i >= ZENOX_MAX_CPUS) {
            break;
        }
        const acpi_cpu_t *src = &acpi->cpus[i];
        cpu_info_t *cpu = &g_cpus[i];
        cpu->apic_id = src->apic_id;
        cpu->cpu_index = i;
        cpu->enabled = src->enabled != 0;
        cpu->is_bsp = cpu->enabled && (src->apic_id & 0xFFu) == bsp_id;
        if (cpu->enabled) {
            g_smp.enabled_count++;
        }
        if (cpu->is_bsp) {
            cpu->online = true;
            g_smp.online_count++;
        }
    }

    /* If the hardware LAPIC id did not match any MADT entry, treat the first
     * enabled processor as the BSP so the data stays consistent. */
    if (g_smp.online_count == 0 && g_smp.enabled_count > 0) {
        for (uint32_t i = 0; i < g_smp.cpu_count; i++) {
            if (g_cpus[i].enabled) {
                g_cpus[i].is_bsp = true;
                g_cpus[i].online = true;
                g_smp.online_count = 1;
                break;
            }
        }
    }

    /* Prepare one guarded stack per secondary processor. They are not used
     * until AP startup exists, but the memory and layout are reserved now. */
    for (uint32_t i = 0; i < g_smp.cpu_count; i++) {
        cpu_info_t *cpu = &g_cpus[i];
        if (!cpu->enabled || cpu->is_bsp) {
            continue;
        }
        uint64_t pages = (AP_GUARD_SIZE + AP_STACK_SIZE) / PAGE_SIZE;
        uint64_t base = pmm_alloc_pages((size_t)pages);
        if (base == 0) {
            cpu->enabled = false;
            g_smp.enabled_count--;
            continue;
        }
        cpu->stack_guard = base;
        cpu->stack_top = base + AP_GUARD_SIZE + AP_STACK_SIZE;
    }
}

const smp_info_t *smp_get(void)
{
    return &g_smp;
}

const cpu_info_t *smp_cpu(uint32_t index)
{
    return index < ZENOX_MAX_CPUS ? &g_cpus[index] : NULL;
}

const cpu_info_t *smp_bsp(void)
{
    for (uint32_t i = 0; i < ZENOX_MAX_CPUS; i++) {
        if (g_cpus[i].is_bsp) {
            return &g_cpus[i];
        }
    }
    return NULL;
}
