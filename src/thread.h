#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

struct process;

#define THREAD_MAX         16
#define THREAD_STACK_PAGES 8 /* 32 KiB kernel stack per thread */
#define THREAD_NAME_MAX    16

typedef enum {
    THREAD_UNUSED = 0,
    THREAD_READY,
    THREAD_RUNNING,
    THREAD_BLOCKED,
    THREAD_SLEEPING,
    THREAD_DEAD
} thread_state_t;

typedef struct thread {
    uint32_t id;
    char     name[THREAD_NAME_MAX];
    thread_state_t state;
    uint64_t rsp;          /* saved context for thread_switch          */
    uint64_t stack_base;   /* guard page (unmapped)                    */
    uint64_t stack_top;
    bool     owned_stack;  /* stack came from the PMM                  */
    uint64_t cr3;          /* address space this thread runs in        */
    struct process *process; /* owning process for user threads      */
    void   (*entry)(void *);
    void    *arg;
    uint64_t wake_tick;
    uint64_t switches;
    struct thread *next;   /* ready queue / wait queue links           */
    struct thread *prev;
} thread_t;

typedef struct wait_queue {
    thread_t *head;
    thread_t *tail;
} wait_queue_t;

typedef struct mutex {
    thread_t     *owner;
    wait_queue_t  waiters;
} mutex_t;

void      thread_init(void);
thread_t *thread_create(const char *name, void (*entry)(void *), void *arg);
void      thread_yield(void);
void      thread_exit(void) __attribute__((noreturn));
void      thread_sleep(uint64_t ticks);
thread_t *thread_current(void);
uint32_t  thread_count(void);
uint64_t  thread_switches(void);
const thread_t *thread_at(uint32_t index);
void      thread_reap(void);

/* Preemption: started once the scheduler and timer are ready. */
void      sched_start(void);
void      sched_tick(void);

/* Wait queues. wait_queue_wait() must be called with interrupts disabled
 * (it is the blocking half of an atomic test-and-block), and returns with
 * interrupts still disabled. Wake functions are safe in IRQ or thread
 * context. */
void      wait_queue_init(wait_queue_t *wq);
void      wait_queue_wait(wait_queue_t *wq);
void      wait_queue_wake_one(wait_queue_t *wq);
void      wait_queue_wake_all(wait_queue_t *wq);

/* Mutexes may sleep and must never be used in interrupt context. */
void      mutex_init(mutex_t *m);
void      mutex_lock(mutex_t *m);
void      mutex_unlock(mutex_t *m);

bool      sched_started(void);

/* Counts timer interrupts that interrupted ring 3 (evidence of user-mode
 * preemption). */
uint64_t  thread_user_irqs(void);
void      thread_note_user_irq(void);

/* Address space attached to the calling thread. Switching is immediate and
 * safe: the kernel half of every address space is shared. */
void      thread_set_address_space(uint64_t cr3);
uint64_t  thread_address_space(void);
bool      thread_is_main(void);

#ifdef __cplusplus
}
#endif
