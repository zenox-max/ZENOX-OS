#include "process.h"
#include "elf.h"
#include "vfs.h"
#include "memory.h"
#include "thread.h"
#include "io.h"
#include "string.h"

/*
 * Process infrastructure (M4 stages 3 and 5).
 *
 * Every process owns a PML4 whose kernel-window entries are shared with the
 * kernel master address space and whose user window is private. A user process
 * has exactly one owning thread; when that thread dies the scheduler's reaper
 * destroys the address space after the context switch (never while active).
 */

#define EXIT_RECORD_MAX 8

static process_t g_processes[PROCESS_MAX];
static uint32_t  g_next_pid = 1;
static uint64_t  g_created;
static uint64_t  g_exited;
static uint64_t  g_switches;

static process_exit_record_t g_exit_records[EXIT_RECORD_MAX];
static uint32_t g_exit_record_count;

extern void enter_user_mode(uint64_t rip, uint64_t rsp, uint64_t arg1, uint64_t arg2,
                            uint64_t arg3) __attribute__((noreturn));

void process_init(void)
{
    memset(g_processes, 0, sizeof(g_processes));
    memset(g_exit_records, 0, sizeof(g_exit_records));
    process_t *kernel = &g_processes[0];
    kernel->pid = 0;
    strncpy(kernel->name, "kernel", PROCESS_NAME_MAX - 1);
    kernel->state = PROCESS_RUNNING;
    kernel->pml4 = paging_kernel_root();
    fd_table_init(&kernel->fds);
    g_next_pid = 1;
    g_created = 0;
    g_exited = 0;
    g_switches = 0;
    g_exit_record_count = 0;
}

process_t *process_kernel(void)
{
    return &g_processes[0];
}

process_t *process_current(void)
{
    thread_t *t = thread_current();
    if (t && t->process) {
        return (process_t *)t->process;
    }
    return &g_processes[0];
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
        return NULL; /* table exhausted */
    }

    uint64_t pml4 = 0;
    if (!paging_create_address_space(&pml4)) {
        irq_restore(flags);
        return NULL;
    }

    memset(p, 0, sizeof(*p));
    p->pid = g_next_pid++; /* never reused: the zombie keeps its pid */
    strncpy(p->name, name, PROCESS_NAME_MAX - 1);
    p->state = PROCESS_NEW;
    p->pml4 = pml4;
    p->parent_pid = process_current() ? process_current()->pid : 0;
    wait_queue_init(&p->waiters);
    fd_table_init(&p->fds);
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
    if (p == NULL || p->state == PROCESS_UNUSED || p->pml4 == 0 ||
        p->state == PROCESS_EXITED) {
        return false;
    }
    const uint64_t flags = irq_save();
    process_t *prev = process_current();
    if (prev && prev != p && prev->state == PROCESS_RUNNING) {
        prev->state = PROCESS_READY;
    }
    thread_t *t = thread_current();
    if (t) {
        t->process = p;
    }
    thread_set_address_space(p->pml4);
    p->state = PROCESS_RUNNING;
    g_switches++;
    irq_restore(flags);
    return true;
}

static void process_clear_slot(process_t *p);

/* Moves a dying process's children to the kernel process (pid 0) and drops
 * orphan zombies that nobody can wait for. */
static void process_reparent_children(uint32_t pid)
{
    for (uint32_t i = 1; i < PROCESS_MAX; i++) {
        process_t *c = &g_processes[i];
        if (c->state == PROCESS_UNUSED || c->parent_pid != pid) {
            continue;
        }
        c->parent_pid = 0;
        if (c->state == PROCESS_EXITED && c->reaped) {
            process_clear_slot(c);
        }
    }
}

static void process_clear_slot(process_t *p)
{
    if (p == NULL || p == &g_processes[0]) {
        return;
    }
    const uint32_t pid = p->pid;
    process_reparent_children(pid);
    memset(p, 0, sizeof(*p));
}

/* Immediate destruction of a process that is not (and will not be) waited
 * for. Used for spawn failures and by the kernel address-space tests. */
void process_destroy(process_t *p)
{
    if (p == NULL || p == &g_processes[0] || p->state == PROCESS_UNUSED) {
        return;
    }
    fd_close_all(&p->fds);
    if (p->pml4 != 0) {
        paging_destroy_address_space(p->pml4);
        p->pml4 = 0;
    }
    wait_queue_wake_all(&p->waiters);
    process_clear_slot(p);
    g_exited++;
}

bool process_exit(process_t *p)
{
    if (p == NULL || p == process_kernel() || p->state == PROCESS_UNUSED) {
        return false;
    }
    const uint64_t flags = irq_save();
    if (p->state == PROCESS_BLOCKED) {
        irq_restore(flags);
        return false; /* a blocked thread must not have its context pulled away */
    }
    if (p->pml4 != 0 && thread_address_space() == p->pml4) {
        process_enter(process_kernel());
    }
    process_destroy(p);
    irq_restore(flags);
    return true;
}

/* Called by the scheduler after the dead thread has switched away: releases
 * the process's resources but keeps the zombie bookkeeping for its parent. */
void process_reap(process_t *p)
{
    if (p == NULL || p == &g_processes[0] || p->state == PROCESS_UNUSED || p->reaped) {
        return;
    }
    if (p->pml4 != 0) {
        /* Never tear down an address space that is still active. */
        if (p->pml4 == thread_address_space()) {
            return;
        }
        for (uint32_t i = 0; i < THREAD_MAX; i++) {
            const thread_t *t = thread_at(i);
            if (t && t->state != THREAD_UNUSED && t->cr3 == p->pml4) {
                return;
            }
        }
        fd_close_all(&p->fds);
        paging_destroy_address_space(p->pml4);
        p->pml4 = 0;
        p->mapped_pages = 0;
    }
    if (p->state != PROCESS_EXITED) {
        p->state = PROCESS_EXITED;
        if (!p->exit_valid) {
            p->exit_valid = 1;
            p->exit_status = 0;
        }
    }
    p->reaped = true;
    wait_queue_wake_all(&p->waiters);
    if (p->parent_pid == 0) {
        process_clear_slot(p); /* no parent will ever wait: drop it now */
    }
}

void process_stats(uint64_t *created, uint64_t *exited, uint64_t *switches)
{
    *created = g_created;
    *exited = g_exited;
    *switches = g_switches;
}
void process_record_exit(process_t *p, uint64_t status)
{
    if (p == NULL || p == process_kernel() || p->exit_valid) {
        return;
    }
    const uint64_t flags = irq_save();
    p->exit_status = (int64_t)status;
    p->exit_valid = 1;
    process_exit_record_t *r = &g_exit_records[g_exit_record_count % EXIT_RECORD_MAX];
    r->pid = p->pid;
    r->status = status;
    r->valid = 1;
    g_exit_record_count++;
    irq_restore(flags);
}

void process_mark_exited(process_t *p, uint64_t status)
{
    if (p == NULL || p == &g_processes[0]) {
        return;
    }
    const uint64_t flags = irq_save();
    if (p->state != PROCESS_UNUSED && !p->exit_valid) {
        p->exit_status = (int64_t)status;
        p->exit_valid = 1;
        p->state = PROCESS_EXITED;
    }
    wait_queue_wake_all(&p->waiters);
    irq_restore(flags);
}

static process_t *process_find_child(uint32_t parent, int64_t pid)
{
    for (uint32_t i = 1; i < PROCESS_MAX; i++) {
        process_t *c = &g_processes[i];
        if (c->state == PROCESS_UNUSED || c->parent_pid != parent) {
            continue;
        }
        if (pid == (int64_t)~0ull || c->pid == (uint32_t)pid) {
            return c;
        }
    }
    return NULL;
}

int process_wait(int64_t pid, uint64_t *status_out, uint32_t *child_pid_out)
{
    process_t *self = process_current();
    if (self == NULL || status_out == NULL || child_pid_out == NULL ||
        pid == (int64_t)self->pid || (pid != (int64_t)~0ull && pid <= 0)) {
        return VFS_EINVAL;
    }
    for (;;) {
        const uint64_t flags = irq_save();
        process_t *child = process_find_child(self->pid, pid);
        if (child == NULL) {
            if (self->state == PROCESS_BLOCKED) {
                self->state = PROCESS_RUNNING;
            }
            irq_restore(flags);
            return VFS_ECHILD;
        }
        if (child->state == PROCESS_EXITED && child->reaped) {
            const uint32_t cpid = child->pid;
            const uint64_t status = (uint64_t)child->exit_status;
            process_clear_slot(child);
            if (self->state == PROCESS_BLOCKED) {
                self->state = PROCESS_RUNNING;
            }
            irq_restore(flags);
            *status_out = status;
            *child_pid_out = cpid;
            return VFS_OK;
        }
        /* Block atomically: the condition was checked with interrupts off
         * and the enqueue happens before any wakeup can be lost. */
        if (self->state == PROCESS_RUNNING) {
            self->state = PROCESS_BLOCKED;
        }
        wait_queue_wait(&child->waiters);
        if (self->state == PROCESS_BLOCKED) {
            self->state = PROCESS_RUNNING;
        }
        irq_restore(flags);
    }
}

uint32_t process_children(uint32_t parent_pid)
{
    uint32_t n = 0;
    for (uint32_t i = 1; i < PROCESS_MAX; i++) {
        if (g_processes[i].state != PROCESS_UNUSED && g_processes[i].parent_pid == parent_pid) {
            n++;
        }
    }
    return n;
}

uint32_t process_exit_record_count(void)
{
    return g_exit_record_count;
}

const process_exit_record_t *process_exit_record(uint32_t index)
{
    if (index >= g_exit_record_count || index + EXIT_RECORD_MAX < g_exit_record_count) {
        return NULL;
    }
    return &g_exit_records[index % EXIT_RECORD_MAX];
}

static void user_trampoline(void *arg)
{
    process_t *p = (process_t *)arg;
    process_enter(p);
    enter_user_mode(p->entry, p->stack_top - 8, p->mode, p->probe, p->aux);
    __builtin_unreachable();
}

#define PROCESS_EXEC_MAX_BYTES (256u * 1024u)

int process_spawn_path(const char *path, const char *name, uint64_t mode,
                       uint64_t probe, uint64_t *canary_out)
{
    if (path == NULL) {
        return VFS_EINVAL;
    }
    vfs_file_t *file = NULL;
    int rc = vfs_open(path, &file);
    if (rc != VFS_OK) {
        return rc;
    }
    if (file->dentry == NULL || file->dentry->inode == NULL ||
        (file->dentry->inode->mode & VFS_MODE_DIR) != 0) {
        vfs_close(file);
        return VFS_EINVAL;
    }
    const uint64_t size = file->dentry->inode->size;
    if (size == 0) {
        vfs_close(file);
        return VFS_ENOEXEC;
    }
    if (size > PROCESS_EXEC_MAX_BYTES) {
        vfs_close(file);
        return VFS_ENOMEM;
    }
    uint8_t *image = (uint8_t *)kmalloc((size_t)size);
    if (image == NULL) {
        vfs_close(file);
        return VFS_ENOMEM;
    }
    size_t total = 0;
    while (total < size) {
        size_t got = 0;
        rc = vfs_read(file, image + total, (size_t)(size - total), &got);
        if (rc != VFS_OK || got == 0) {
            if (rc == VFS_OK) {
                rc = VFS_EIO;
            }
            break;
        }
        total += got;
    }
    vfs_close(file);
    if (rc != VFS_OK || total != size) {
        kfree(image);
        return rc != VFS_OK ? rc : VFS_EIO;
    }

    elf_info_t info;
    if (elf_validate(image, (size_t)size, &info) != ELF_OK) {
        kfree(image);
        return VFS_ENOEXEC;
    }
    const bool ok = process_spawn_user(name, image, (size_t)size, mode, probe, canary_out);
    kfree(image);
    return ok ? VFS_OK : VFS_ENOMEM;
}

bool process_spawn_user(const char *name, const void *elf, size_t size,
                        uint64_t mode, uint64_t probe, uint64_t *canary_out)
{
    const uint64_t flags = irq_save();
    process_t *p = process_create(name);
    if (!p) {
        irq_restore(flags);
        return false;
    }

    elf_info_t info;
    if (elf_load(elf, size, p, &info) != ELF_OK) {
        process_destroy(p);
        irq_restore(flags);
        return false;
    }

    /* User stack at the top of the private window. */
    const uint64_t stack_base = PAGING_USER_BASE + PAGING_USER_WINDOW - USER_STACK_PAGES * PAGE_SIZE;
    for (uint32_t i = 0; i < USER_STACK_PAGES; i++) {
        if (!process_map_page(p, stack_base + (uint64_t)i * PAGE_SIZE, PTE_WRITE | PTE_NX)) {
            process_destroy(p);
            irq_restore(flags);
            return false;
        }
    }
    p->stack_top = stack_base + USER_STACK_PAGES * PAGE_SIZE;

    /* Per-process canary page just below the stack, unique per pid. */
    const uint64_t canary_va = stack_base - (uint64_t)(p->pid + 1u) * PAGE_SIZE;
    if (!process_map_page(p, canary_va, PTE_WRITE | PTE_NX)) {
        process_destroy(p);
        irq_restore(flags);
        return false;
    }
    page_flags_t f;
    if (paging_query_in(p->pml4, canary_va, &f)) {
        *(volatile uint64_t *)(uintptr_t)f.phys = 0xCAFED00D00000000ull | p->pid;
    }
    p->canary_va = canary_va;
    p->aux = canary_va;
    if (canary_out) {
        *canary_out = canary_va;
    }

    p->entry = info.entry;
    p->mode = mode;
    p->probe = probe;

    if (!thread_create(name, user_trampoline, p)) {
        process_destroy(p);
        irq_restore(flags);
        return false;
    }
    p->state = PROCESS_READY;
    irq_restore(flags);
    return true;
}
