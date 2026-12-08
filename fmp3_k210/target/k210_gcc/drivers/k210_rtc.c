/*
 * K210 RTC driver
 *
 * The RTC is clocked from IN0 (the 26 MHz oscillator) and uses the
 * initial-count register as a prescaler to produce one-second ticks.
 */
#include <stdint.h>
#include <sil.h>
#include <kernel.h>
#include "k210_rtc.h"

#define K210_RTC_BASE       0x50460000UL
#define K210_SYSCTL_BASE    0x50440000UL

#define RTC_DATE            0x00UL
#define RTC_TIME            0x04UL
#define RTC_INITIAL_COUNT   0x10UL
#define RTC_CURRENT_COUNT   0x14UL
#define RTC_REGISTER_CTRL   0x1CUL
#define RTC_EXTENDED        0x28UL

#define SYSCTL_CLK_FREQ     0x04UL
#define SYSCTL_CLKEN_CENT   0x28UL
#define SYSCTL_CLKEN_PERI   0x2CUL
#define SYSCTL_PERI_RESET   0x34UL

#define CLKEN_CENT_APB1     (1UL << 4)
#define CLKEN_PERI_RTC      (1UL << 29)
#define RESET_RTC           (1UL << 29)

/*
 * register_ctrl: timer_mask/alarm_mask = 0xFF means writable,
 * initial_count_mask/interrupt_register_mask = 1.
 */
#define RTC_CTRL_READ_EN    (1UL << 0)
#define RTC_CTRL_WRITE_EN   (1UL << 1)
#define RTC_CTRL_UNPROTECT  0x7FDFC000UL

static int rtc_initialized;

static uint32_t
rtc_read(uint32_t off)
{
    return sil_rew_mem((uint32_t *)(K210_RTC_BASE + off));
}

static void
rtc_write(uint32_t off, uint32_t value)
{
    sil_wrw_mem((uint32_t *)(K210_RTC_BASE + off), value);
}

static uint32_t
sysctl_read(uint32_t off)
{
    return sil_rew_mem((uint32_t *)(K210_SYSCTL_BASE + off));
}

static void
sysctl_write(uint32_t off, uint32_t value)
{
    sil_wrw_mem((uint32_t *)(K210_SYSCTL_BASE + off), value);
}

static uint32_t
in0_frequency(void)
{
    uint32_t freq = sysctl_read(SYSCTL_CLK_FREQ);

    /* The Maixduino uses a 26 MHz oscillator.  Ignore a missing or
     * implausible bootloader value. */
    if (freq < 1000000UL || freq > 100000000UL) {
        freq = 26000000UL;
    }
    return freq;
}

static int
weekday(int year, int month, int day)
{
    static const int offsets[12] = {
        0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4
    };

    if (month < 3) {
        year -= 1;
    }
    return (year + year / 4 - year / 100 + year / 400
            + offsets[month - 1] + day) % 7;
}

void
k210_rtc_init(void)
{
    if (rtc_initialized) {
        return;
    }
    rtc_initialized = 1;

    /* APB1 and RTC peripheral clocks. */
    sysctl_write(SYSCTL_CLKEN_CENT,
                 sysctl_read(SYSCTL_CLKEN_CENT) | CLKEN_CENT_APB1);
    sysctl_write(SYSCTL_CLKEN_PERI,
                 sysctl_read(SYSCTL_CLKEN_PERI) | CLKEN_PERI_RTC);

    /* Reset the RTC block. */
    sysctl_write(SYSCTL_PERI_RESET,
                 sysctl_read(SYSCTL_PERI_RESET) | RESET_RTC);
    for (volatile uint32_t i = 0U; i < 1000U; i++) {
        __asm__ volatile("nop");
    }
    sysctl_write(SYSCTL_PERI_RESET,
                 sysctl_read(SYSCTL_PERI_RESET) & ~RESET_RTC);

    /* Unprotect the time registers and enter setting mode. */
    rtc_write(RTC_REGISTER_CTRL, RTC_CTRL_WRITE_EN | RTC_CTRL_UNPROTECT);
    rtc_write(RTC_INITIAL_COUNT, in0_frequency());
    rtc_write(RTC_CURRENT_COUNT, 1U);

    /* Start the RTC. */
    rtc_write(RTC_REGISTER_CTRL, RTC_CTRL_READ_EN | RTC_CTRL_UNPROTECT);
}

int
k210_rtc_set(const K210_RTC_TIME *time)
{
    uint32_t date;
    uint32_t hw_time;
    uint32_t extended;
    int week;

    if (time == 0
            || time->year < 2000 || time->year > 2099
            || time->month < 1 || time->month > 12
            || time->day < 1 || time->day > 31
            || time->hour < 0 || time->hour > 23
            || time->minute < 0 || time->minute > 59
            || time->second < 0 || time->second > 59) {
        return -1;
    }

    k210_rtc_init();

    week = weekday(time->year, time->month, time->day);
    date = ((uint32_t)week & 0x7U)
           | (((uint32_t)time->day & 0x1FU) << 8)
           | (((uint32_t)time->month & 0xFU) << 16)
           | (((uint32_t)(time->year % 100)) << 20);
    hw_time = (((uint32_t)time->second & 0x3FU) << 10)
              | (((uint32_t)time->minute & 0x3FU) << 16)
              | (((uint32_t)time->hour & 0x1FU) << 24);
    extended = ((uint32_t)(time->year / 100)) & 0x1FU;

    rtc_write(RTC_REGISTER_CTRL, RTC_CTRL_WRITE_EN | RTC_CTRL_UNPROTECT);
    rtc_write(RTC_DATE, date);
    rtc_write(RTC_TIME, hw_time);
    rtc_write(RTC_EXTENDED, extended);

    /* Let the time registers synchronize before restarting the clock. */
    dly_tsk(1);

    rtc_write(RTC_REGISTER_CTRL, RTC_CTRL_READ_EN | RTC_CTRL_UNPROTECT);
    return 0;
}

int
k210_rtc_get(K210_RTC_TIME *time)
{
    uint32_t date;
    uint32_t hw_time;
    uint32_t extended;

    if (time == 0) {
        return -1;
    }

    k210_rtc_init();

    date = rtc_read(RTC_DATE);
    hw_time = rtc_read(RTC_TIME);
    extended = rtc_read(RTC_EXTENDED);

    time->second = (int)((hw_time >> 10) & 0x3FU);
    time->minute = (int)((hw_time >> 16) & 0x3FU);
    time->hour = (int)((hw_time >> 24) & 0x1FU);
    time->week = (int)(date & 0x7U);
    time->day = (int)((date >> 8) & 0x1FU);
    time->month = (int)((date >> 16) & 0xFU);
    time->year = (int)((extended & 0x1FU) * 100U)
                 + (int)((date >> 20) & 0xFFFU);

    if (time->year < 2000) {
        time->year += 2000;
    }
    return 0;
}

int
k210_rtc_set_ymdhms(int year, int month, int day,
                    int hour, int minute, int second)
{
    K210_RTC_TIME time;

    time.year = year;
    time.month = month;
    time.day = day;
    time.hour = hour;
    time.minute = minute;
    time.second = second;
    time.week = 0;

    return k210_rtc_set(&time);
}
