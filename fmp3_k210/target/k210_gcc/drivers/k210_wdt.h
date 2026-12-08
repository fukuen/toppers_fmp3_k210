/*
 * K210 watchdog timer driver (WDT0)
 */
#ifndef K210_WDT_H
#define K210_WDT_H

#ifdef __cplusplus
extern "C" {
#endif

void k210_wdt_init(void);

/*
 * Start WDT0.  reset_mode != 0 selects system reset on timeout,
 * reset_mode == 0 only raises the status flag.
 * Returns the nominal timeout in milliseconds.
 */
int k210_wdt_start(unsigned int timeout_ms, int reset_mode);
void k210_wdt_feed(void);
void k210_wdt_stop(void);
int k210_wdt_remaining_ms(void);
int k210_wdt_timeout_ms(void);

#ifdef __cplusplus
}
#endif

#endif /* K210_WDT_H */
