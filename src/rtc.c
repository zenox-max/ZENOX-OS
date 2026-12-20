#include "rtc.h"
#include "io.h"
#include <stdbool.h>

#define CMOS_ADDR 0x70
#define CMOS_DATA 0x71

static uint8_t cmos_read(uint8_t reg)
{
    outb(CMOS_ADDR, reg);
    return inb(CMOS_DATA);
}

static bool rtc_busy(void)
{
    return (cmos_read(0x0A) & 0x80u) != 0u;
}

static uint8_t bcd_to_bin(uint8_t v)
{
    return (uint8_t)((v & 0x0Fu) + ((v >> 4) * 10u));
}

void rtc_read(rtc_time_t *t)
{
    /* Wait out an in-progress update (can take up to ~2 ms). */
    for (uint32_t i = 0; i < 100000u && rtc_busy(); i++) {
    }

    uint8_t sec = cmos_read(0x00);
    uint8_t min = cmos_read(0x02);
    uint8_t hour = cmos_read(0x04);
    uint8_t day = cmos_read(0x07);
    uint8_t mon = cmos_read(0x08);
    uint8_t year = cmos_read(0x09);
    uint8_t regb = cmos_read(0x0B);

    if ((regb & 0x04u) == 0u) { /* BCD encoded */
        sec = bcd_to_bin(sec);
        min = bcd_to_bin(min);
        day = bcd_to_bin(day);
        mon = bcd_to_bin(mon);
        year = bcd_to_bin(year);
        uint8_t pm = (uint8_t)(hour & 0x80u);
        hour = (uint8_t)(bcd_to_bin((uint8_t)(hour & 0x7Fu)) | pm);
    }
    if ((regb & 0x02u) == 0u && (hour & 0x80u) != 0u) { /* 12-hour clock, PM */
        hour = (uint8_t)(((hour & 0x7Fu) + 12u) % 24u);
    }
    hour &= 0x7Fu;

    t->second = sec;
    t->minute = min;
    t->hour = hour;
    t->day = day;
    t->month = mon;
    t->year = (uint16_t)(2000u + year);
}
