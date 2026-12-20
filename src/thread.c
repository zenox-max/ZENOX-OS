#include "thread.h"
#include "io.h"
#include "memory.h"
#include "paging.h"
#include "fault.h"
#include "string.h"

/*
 * Kernel threads and a cooperative scheduler (M4 stage 1).
 *
 * Every thread runs in ring 0 on its own guarded kernel stack. A context is
 * just a saved RSP: thread_switch() pushes the callee-saved registers, stores
 * RSP, loads the next thread's RSP, pops and returns. Interrupts are always
 * disabled when schedule() runs; the resumed context re-enables them.
 */

extern void thread_switch(uint64_t *from_rsp, uint64_t *to_rsp);
extern void thread_bootstrap(void);
extern uint8_t kernel_stack_guard[];
extern uint8_t kernel_stack_top[];

static thread_t g_threads[THREAD_MAX];
static thread_t *g_current;
static thread_t *g_idle;
static thread_t *g_ready_head;
static thread_t *g_ready_tail;
static uint32_t g_next_id = 1;
static uint64_t g_switch_count;

static void ready_push(thread_t *t)
{
    t->next = NULL;
    t->prev = g_ready_tail;
    if (g_ready_tail) {
        g_ready_tail->next = t;
    } else {
        g_ready_head = t;
    }
    g_ready_tail = t;
}

static thread_t *ready_pop(void)
{
    thread_t *t = g_ready_head;
    if (!t) {
        return NULL;
    }
    g_ready_head = t->next;
    if (g_ready_head) {
        g_ready_head->prev = NULL;
    } else {
        g_ready_tail = NULL;
    }
    t->next = t->prev = NULL;
    return t;
}

static void idle_main(void *arg)
{
    (void)arg;
    for (;;) {
        cpu_hlt();
    }
}

/* Must be called with interrupts disabled. */
static void schedule(void)
{
    thread_t *prev = g_current;
    thread_t *next = ready_pop();
    if (!next) {
        next = g_idle;
    }
    if (next == prev) {
        return;
    }

    g_current = next;
    next->state = THREAD_RUNNING;

    if (prev) {
        if (prev->state == THREAD_RUNNING) {
            prev->state = THREAD_READY;
        }
        if (prev->state == THREAD_READY && prev != g_idle) {
            ready_push(prev);
        }
    }

    g_switch_count++;
    next->switches++;
    thread_switch(&prev->rsp, &next->rsp);
    /* Resumed on this thread's stack: reclaim threads that died meanwhile. */
    thread_reap();
}

static thread_t *thread_alloc(const char *name, void (*entry)(void *), void *arg, bool enqueue)
{
    thread_t *t = NULL;
    for (uint32_t i = 1; i < THREAD_MAX; i++) {
        if (g_threads[i].state == THREAD_UNUSED) {
            t = &g_threads[i];
            break;
        }
    }
    if (!t) {
        return NULL;
    }

    uint64_t base = pmm_alloc_pages(1 + THREAD_STACK_PAGES);
    if (base == 0) {
        return NULL;
    }
    uint64_t top = base + (uint64_t)(1 + THREAD_STACK_PAGES) * PAGE_SIZE;
    if (!paging_unmap(base, PAGE_SIZE)) {
        pmm_free_pages(base, 1 + THREAD_STACK_PAGES);
        return NULL;
    }

    memset(t, 0, sizeof(*t));
    t->id = g_next_id++;
    strncpy(t->name, name, THREAD_NAME_MAX - 1);
    t->state = THREAD_READY;
    t->stack_base = base;
    t->stack_top = top;
    t->owned_stack = true;
    t->entry = entry;
    t->arg = arg;
    fault_register_guard(base, PAGE_SIZE, t->name);

    /* Initial context: [bootstrap][rbp][rbx][r12=entry][r13=arg][r14][r15] */
    uint64_t *sp = (uint64_t *)(uintptr_t)top;
    *--sp = (uint64_t)(uintptr_t)thread_bootstrap;
    *--sp = 0; /* rbp */
    *--sp = 0; /* rbx */
    *--sp = (uint64_t)(uintptr_t)entry; /* r12 */
    *--sp = (uint64_t)(uintptr_t)arg;   /* r13 */
    *--sp = 0; /* r14 */
    *--sp = 0; /* r15 */
    t->rsp = (uint64_t)(uintptr_t)sp;

    if (enqueue) {
        ready_push(t);
    }
    return t;
}

void thread_init(void)
{
    memset(g_threads, 0, sizeof(g_threads));
    g_ready_head = g_ready_tail = NULL;
    g_next_id = 1;
    g_switch_count = 0;

    thread_t *main_thread = &g_threads[0];
    main_thread->id = 0;
    strncpy(main_thread->name, "main", THREAD_NAME_MAX - 1);
    main_thread->state = THREAD_RUNNING;
    main_thread->owned_stack = false;
    main_thread->stack_base = (uint64_t)(uintptr_t)kernel_stack_guard;
    main_thread->stack_top = (uint64_t)(uintptr_t)kernel_stack_top;
    fault_register_guard(main_thread->stack_base, PAGE_SIZE, "main stack");
    g_current = main_thread;

    /* The idle thread is the fallback when nothing else is runnable; it is
     * deliberately kept out of the ready queue. */
    g_idle = thread_alloc("idle", idle_main, NULL, false);
}

thread_t *thread_create(const char *name, void (*entry)(void *), void *arg)
{
    uint64_t flags = irq_save();
    thread_t *t = thread_alloc(name, entry, arg, true);
    irq_restore(flags);
    return t;
}

void thread_yield(void)
{
    uint64_t flags = irq_save();
    schedule();
    irq_restore(flags);
}

void thread_exit(void)
{
    uint64_t flags = irq_save();
    thread_t *self = g_current;
    self->state = THREAD_DEAD;
    schedule();
    /* A dead thread is never selected again. */
    irq_restore(flags);
    for (;;) {
        cpu_hlt();
    }
}

thread_t *thread_current(void)
{
    return g_current;
}

uint32_t thread_count(void)
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < THREAD_MAX; i++) {
        if (g_threads[i].state != THREAD_UNUSED) {
            n++;
        }
    }
    return n;
}

uint64_t thread_switches(void)
{
    return g_switch_count;
}

const thread_t *thread_at(uint32_t index)
{
    return index < THREAD_MAX ? &g_threads[index] : NULL;
}

void thread_reap(void)
{
    uint64_t flags = irq_save();
    for (uint32_t i = 0; i < THREAD_MAX; i++) {
        thread_t *t = &g_threads[i];
        if (t->state != THREAD_DEAD || t == g_current) {
            continue;
        }
        if (t->owned_stack && t->stack_base != 0) {
            fault_unregister_guard(t->stack_base);
            /* Restore the identity mapping of the guard page before returning
             * the whole stack range to the PMM. */
            paging_map(t->stack_base, t->stack_base, PAGE_SIZE, PTE_WRITE | PTE_NX);
            pmm_free_pages(t->stack_base, 1 + THREAD_STACK_PAGES);
        }
        memset(t, 0, sizeof(*t));
    }
    irq_restore(flags);
}
