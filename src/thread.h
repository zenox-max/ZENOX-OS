#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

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
    void   (*entry)(void *);
    void    *arg;
    uint64_t wake_tick;
    uint64_t switches;
    struct thread *next;   /* ready queue / wait queue links           */
    struct thread *prev;
} thread_t;

void      thread_init(void);
thread_t *thread_create(const char *name, void (*entry)(void *), void *arg);
void      thread_yield(void);
void      thread_exit(void) __attribute__((noreturn));
thread_t *thread_current(void);
uint32_t  thread_count(void);
uint64_t  thread_switches(void);
const thread_t *thread_at(uint32_t index);
void      thread_reap(void);

#ifdef __cplusplus
}
#endif
