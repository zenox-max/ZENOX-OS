#include "process.h"
#include "memory.h"
#include "thread.h"
#include "io.h"
#include "string.h"

/*
 * Process infrastructure (M4 stage 3).
 *
 * Every process owns a PML4 whose kernel-window entries are shared with the
 * kernel master address space and whose user window is private. In this stage
 * processes are kernel-mode containers: they prove address-space isolation
 * before user mode exists in stage 5.
 */

static process_t g_processes[PROCESS_MAX];
static process_t *g_current;
static uint32_t   g_next_pid = 1;
static uint64_t   g_created;
static uint64_t   g_exited;
static uint64_t   g_switches;

void process_init(void)
{
    memset(g_processes, 0, sizeof(g_processes));
    process_t *kernel = &g_processes[0];
    kernel->pid = 0;
    strncpy(kernel->name, "kernel", PROCESS_NAME_MAX - 1);
    kernel->state = PROCESS_RUNNING;
    kernel->pml4 = paging_kernel_root();
    g_current = kernel;
    g_next_pid = 1;
    g_created = 0;
    g_exited = 0;
    g_switches = 0;
}

process_t *process_kernel(void)
{
    return &g_processes[0];
}

process_t *process_current(void)
{
    return g_current;
}

const process_t *process_at(uint32_t index)
{
    return index < PROCESS_MAX ? &g_processes[index] : NULL;
}

uint32_t process_count(void)
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < PROCESS_MAX; i++) {
        if (g_processes[i].state != PROCESS_UNUSED) {
            n++;
        }
    }
    return n;
}

process_t *process_create(const char *name)
{
    const uint64_t flags = irq_save();

    process_t *p = NULL;
    for (uint32_t i = 1; i < PROCESS_MAX; i++) {
        if (g_processes[i].state == PROCESS_UNUSED) {
            p = &g_processes[i];
            break;
        }
    }
    if (p == NULL) {
        irq_restore(flags);
        return NULL;
    }

    uint64_t pml4 = 0;
    if (!paging_create_address_space(&pml4)) {
        irq_restore(flags);
        return NULL;
    }

    memset(p, 0, sizeof(*p));
    p->pid = g_next_pid++;
    strncpy(p->name, name, PROCESS_NAME_MAX - 1);
    p->state = PROCESS_READY;
    p->pml4 = pml4;
    g_created++;
    irq_restore(flags);
    return p;
}

bool process_map_page(process_t *p, uint64_t va, uint64_t flags)
{
    if (p == NULL || p->state == PROCESS_UNUSED || p->pml4 == 0) {
        return false;
    }
    if (va < PAGING_USER_BASE || va >= PAGING_USER_BASE + PAGING_USER_WINDOW ||
        (va & (PAGE_SIZE - 1u)) != 0) {
        return false;
    }
    uint64_t page = pmm_alloc_pages(1);
    if (page == 0) {
        return false;
    }
    if (!paging_map_in(p->pml4, va, page, PAGE_SIZE, flags | PTE_USER)) {
        pmm_free_pages(page, 1);
        return false;
    }
    p->mapped_pages++;
    return true;
}

bool process_enter(process_t *p)
{
    if (p == NULL || p->state == PROCESS_UNUSED || p->pml4 == 0) {
        return false;
    }
    const uint64_t flags = irq_save();
    if (g_current && g_current != p && g_current->state == PROCESS_RUNNING) {
        g_current->state = PROCESS_READY;
    }
    thread_set_address_space(p->pml4);
    g_current = p;
    p->state = PROCESS_RUNNING;
    g_switches++;
    irq_restore(flags);
    return true;
}

bool process_exit(process_t *p)
{
    if (p == NULL || p == process_kernel() || p->state == PROCESS_UNUSED || p->pml4 == 0) {
        return false;
    }
    const uint64_t flags = irq_save();
    if (thread_address_space() == p->pml4) {
        process_enter(process_kernel());
    }
    paging_destroy_address_space(p->pml4);
    memset(p, 0, sizeof(*p));
    g_exited++;
    irq_restore(flags);
    return true;
}

void process_stats(uint64_t *created, uint64_t *exited, uint64_t *switches)
{
    *created = g_created;
    *exited = g_exited;
    *switches = g_switches;
}
