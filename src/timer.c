#include "timer.h"
#include "io.h"

#define PIT_CH0   0x40
#define PIT_CMD   0x43
#define PIT_BASE  1193182u

static volatile uint64_t g_ticks;
static uint64_t g_tsc_khz;

void timer_init(void)
{
    uint32_t divisor = PIT_BASE / TIMER_HZ; /* 11931 -> 100.006 Hz */
    outb(PIT_CMD, 0x36);                    /* ch0, lobyte/hibyte, mode 3, binary */
    outb(PIT_CH0, (uint8_t)(divisor & 0xFFu));
    outb(PIT_CH0, (uint8_t)((divisor >> 8) & 0xFFu));
    g_ticks = 0;
    g_tsc_khz = 0;
}

void timer_on_irq(void)
{
    g_ticks++;
}

uint64_t timer_ticks(void)
{
    uint64_t flags = irq_save();
    uint64_t t = g_ticks;
    irq_restore(flags);
    return t;
}

uint64_t timer_seconds(void)
{
    return timer_ticks() / TIMER_HZ;
}

void timer_wait_ticks(uint64_t n)
{
    uint64_t target = timer_ticks() + n;
    while (timer_ticks() < target) {
        cpu_hlt();
    }
}

void timer_calibrate_tsc(void)
{
    const uint64_t window = 20; /* 200 ms */
    uint64_t t0 = rdtsc();
    timer_wait_ticks(window);
    uint64_t t1 = rdtsc();
    /* kHz = cycles / seconds = delta / (window / TIMER_HZ) / 1000 */
    g_tsc_khz = (t1 - t0) / (window * 10u);
}

uint64_t timer_tsc_khz(void)
{
    return g_tsc_khz;
}
