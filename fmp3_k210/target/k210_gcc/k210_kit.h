/*
 * K210 / Maixduino board definitions for TOPPERS/FMP3
 */
#ifndef K210_KIT_H
#define K210_KIT_H

#define TARGET_NAME  "Maixduino <K210, RISC-V>"

/*
 * CPU clock.  The K210 boot ROM leaves the CPU at 390 MHz (PLL0/2) on
 * this board; the measured CLINT mtime is about 7.75 MHz, matching
 * CPU/50.  CORE_CLK_MHZ is used only for performance-monitor conversion.
 */
#define CORE_CLK_MHZ  390

/*
 * Fallback CLINT mtime frequency for code paths that use the integer
 * MTIMER_FREQ_MHZ.  The K210-specific rational conversion below uses
 * 39/5 = 7.8 MHz (390 MHz / 50), which matches the measured value.
 */
#define MTIMER_FREQ_MHZ  8

#define K210_MTIMER_TICKS_PER_US_NUM  39
#define K210_MTIMER_TICKS_PER_US_DEN   5

/*
 * Short delay calibration (conservative; only used for UART polling).
 */
#define SIL_DLY_TIM1    6
#define SIL_DLY_TIM2    3

/*
 * Static newlib heap.
 */
#ifndef TARGET_HEAP_SIZE
#define TARGET_HEAP_SIZE  (64 * 1024)
#endif

/*
 * Optional UARTHS divisor override (e.g. -DUARTHS_DIV=225).
 */
/* #define UARTHS_DIV 225 */

#endif /* K210_KIT_H */
