#include "timer.h"
#include "io.h"
#include "apic.h"
#include "irq.h"
#include "thread.h"

/*
 * Timer subsystem (kernel 0.1.0, M4).
 *
 * The PIT is the reference clock and the fallback tick source. The LAPIC timer
 * (periodic, or TSC-deadline one-shot when the CPU exposes it) drives the tick
 * when the APIC is active.
 *
 * Calibration is done against the PIT with the CPU halted: under emulation the
 * LAPIC timer advances at a different rate while the CPU is busy than while it
 * is idle, so busy-wait windows mis-calibrate the period. On hardware the rate
 * is constant and the same method is exact.
 *
 * The periodic LAPIC period is then refined in a closed loop by counting LAPIC
 * and PIT interrupts over the same window - two timers observed in the same
 * regime, with no dependence on TSC-vs-hlt accounting.
 */

namespace {

constexpr uint16_t kPitChannel0 = 0x40;
constexpr uint16_t kPitChannel2 = 0x42;
constexpr uint16_t kPort61 = 0x61;
constexpr uint16_t kPitCommand = 0x43;
constexpr uint32_t kPitBaseHz = 1193182u;
constexpr uint8_t kPitMode2Binary = 0x34; /* ch0, lobyte/hibyte, mode 2, binary */
constexpr uint8_t kPitMode0Ch2 = 0xB0;    /* ch2, lobyte/hibyte, mode 0, binary */
constexpr uint32_t kCalibrationTicks = 10;     /* 10 PIT ticks = 100 ms */
constexpr uint32_t kTscWindowPitTicks = 47728; /* ~40 ms polled window */
constexpr uint32_t kRefinePitTicks = 30;       /* 300 ms per refinement pass */
constexpr uint8_t kApicTimerVector = IRQ_VECTOR_LAPIC_TIMER;

volatile uint64_t g_ticks;
volatile uint64_t g_pit_cal_ticks;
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

/* Busy-wait on PIT channel 2 (polled, no interrupts), used only for TSC
 * calibration: the TSC is host-time based, so a busy window avoids
 * hlt-related TSC accounting quirks in emulation. */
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

void pit_calibration_irq(void)
{
    g_pit_cal_ticks = g_pit_cal_ticks + 1u;
}

/* Replace the ISA IRQ0 handler; returns the vector or -1. */
int pit_set_handler(const char *name, void (*fn)(void))
{
    int v = irq_vector_for_isa(0);
    if (v >= 0) {
        irq_detach(v);
    }
    v = irq_attach_isa(0, name, fn);
    if (v >= 0) {
        irq_unmask_isa(0);
    }
    return v;
}

void tsc_deadline_rearm(void)
{
    g_next_tsc += g_tsc_per_tick;
    apic_timer_tsc_deadline(g_next_tsc);
}

/* Measure the LAPIC period against PIT interrupts and scale the initial count
 * until 20 LAPIC ticks line up with 20 PIT ticks (both 100 Hz). */
void refine_apic_period(void)
{
    for (int pass = 0; pass < 2; pass++) {
        g_pit_cal_ticks = 0;
        g_ticks = 0;
        while (g_pit_cal_ticks < kRefinePitTicks) {
            cpu_hlt();
        }
        const uint64_t apic_ticks = g_ticks;
        const uint64_t pit_ticks = g_pit_cal_ticks;
        if (apic_ticks == 0 || pit_ticks == 0) {
            return;
        }
        uint64_t corrected = (uint64_t)g_apic_counts_per_tick * apic_ticks / pit_ticks;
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

/* Initial LAPIC calibration against 10 PIT ticks, then start the tick. */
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

    if (pit_set_handler("pit", timer_on_irq) < 0) {
        return;
    }

    /* Interrupts are enabled only while calibrating; all other sources are
     * still masked at this point. */
    cpu_sti();
    timer_calibrate_tsc();

    if (apic_active() && start_apic_timer()) {
        if (!g_tsc_deadline) {
            /* The PIT now serves only as the refinement reference. */
            pit_set_handler("pit-cal", pit_calibration_irq);
            refine_apic_period();
        }
        const int pit_vector = irq_vector_for_isa(0);
        if (pit_vector >= 0) {
            irq_detach(pit_vector);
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

bool timer_measure_rate(uint32_t window_pit_ticks, uint32_t *apic_ticks, uint32_t *pit_ticks)
{
    if (!g_apic_timer || window_pit_ticks == 0) {
        return false;
    }
    int v = pit_set_handler("pit-rate", pit_calibration_irq);
    if (v < 0) {
        return false;
    }
    g_pit_cal_ticks = 0;
    const uint64_t a0 = g_ticks;
    while (g_pit_cal_ticks < window_pit_ticks) {
        cpu_hlt();
    }
    *apic_ticks = (uint32_t)(g_ticks - a0);
    *pit_ticks = (uint32_t)g_pit_cal_ticks;
    irq_detach(v);
    return true;
}
