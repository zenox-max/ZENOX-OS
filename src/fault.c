#include "fault.h"
#include "io.h"
#include <stddef.h>

/*
 * Minimal recoverable-fault context. The layout is mirrored by
 * src/arch/fault.asm; the static asserts below are the contract.
 */
typedef struct {
    uint64_t rsp;     /* 0  */
    uint64_t rbp;     /* 8  */
    uint64_t rbx;     /* 16 */
    uint64_t r12;     /* 24 */
    uint64_t r13;     /* 32 */
    uint64_t r14;     /* 40 */
    uint64_t r15;     /* 48 */
    uint64_t rflags;  /* 56 */
    uint64_t rip;     /* 64 */
    uint32_t active;  /* 72 */
    uint32_t pad;     /* 76 */
} fault_ctx_t;

fault_ctx_t g_fault_ctx;

_Static_assert(sizeof(fault_ctx_t) == 80, "fault_ctx_t size");
_Static_assert(offsetof(fault_ctx_t, rsp) == 0, "rsp offset");
_Static_assert(offsetof(fault_ctx_t, rbp) == 8, "rbp offset");
_Static_assert(offsetof(fault_ctx_t, rbx) == 16, "rbx offset");
_Static_assert(offsetof(fault_ctx_t, r12) == 24, "r12 offset");
_Static_assert(offsetof(fault_ctx_t, r13) == 32, "r13 offset");
_Static_assert(offsetof(fault_ctx_t, r14) == 40, "r14 offset");
_Static_assert(offsetof(fault_ctx_t, r15) == 48, "r15 offset");
_Static_assert(offsetof(fault_ctx_t, rflags) == 56, "rflags offset");
_Static_assert(offsetof(fault_ctx_t, rip) == 64, "rip offset");
_Static_assert(offsetof(fault_ctx_t, active) == 72, "active offset");

static uint64_t g_last_address;
static uint64_t g_last_error;
static uint64_t g_recoveries;

#define FAULT_MAX_GUARDS 24
typedef struct {
    uint64_t addr;
    uint64_t size;
    const char *owner;
} guard_entry_t;

static guard_entry_t g_guards[FAULT_MAX_GUARDS];

void fault_register_guard(uint64_t addr, uint64_t size, const char *owner)
{
    if (addr == 0 || size == 0) {
        return;
    }
    for (uint32_t i = 0; i < FAULT_MAX_GUARDS; i++) {
        if (g_guards[i].addr == addr) {
            g_guards[i].size = size;
            g_guards[i].owner = owner;
            return;
        }
    }
    for (uint32_t i = 0; i < FAULT_MAX_GUARDS; i++) {
        if (g_guards[i].addr == 0) {
            g_guards[i].addr = addr;
            g_guards[i].size = size;
            g_guards[i].owner = owner;
            return;
        }
    }
}

void fault_unregister_guard(uint64_t addr)
{
    for (uint32_t i = 0; i < FAULT_MAX_GUARDS; i++) {
        if (g_guards[i].addr == addr) {
            g_guards[i].addr = 0;
            g_guards[i].size = 0;
            g_guards[i].owner = NULL;
            return;
        }
    }
}

const char *fault_guard_owner(uint64_t addr)
{
    for (uint32_t i = 0; i < FAULT_MAX_GUARDS; i++) {
        if (g_guards[i].addr != 0 && addr >= g_guards[i].addr &&
            addr < g_guards[i].addr + g_guards[i].size) {
            return g_guards[i].owner;
        }
    }
    return NULL;
}

bool fault_recover(interrupt_frame_t *frame)
{
    if (!g_fault_ctx.active) {
        return false;
    }
    g_fault_ctx.active = 0;
    g_last_address = read_cr2();
    g_last_error = frame->error_code;
    g_recoveries++;

    frame->rip = g_fault_ctx.rip;
    frame->rsp = g_fault_ctx.rsp;
    frame->rflags = g_fault_ctx.rflags;
    frame->rbp = g_fault_ctx.rbp;
    frame->rbx = g_fault_ctx.rbx;
    frame->r12 = g_fault_ctx.r12;
    frame->r13 = g_fault_ctx.r13;
    frame->r14 = g_fault_ctx.r14;
    frame->r15 = g_fault_ctx.r15;
    return true;
}

uint64_t fault_last_address(void)
{
    return g_last_address;
}

uint64_t fault_last_error(void)
{
    return g_last_error;
}

uint64_t fault_recoveries(void)
{
    return g_recoveries;
}
