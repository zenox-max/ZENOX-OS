#include "timer.h"
#include "io.h"
#include "apic.h"
#include "irq.h"
#include "thread.h"

/*
 * Timer subsystem. The PIT is the reference clock and the fallback tick
 * source; when the local APIC is active the APIC timer (periodic, or
 * TSC-deadline one-shot when the CPU supports it) drives the tick.
 *
 * Calibration deliberately waits on PIT interrupts with the CPU halted: under
 * emulation the LAPIC timer advances at a different rate while the CPU is busy
 * than while it is idle, so a busy-wait window would mis-calibrate the period.
 * On real hardware the rate is constant and this is equally correct.
 */

namespace {

constexpr uint16_t kPitChannel0 = 0x40;
constexpr uint16_t kPitChannel2 = 0x42;
constexpr uint16_t kPort61 = 0x61;
constexpr uint16_t kPitCommand = 0x43;
constexpr uint32_t kPitBaseHz = 1193182u;
constexpr uint8_t kPitMode2Binary = 0x34; /* ch0, lobyte/hibyte, mode 2, binary */
constexpr uint8_t kPitMode0Ch2 = 0xB0;    /* ch2, lobyte/hibyte, mode 0, binary */
constexpr uint32_t kCalibrationTicks = 10; /* 10 PIT ticks = 100 ms */
constexpr uint32_t kTscWindowPitTicks = 47728; /* ~40 ms polled window */
constexpr uint8_t kApicTimerVector = IRQ_VECTOR_LAPIC_TIMER;

volatile uint64_t g_ticks;
uint64_t g_tsc_khz;
uint32_t g_apic_counts_per_tick;
bool     g_apic_timer;
bool     g_tsc_deadline;
uint64_t g_tsc_per_tick;
uint64_t g_next_tsc;

void wait_pit_ticks(uint32_t ticks)
{
    const uint64_t start = timer_ticks();
    while (timer_ticks() - start < ticks) {
        cpu_hlt();
    }
}

void wait_timer_ticks(uint32_t ticks)
{
    const uint64_t start = timer_ticks();
    while (timer_ticks() - start < ticks) {
        cpu_hlt();
    }
}

/* Busy-wait on PIT channel 2 (polled, no interrupts). The TSC is host-time
 * based, so a busy window avoids hlt-related TSC accounting quirks in
 * emulation while remaining correct on hardware. */
void pit_busy_delay(uint32_t ticks)
{
    if (ticks == 0) {
        ticks = 1;
    }
    if (ticks > 0xFFFF) {
        ticks = 0xFFFF;
    }
    const uint8_t p61 = inb(kPort61);
    outb(kPort61, static_cast<uint8_t>(p61 & ~0x03u));
    outb(kPitCommand, kPitMode0Ch2);
    outb(kPitChannel2, static_cast<uint8_t>(ticks & 0xFFu));
    outb(kPitChannel2, static_cast<uint8_t>((ticks >> 8) & 0xFFu));
    outb(kPort61, static_cast<uint8_t>((p61 & ~0x02u) | 0x01u));
    while ((inb(kPort61) & 0x20u) == 0u) {
    }
}

void tsc_deadline_rearm(void)
{
    g_next_tsc += g_tsc_per_tick;
    apic_timer_tsc_deadline(g_next_tsc);
}

bool start_apic_timer(void)
{
    apic_timer_stop();
    apic_timer_divide(0x3); /* divide by 16 */
    apic_timer_init_count(0xFFFFFFFFu);
    wait_pit_ticks(kCalibrationTicks);
    const uint32_t remaining = apic_timer_current();
    apic_timer_stop();

    const uint32_t elapsed = 0xFFFFFFFFu - remaining;
    if (elapsed < 4000u) {
        return false;
    }
    g_apic_counts_per_tick = elapsed / kCalibrationTicks;

    if (irq_attach_vector(kApicTimerVector, "lapic-timer", timer_on_irq, IRQ_CTRL_APIC) < 0) {
        return false;
    }

    if (apic_get()->tsc_deadline && g_tsc_khz > 0) {
        g_tsc_per_tick = g_tsc_khz * (1000u / TIMER_HZ); /* kHz * ms */
        g_next_tsc = rdtsc() + g_tsc_per_tick;
        apic_timer_lvt(kApicTimerVector | (2u << 17));   /* TSC-deadline mode */
        tsc_deadline_rearm();
        g_tsc_deadline = true;
    } else {
        apic_timer_lvt(kApicTimerVector | (1u << 17));   /* periodic mode */
        apic_timer_init_count(g_apic_counts_per_tick);
        g_tsc_deadline = false;
    }
    g_apic_timer = true;
    return true;
}

/* Closed-loop correction: the initial count comes from a calibration window,
 * which is noisy under emulation. Measure the real period against the TSC and
 * scale the count until it matches 10 ms. On hardware one pass converges. */
void refine_apic_period(void)
{
    if (g_tsc_deadline || !g_apic_timer || g_tsc_khz == 0) {
        return;
    }
    for (int pass = 0; pass < 2; pass++) {
        g_ticks = 0;
        const uint64_t c0 = rdtsc();
        wait_timer_ticks(20);
        const uint64_t c1 = rdtsc();
        const uint64_t ticks = timer_ticks();
        const uint64_t elapsed_ms = (c1 - c0) / g_tsc_khz;
        if (ticks < 20 || elapsed_ms == 0) {
            return;
        }
        uint64_t corrected = (uint64_t)g_apic_counts_per_tick * ticks * 10u / elapsed_ms;
        if (corrected < g_apic_counts_per_tick / 2u) {
            corrected = g_apic_counts_per_tick / 2u;
        }
        if (corrected > g_apic_counts_per_tick * 2u) {
            corrected = g_apic_counts_per_tick * 2u;
        }
        g_apic_counts_per_tick = (uint32_t)corrected;
        apic_timer_stop();
        apic_timer_lvt(kApicTimerVector | (1u << 17));
        apic_timer_init_count(g_apic_counts_per_tick);
    }
    g_ticks = 0;
}

} // namespace

void timer_init(void)
{
    /* PIT channel 0: reference clock and fallback tick source. */
    constexpr uint32_t divisor = kPitBaseHz / TIMER_HZ;
    outb(kPitCommand, kPitMode2Binary);
    outb(kPitChannel0, static_cast<uint8_t>(divisor & 0xFFu));
    outb(kPitChannel0, static_cast<uint8_t>((divisor >> 8) & 0xFFu));
    g_ticks = 0;
    g_apic_timer = false;
    g_tsc_deadline = false;

    int pit_vector = irq_attach_isa(0, "pit", timer_on_irq);
    irq_unmask_isa(0);

    /* Calibration window: interrupts are enabled only for the PIT and the CPU
     * is halted between ticks, matching the regime the timer runs in. */
    cpu_sti();
    timer_calibrate_tsc();

    if (apic_active()) {
        if (start_apic_timer()) {
            irq_detach(pit_vector); /* APIC timer owns the tick now */
            refine_apic_period();
        }
    }

    cpu_cli();
    g_ticks = 0;
}

void timer_on_irq(void)
{
    /* C++20 deprecates ++ on volatile objects; a plain read + store is fine. */
    g_ticks = g_ticks + 1u;
    if (g_tsc_deadline) {
        tsc_deadline_rearm();
    }
    sched_tick();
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
    const uint64_t t0 = rdtsc();
    pit_busy_delay(kTscWindowPitTicks);
    const uint64_t t1 = rdtsc();
    /* cycles per millisecond == kHz; the polled PIT window is ~40 ms. */
    g_tsc_khz = (t1 - t0) * 1000u / ((uint64_t)kTscWindowPitTicks * 1000000u / kPitBaseHz);
}

uint64_t timer_tsc_khz(void)
{
    return g_tsc_khz;
}

bool timer_uses_apic(void)
{
    return g_apic_timer;
}

bool timer_uses_tsc_deadline(void)
{
    return g_tsc_deadline;
}
