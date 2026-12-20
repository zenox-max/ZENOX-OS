#include "thread.h"
#include "io.h"
#include "irq.h"
#include "cpu.h"
#include "process.h"
#include "memory.h"
#include "paging.h"
#include "fault.h"
#include "timer.h"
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
static thread_t *g_sleep_list;
static uint32_t g_slice;
static bool g_sched_started;
static bool g_need_resched;
static uint64_t g_active_cr3;
static uint64_t g_user_irqs;

static void sched_post_irq(void);

#define SCHED_SLICE_TICKS 5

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
    if (next->cr3 != g_active_cr3) {
        write_cr3(next->cr3);
        g_active_cr3 = next->cr3;
    }
    tss_set_rsp0(next->stack_top);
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
    t->cr3 = paging_cr3();
    t->entry = entry;
    t->arg = arg;
    fault_register_guard(base, PAGE_SIZE, t->name);

    /* Initial context, matching the push order in thread.asm:
     * [bootstrap][rbp][rbx][rdi][rsi][r12=entry][r13=arg][r14][r15] */
    uint64_t *sp = (uint64_t *)(uintptr_t)top;
    *--sp = (uint64_t)(uintptr_t)thread_bootstrap;
    *--sp = 0; /* rbp */
    *--sp = 0; /* rbx */
    *--sp = 0; /* rdi */
    *--sp = 0; /* rsi */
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
    main_thread->cr3 = paging_cr3();
    main_thread->stack_base = (uint64_t)(uintptr_t)kernel_stack_guard;
    main_thread->stack_top = (uint64_t)(uintptr_t)kernel_stack_top;
    fault_register_guard(main_thread->stack_base, PAGE_SIZE, "main stack");
    g_current = main_thread;
    g_active_cr3 = paging_cr3();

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
        process_t *proc = (process_t *)t->process;
        t->process = NULL;
        t->cr3 = 0;
        if (t->owned_stack && t->stack_base != 0) {
            fault_unregister_guard(t->stack_base);
            /* Restore the identity mapping of the guard page before returning
             * the whole stack range to the PMM. */
            paging_map(t->stack_base, t->stack_base, PAGE_SIZE, PTE_WRITE | PTE_NX);
            pmm_free_pages(t->stack_base, 1 + THREAD_STACK_PAGES);
        }
        memset(t, 0, sizeof(*t));
        if (proc) {
            process_reap(proc);
        }
    }
    irq_restore(flags);
}

uint64_t thread_user_irqs(void)
{
    return g_user_irqs;
}

void thread_note_user_irq(void)
{
    g_user_irqs++;
}

/* ================================================================== */
/* Stage 2: preemption, sleep, wait queues, mutexes                    */
/* ================================================================== */
static void sleep_push(thread_t *t)
{
    t->prev = NULL;
    t->next = g_sleep_list;
    if (g_sleep_list) {
        g_sleep_list->prev = t;
    }
    g_sleep_list = t;
}

static void sleep_remove(thread_t *t)
{
    if (t->prev) {
        t->prev->next = t->next;
    } else {
        g_sleep_list = t->next;
    }
    if (t->next) {
        t->next->prev = t->prev;
    }
    t->next = t->prev = NULL;
}

static void wake_sleepers(void)
{
    const uint64_t now = timer_ticks();
    thread_t *t = g_sleep_list;
    while (t) {
        thread_t *next = t->next;
        if (t->wake_tick <= now) {
            sleep_remove(t);
            t->state = THREAD_READY;
            ready_push(t);
        }
        t = next;
    }
}
void sched_start(void)
{
    const uint64_t flags = irq_save();
    g_sched_started = true;
    g_slice = SCHED_SLICE_TICKS;
    irq_set_post_eoi_hook(sched_post_irq);
    irq_restore(flags);
}

bool sched_started(void)
{
    return g_sched_started;
}

void thread_set_address_space(uint64_t cr3)
{
    const uint64_t flags = irq_save();
    if (g_current) {
        g_current->cr3 = cr3;
    }
    if (g_active_cr3 != cr3) {
        write_cr3(cr3);
        g_active_cr3 = cr3;
    }
    irq_restore(flags);
}

uint64_t thread_address_space(void)
{
    return g_active_cr3;
}

bool thread_is_main(void)
{
    return g_current == &g_threads[0];
}

/* Called from the timer interrupt (interrupts are disabled). Only marks a
 * reschedule: switching happens after the EOI, in sched_post_irq(). */
void sched_tick(void)
{
    if (!g_sched_started) {
        return;
    }
    wake_sleepers();
    if (g_current == g_idle && g_ready_head != NULL) {
        g_need_resched = true; /* a woken thread should not wait for a slice */
    }
    if (g_slice > 0) {
        g_slice--;
    }
    if (g_slice == 0) {
        g_slice = SCHED_SLICE_TICKS;
        if (g_ready_head != NULL) {
            g_need_resched = true;
        }
    }
}

/* Runs after the interrupt controller has been acknowledged. */
static void sched_post_irq(void)
{
    if (g_need_resched) {
        g_need_resched = false;
        schedule();
    }
}

void thread_sleep(uint64_t ticks)
{
    const uint64_t flags = irq_save();
    thread_t *self = g_current;
    self->wake_tick = timer_ticks() + ticks;
    self->state = THREAD_SLEEPING;
    sleep_push(self);
    schedule();
    irq_restore(flags);
}

void wait_queue_init(wait_queue_t *wq)
{
    wq->head = NULL;
    wq->tail = NULL;
}

void wait_queue_wait(wait_queue_t *wq)
{
    /* Caller holds an interrupt-disabled critical section. */
    thread_t *self = g_current;
    self->state = THREAD_BLOCKED;
    self->next = NULL;
    self->prev = wq->tail;
    if (wq->tail) {
        wq->tail->next = self;
    } else {
        wq->head = self;
    }
    wq->tail = self;
    schedule();
}

static thread_t *wait_queue_pop(wait_queue_t *wq)
{
    thread_t *t = wq->head;
    if (!t) {
        return NULL;
    }
    wq->head = t->next;
    if (wq->head) {
        wq->head->prev = NULL;
    } else {
        wq->tail = NULL;
    }
    t->next = t->prev = NULL;
    return t;
}

void wait_queue_wake_one(wait_queue_t *wq)
{
    const uint64_t flags = irq_save();
    thread_t *t = wait_queue_pop(wq);
    if (t) {
        t->state = THREAD_READY;
        ready_push(t);
    }
    irq_restore(flags);
}

void wait_queue_wake_all(wait_queue_t *wq)
{
    const uint64_t flags = irq_save();
    thread_t *t;
    while ((t = wait_queue_pop(wq)) != NULL) {
        t->state = THREAD_READY;
        ready_push(t);
    }
    irq_restore(flags);
}

void mutex_init(mutex_t *m)
{
    m->owner = NULL;
    wait_queue_init(&m->waiters);
}

void mutex_lock(mutex_t *m)
{
    const uint64_t flags = irq_save();
    while (m->owner != NULL) {
        /* Atomic with respect to unlock(): we hold IF=0 while checking the
         * owner and enqueueing ourselves, so a wakeup cannot be lost. */
        wait_queue_wait(&m->waiters);
    }
    m->owner = g_current;
    irq_restore(flags);
}

void mutex_unlock(mutex_t *m)
{
    const uint64_t flags = irq_save();
    m->owner = NULL;
    wait_queue_wake_one(&m->waiters);
    irq_restore(flags);
}
