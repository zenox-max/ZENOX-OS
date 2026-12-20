#include "timer.h"
#include "io.h"

/*
 * M1 pilot: this module was converted from C to C++ while keeping its public
 * C ABI (declared extern "C" in timer.h). Internal state uses an anonymous
 * namespace and constexpr; the behavior is unchanged.
 */

namespace {

constexpr uint16_t kPitChannel0 = 0x40;
constexpr uint16_t kPitCommand = 0x43;
constexpr uint32_t kPitBaseHz = 1193182u;
constexpr uint8_t kPitMode3Binary = 0x36; /* ch0, lobyte/hibyte, mode 3, binary */

volatile uint64_t g_ticks;
uint64_t g_tsc_khz;

} // namespace

void timer_init(void)
{
    constexpr uint32_t divisor = kPitBaseHz / TIMER_HZ; /* 11931 -> 100.006 Hz */
    outb(kPitCommand, kPitMode3Binary);
    outb(kPitChannel0, static_cast<uint8_t>(divisor & 0xFFu));
    outb(kPitChannel0, static_cast<uint8_t>((divisor >> 8) & 0xFFu));
    g_ticks = 0;
    g_tsc_khz = 0;
}

void timer_on_irq(void)
{
    /* C++20 deprecates ++ on volatile objects; a plain read + store is fine. */
    g_ticks = g_ticks + 1u;
}

uint64_t timer_ticks(void)
{
    const uint64_t flags = irq_save();
    const uint64_t ticks = g_ticks;
    irq_restore(flags);
    return ticks;
}

uint64_t timer_seconds(void)
{
    return timer_ticks() / TIMER_HZ;
}

void timer_wait_ticks(uint64_t n)
{
    const uint64_t target = timer_ticks() + n;
    while (timer_ticks() < target) {
        cpu_hlt();
    }
}

void timer_calibrate_tsc(void)
{
    constexpr uint64_t window = 20; /* ticks, i.e. 200 ms at 100 Hz */
    const uint64_t t0 = rdtsc();
    timer_wait_ticks(window);
    const uint64_t t1 = rdtsc();
    /* kHz = cycles / seconds = delta / (window / TIMER_HZ) / 1000 */
    g_tsc_khz = (t1 - t0) / (window * 10u);
}

uint64_t timer_tsc_khz(void)
{
    return g_tsc_khz;
}
