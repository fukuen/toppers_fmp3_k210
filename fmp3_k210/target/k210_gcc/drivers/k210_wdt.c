/*
 * K210 watchdog timer driver (WDT0)
 */
#include <stdint.h>
#include <sil.h>
#include "k210_wdt.h"

#define K210_WDT0_BASE      0x50400000UL
#define K210_SYSCTL_BASE    0x50440000UL

#define WDT_CR              0x00UL
#define WDT_TORR            0x04UL
#define WDT_CCVR            0x08UL
#define WDT_CRR             0x0CUL
#define WDT_STAT            0x10UL
#define WDT_EOI             0x14UL

#define WDT_CR_ENABLE       (1UL << 0)
#define WDT_CR_RMOD_RESET   (0UL << 1)
#define WDT_CR_RMOD_INT     (1UL << 1)
#define WDT_CRR_KEY         0x76UL

#define SYSCTL_CLK_FREQ     0x04UL
#define SYSCTL_CLKEN_CENT   0x28UL
#define SYSCTL_CLKEN_PERI   0x2CUL
#define SYSCTL_PERI_RESET   0x34UL
#define SYSCTL_CLK_TH6      0x50UL

#define CLKEN_CENT_APB1     (1UL << 4)
#define CLKEN_PERI_WDT0     (1UL << 24)
#define RESET_WDT0          (1UL << 24)

static int wdt_initialized;

static uint32_t
wdt_read(uint32_t off)
{
    return sil_rew_mem((uint32_t *)(K210_WDT0_BASE + off));
}

static void
wdt_write(uint32_t off, uint32_t value)
{
    sil_wrw_mem((uint32_t *)(K210_WDT0_BASE + off), value);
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

static uint32_t
wdt_clock(void)
{
    /* SYSCTL threshold 0 gives IN0 / 2. */
    return in0_frequency() / 2U;
}

static unsigned int
log2_u64(uint64_t value)
{
    unsigned int result = 0U;

    while (value > 1U) {
        value >>= 1;
        result++;
    }
    return result;
}

static unsigned int
wdt_top(unsigned int timeout_ms, uint32_t clock)
{
    uint64_t value = ((uint64_t)timeout_ms * (uint64_t)clock) / 1000ULL;
    unsigned int top;

    value >>= 16;
    if (value == 0U) {
        return 0U;
    }
    top = log2_u64(value);
    if (top > 15U) {
        top = 15U;
    }
    return top;
}

void
k210_wdt_init(void)
{
    if (wdt_initialized) {
        return;
    }
    wdt_initialized = 1;

    /* APB1, WDT0 peripheral clock, threshold 0 (IN0 / 2). */
    sysctl_write(SYSCTL_CLKEN_CENT,
                 sysctl_read(SYSCTL_CLKEN_CENT) | CLKEN_CENT_APB1);
    sysctl_write(SYSCTL_CLKEN_PERI,
                 sysctl_read(SYSCTL_CLKEN_PERI) | CLKEN_PERI_WDT0);
    sysctl_write(SYSCTL_CLK_TH6,
                 sysctl_read(SYSCTL_CLK_TH6) & ~0xFFUL);

    /* Reset WDT0. */
    sysctl_write(SYSCTL_PERI_RESET,
                 sysctl_read(SYSCTL_PERI_RESET) | RESET_WDT0);
    for (volatile uint32_t i = 0U; i < 1000U; i++) {
        __asm__ volatile("nop");
    }
    sysctl_write(SYSCTL_PERI_RESET,
                 sysctl_read(SYSCTL_PERI_RESET) & ~RESET_WDT0);
}

int
k210_wdt_start(unsigned int timeout_ms, int reset_mode)
{
    unsigned int top;

    if (timeout_ms == 0U) {
        return -1;
    }

    k210_wdt_init();
    top = wdt_top(timeout_ms, wdt_clock());

    /* CRR key unlocks the control register on the K210 WDT. */
    wdt_write(WDT_CRR, WDT_CRR_KEY);
    wdt_write(WDT_CR, 0U);
    wdt_write(WDT_TORR, ((uint32_t)top << 4) | (uint32_t)top);
    wdt_write(WDT_CRR, WDT_CRR_KEY);
    wdt_write(WDT_CR, WDT_CR_ENABLE
              | (reset_mode ? WDT_CR_RMOD_RESET : WDT_CR_RMOD_INT));
    /* Reload the counter after the enable bit is set. */
    wdt_write(WDT_CRR, WDT_CRR_KEY);

    return k210_wdt_timeout_ms();
}

void
k210_wdt_feed(void)
{
    wdt_write(WDT_CRR, WDT_CRR_KEY);
}

void
k210_wdt_stop(void)
{
    wdt_write(WDT_CRR, WDT_CRR_KEY);
    wdt_write(WDT_CR, 0U);
}

int
k210_wdt_remaining_ms(void)
{
    uint64_t remaining;
    uint64_t count_rate = (uint64_t)wdt_clock() / 2ULL;

    /*
     * CCVR decrements at half the WDT clock, which is also why the
     * timeout is 2^(top + 17) / wdt_clock.
     */
    remaining = ((uint64_t)wdt_read(WDT_CCVR) * 1000ULL) / count_rate;
    if (remaining > 0x7FFFFFFFULL) {
        return 0x7FFFFFFF;
    }
    return (int)remaining;
}

int
k210_wdt_timeout_ms(void)
{
    uint32_t torr = wdt_read(WDT_TORR);
    unsigned int top = torr & 0xFU;
    uint64_t cycles = (uint64_t)1 << (top + 17);
    uint64_t ms = (cycles * 1000ULL) / wdt_clock();

    if (ms > 0x7FFFFFFFULL) {
        return 0x7FFFFFFF;
    }
    return (int)ms;
}
