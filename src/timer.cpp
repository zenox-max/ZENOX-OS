#include "timer.h"
#include "io.h"
#include "apic.h"
#include "irq.h"

/*
 * Timer subsystem. The PIT channel 0 remains the fallback tick source; when the
 * local APIC is active the APIC timer (or TSC-deadline timer) drives the tick.
 * Calibration uses PIT channel 2 in polled mode, which needs no interrupts.
 */

namespace {

constexpr uint16_t kPitChannel0 = 0x40;
constexpr uint16_t kPitChannel2 = 0x42;
constexpr uint16_t kPitCommand = 0x43;
constexpr uint16_t kPort61 = 0x61;
constexpr uint32_t kPitBaseHz = 1193182u;
constexpr uint8_t kPitMode3Binary = 0x36; /* ch0, lobyte/hibyte, mode 3, binary */
constexpr uint8_t kPitMode0Binary = 0xB0; /* ch2, lobyte/hibyte, mode 0, binary */
constexpr uint32_t kCalibrationPitTicks = 47728; /* ~40 ms at 1.193182 MHz */
constexpr uint32_t kCalibrationMs = 40;
constexpr uint8_t kApicTimerVector = IRQ_VECTOR_LAPIC_TIMER;

volatile uint64_t g_ticks;
uint64_t g_tsc_khz;
uint32_t g_apic_counts_per_tick;
bool     g_apic_timer;
bool     g_tsc_deadline;
uint64_t g_tsc_per_tick;
uint64_t g_next_tsc;

/* ~10 ms (or the requested span) busy wait on PIT channel 2, no IRQs. */
void pit_delay_ticks(uint32_t ticks)
{
    if (ticks == 0) {
        ticks = 1;
    }
    if (ticks > 0xFFFF) {
        ticks = 0xFFFF;
    }
    uint8_t p61 = inb(kPort61);
    outb(kPort61, (uint8_t)(p61 & ~0x03u));       /* gate low, speaker off */
    outb(kPitCommand, kPitMode0Binary);
    outb(kPitChannel2, (uint8_t)(ticks & 0xFFu));
    outb(kPitChannel2, (uint8_t)((ticks >> 8) & 0xFFu));
    outb(kPort61, (uint8_t)((p61 & ~0x02u) | 0x01u)); /* gate high: start counting */
    while ((inb(kPort61) & 0x20u) == 0u) {
        /* wait for channel 2 output to go high (count reached zero) */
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
    pit_delay_ticks(kCalibrationPitTicks);
    uint32_t remaining = apic_timer_current();
    apic_timer_stop();

    uint32_t elapsed = 0xFFFFFFFFu - remaining;
    if (elapsed < 4000u) {
        return false;
    }
    g_apic_counts_per_tick = elapsed / (kCalibrationMs / (1000u / TIMER_HZ));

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
    /* Always program PIT channel 0: fallback tick source and reference clock. */
    constexpr uint32_t divisor = kPitBaseHz / TIMER_HZ;
    outb(kPitCommand, kPitMode3Binary);
    outb(kPitChannel0, static_cast<uint8_t>(divisor & 0xFFu));
    outb(kPitChannel0, static_cast<uint8_t>((divisor >> 8) & 0xFFu));
    g_ticks = 0;
    g_apic_timer = false;
    g_tsc_deadline = false;

    timer_calibrate_tsc();

    if (apic_active() && start_apic_timer()) {
        return;
    }

    /* Fallback: the PIT drives IRQ0 through the 8259 PIC. */
    irq_attach_isa(0, "pit", timer_on_irq);
    irq_unmask_isa(0);
}

void timer_on_irq(void)
{
    /* C++20 deprecates ++ on volatile objects; a plain read + store is fine. */
    g_ticks = g_ticks + 1u;
    if (g_tsc_deadline) {
        tsc_deadline_rearm();
    }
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
    pit_delay_ticks(kCalibrationPitTicks);
    const uint64_t t1 = rdtsc();
    g_tsc_khz = (t1 - t0) / kCalibrationMs; /* cycles per millisecond == kHz */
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
