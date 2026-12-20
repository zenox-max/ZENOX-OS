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
