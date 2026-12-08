/*
 * K210 RTC driver (Maixduino)
 */
#ifndef K210_RTC_H
#define K210_RTC_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int year;       /* full year, e.g. 2026 */
    int month;      /* 1..12 */
    int day;        /* 1..31 */
    int hour;       /* 0..23 */
    int minute;     /* 0..59 */
    int second;     /* 0..59 */
    int week;       /* 0 = Sunday .. 6 = Saturday */
} K210_RTC_TIME;

void k210_rtc_init(void);

/* Returns 0 on success, negative on failure. */
int k210_rtc_set(const K210_RTC_TIME *time);
int k210_rtc_get(K210_RTC_TIME *time);
int k210_rtc_set_ymdhms(int year, int month, int day,
                        int hour, int minute, int second);

#ifdef __cplusplus
}
#endif

#endif /* K210_RTC_H */
