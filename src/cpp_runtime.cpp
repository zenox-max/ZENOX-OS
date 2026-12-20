#include <stddef.h>
#include <stdint.h>

#include "memory.h"
#include "console.h"
#include "io.h"

/*
 * Minimal freestanding C++ runtime for the ZenoxOS kernel.
 *
 * Policy (docs/cpp-freestanding-plan.md):
 *  - no hosted C++ library, exceptions or RTTI;
 *  - the global operators come from the kernel heap;
 *  - no global constructors/destructors: .init_array is never invoked and
 *    static destruction is a link error on purpose.
 */

namespace {

[[noreturn]] void runtime_panic(const char *what)
{
    kprintf("\n!! C++ runtime: %s\n", what);
    for (;;) {
        cpu_cli();
        cpu_hlt();
    }
}

} // namespace

void *operator new(size_t size)
{
    void *p = kmalloc(size);
    if (p == nullptr) {
        runtime_panic("operator new out of memory");
    }
    return p;
}

void *operator new[](size_t size)
{
    return ::operator new(size);
}

void operator delete(void *p) noexcept
{
    (void)p; /* the kernel bump heap cannot free yet */
}

void operator delete[](void *p) noexcept
{
    ::operator delete(p);
}

void operator delete(void *p, size_t) noexcept
{
    ::operator delete(p);
}

void operator delete[](void *p, size_t) noexcept
{
    ::operator delete[](p);
}

extern "C" void __cxa_pure_virtual(void)
{
    runtime_panic("pure virtual function call");
}

/*
 * Single-threaded static guards. The project policy avoids function-local
 * statics; these exist so a stray one links and initializes exactly once.
 * Revisit when the scheduler introduces concurrency (M4).
 */
extern "C" int __cxa_guard_acquire(uint64_t *guard)
{
    return *reinterpret_cast<volatile char *>(guard) == 0 ? 1 : 0;
}

extern "C" void __cxa_guard_release(uint64_t *guard)
{
    *reinterpret_cast<volatile char *>(guard) = 1;
}

extern "C" void __cxa_guard_abort(uint64_t *)
{
}
