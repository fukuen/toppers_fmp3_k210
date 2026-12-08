/*
 * K210 PWM backlight driver
 *
 * Maixduino LCD backlight: IO17 drives the gate of a PMOS high-side
 * switch (Q1).  The gate has a 10K pull-down, so the backlight is on
 * by default and IO17 low = on (active low).
 *
 * TIMER0 channel 0 is routed to IO17 via FPIOA function 190
 * (FUNC_TIMER0_TOGGLE1).  The timer runs from IN0 / 2 (13 MHz) at
 * 20 kHz.
 */
#include <stdint.h>
#include <sil.h>
#include "k210_pwm.h"

#define K210_TIMER0_BASE    0x502D0000UL
#define K210_SYSCTL_BASE    0x50440000UL
#define K210_FPIOA_BASE     0x502B0000UL

#define TIMER_LOAD_COUNT    0x00UL
#define TIMER_CONTROL       0x08UL
#define TIMER_LOAD_COUNT2   0xB0UL

#define TIMER_CR_ENABLE         (1UL << 0)
#define TIMER_CR_USER_MODE      (1UL << 1)
#define TIMER_CR_INTERRUPT_MASK (1UL << 2)
#define TIMER_CR_PWM_ENABLE     (1UL << 3)

#define SYSCTL_CLK_SEL0     0x20UL
#define SYSCTL_CLK_EN_CENT  0x28UL
#define SYSCTL_CLK_EN_PERI  0x2CUL
#define SYSCTL_CLK_TH2      0x40UL

#define CLKEN_CENT_APB0     (1UL << 3)
#define CLKEN_PERI_TIMER0   (1UL << 21)
#define CLKSEL_TIMER0       (1UL << 13)

#define FPIOA_BL_PIN        17U
#define FPIOA_FUNC_TIMER0   190UL      /* FUNC_TIMER0_TOGGLE1 */
#define FPIOA_TIMER_CFG(func) \
    ((func) | (0xFUL << 8) | (1UL << 12))   /* ds=15, oe_en=1 */

#define PWM_FREQUENCY_HZ    20000UL
#define TIMER_CLOCK_HZ      13000000UL  /* IN0 26 MHz / 2 */

static int pwm_initialized;
static unsigned int pwm_periods;
static int pwm_brightness = 100;

static void
timer_write(uint32_t off, uint32_t value)
{
    sil_wrw_mem((uint32_t *)(K210_TIMER0_BASE + off), value);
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

void
k210_pwm_init(void)
{
    if (pwm_initialized) {
        return;
    }
    pwm_initialized = 1;

    /* APB0 + TIMER0 clocks. */
    sysctl_write(SYSCTL_CLK_EN_CENT,
                 sysctl_read(SYSCTL_CLK_EN_CENT) | CLKEN_CENT_APB0);
    sysctl_write(SYSCTL_CLK_EN_PERI,
                 sysctl_read(SYSCTL_CLK_EN_PERI) | CLKEN_PERI_TIMER0);

    /* TIMER0 source = IN0, threshold 0 -> 26 MHz / 2. */
    sysctl_write(SYSCTL_CLK_SEL0,
                 sysctl_read(SYSCTL_CLK_SEL0) & ~CLKSEL_TIMER0);
    sysctl_write(SYSCTL_CLK_TH2,
                 sysctl_read(SYSCTL_CLK_TH2) & ~0xFFUL);

    /* Route IO17 to TIMER0 channel 0. */
    sil_wrw_mem((uint32_t *)(K210_FPIOA_BASE + (FPIOA_BL_PIN * 4UL)),
                FPIOA_TIMER_CFG(FPIOA_FUNC_TIMER0));

    pwm_periods = TIMER_CLOCK_HZ / PWM_FREQUENCY_HZ;
    if (pwm_periods < 4U) {
        pwm_periods = 4U;
    }

    timer_write(TIMER_CONTROL, 0U);
    timer_write(TIMER_LOAD_COUNT, pwm_periods);
    timer_write(TIMER_LOAD_COUNT2, pwm_periods);
    timer_write(TIMER_CONTROL,
                TIMER_CR_ENABLE | TIMER_CR_USER_MODE
                | TIMER_CR_INTERRUPT_MASK | TIMER_CR_PWM_ENABLE);

    k210_pwm_set_backlight(100);
}

void
k210_pwm_set_backlight(int percent)
{
    unsigned int high_count;
    unsigned int low_count;

    if (!pwm_initialized) {
        k210_pwm_init();
    }
    if (percent < 0) {
        percent = 0;
    }
    if (percent > 100) {
        percent = 100;
    }

    /*
     * Active low: the pin must be low for `percent` of the period,
     * so the timer's high phase is (100 - percent).
     * Keep both phases non-zero (the timer needs at least one count).
     */
    high_count = (pwm_periods * (unsigned int)(100 - percent)) / 100U;
    if (high_count < 1U) {
        high_count = 1U;
    }
    if (high_count >= pwm_periods) {
        high_count = pwm_periods - 1U;
    }
    low_count = pwm_periods - high_count;

    timer_write(TIMER_CONTROL, 0U);
    timer_write(TIMER_LOAD_COUNT, low_count);
    timer_write(TIMER_LOAD_COUNT2, high_count);
    timer_write(TIMER_CONTROL,
                TIMER_CR_ENABLE | TIMER_CR_USER_MODE
                | TIMER_CR_INTERRUPT_MASK | TIMER_CR_PWM_ENABLE);

    pwm_brightness = percent;
}

int
k210_pwm_get_backlight(void)
{
    return pwm_brightness;
}
