/*
 * K210 GPIO/FPIOA driver
 *
 * Uses the K210 GPIOHS block.  FPIOA configuration is written directly
 * (channel select, drive strength, output/input enable, pull-up/down).
 */
#include <sil.h>
#include "k210_gpio.h"

#define K210_FPIOA_BASE     0x502B0000UL
#define K210_GPIOHS_BASE    0x38001000UL
#define K210_SYSCTL_BASE    0x50440000UL

#define GPIOHS_INPUT_VAL    0x00UL
#define GPIOHS_INPUT_EN     0x04UL
#define GPIOHS_OUTPUT_EN    0x08UL
#define GPIOHS_OUTPUT_VAL   0x0CUL
#define GPIOHS_PULLUP_EN    0x10UL

/*
 * FPIOA function configuration bits:
 *   [7:0]   ch_sel
 *   [11:8]  ds
 *   [12]    oe_en
 *   [16]    pu
 *   [17]    pd
 *   [20]    ie_en
 *   [23]    st
 */
#define FPIOA_GPIO_CFG(ch, pullup, pulldown) \
    ((uint32_t)(ch) | (0xFUL << 8) | (1UL << 12) \
     | ((pullup) ? (1UL << 16) : 0UL) \
     | ((pulldown) ? (1UL << 17) : 0UL) \
     | (1UL << 20) | (1UL << 23))

#define FPIOA_REG(pin) \
    ((uint32_t *)(K210_FPIOA_BASE + ((pin) * 4UL)))

#define GPIOHS_REG(off) \
    ((uint32_t *)(K210_GPIOHS_BASE + (off)))

static int gpio_initialized;

static void
fpioa_config(unsigned int pin, uint32_t cfg)
{
    sil_wrw_mem(FPIOA_REG(pin), cfg);
}

static void
gpiohs_set_bit(uint32_t off, unsigned int ch, int value)
{
    uint32_t bit = 1UL << ch;
    uint32_t reg = sil_rew_mem(GPIOHS_REG(off));

    if (value) {
        reg |= bit;
    }
    else {
        reg &= ~bit;
    }
    sil_wrw_mem(GPIOHS_REG(off), reg);
}

void
k210_gpiohs_config_pin(unsigned int fpioa_pin, unsigned int ch,
                       int output, int pullup)
{
    if (ch >= 32U) {
        return;
    }
    fpioa_config(fpioa_pin,
                 FPIOA_GPIO_CFG(24U + ch, pullup ? 1 : 0, output ? 1 : 0));
    k210_gpiohs_config(ch, output, pullup);
}

void
k210_gpiohs_config(unsigned int ch, int output, int pullup)
{
    uint32_t bit;

    if (ch >= 32U) {
        return;
    }
    bit = 1UL << ch;

    if (output) {
        /* Disable input, enable output. */
        sil_wrw_mem(GPIOHS_REG(GPIOHS_INPUT_EN),
                    sil_rew_mem(GPIOHS_REG(GPIOHS_INPUT_EN)) & ~bit);
        sil_wrw_mem(GPIOHS_REG(GPIOHS_OUTPUT_EN),
                    sil_rew_mem(GPIOHS_REG(GPIOHS_OUTPUT_EN)) | bit);
    }
    else {
        /* Disable output, enable input. */
        sil_wrw_mem(GPIOHS_REG(GPIOHS_OUTPUT_EN),
                    sil_rew_mem(GPIOHS_REG(GPIOHS_OUTPUT_EN)) & ~bit);
        sil_wrw_mem(GPIOHS_REG(GPIOHS_INPUT_EN),
                    sil_rew_mem(GPIOHS_REG(GPIOHS_INPUT_EN)) | bit);
        gpiohs_set_bit(GPIOHS_PULLUP_EN, ch, pullup ? 1 : 0);
    }
}

void
k210_gpiohs_write(unsigned int ch, int value)
{
    if (ch < 32U) {
        gpiohs_set_bit(GPIOHS_OUTPUT_VAL, ch, value ? 1 : 0);
    }
}

int
k210_gpiohs_read(unsigned int ch)
{
    if (ch >= 32U) {
        return 0;
    }
    return((sil_rew_mem(GPIOHS_REG(GPIOHS_INPUT_VAL)) >> ch) & 1U) != 0U;
}

void
k210_gpio_init(void)
{
    if (gpio_initialized) {
        return;
    }
    gpio_initialized = 1;

    /*
     * APB0/GPIO/FPIOA clock enable.  The boot ROM normally leaves these
     * on, but set them explicitly so the driver is self-contained.
     */
    sil_wrw_mem((uint32_t *)(K210_SYSCTL_BASE + 0x28UL),
                sil_rew_mem((uint32_t *)(K210_SYSCTL_BASE + 0x28UL))
                | (1UL << 3));                   /* APB0 */
    sil_wrw_mem((uint32_t *)(K210_SYSCTL_BASE + 0x2CUL),
                sil_rew_mem((uint32_t *)(K210_SYSCTL_BASE + 0x2CUL))
                | (1UL << 5) | (1UL << 20));      /* GPIO, FPIOA */

    /* RGB LED: active low, start all off. */
    k210_gpiohs_config_pin(K210_LED_R_PIN, K210_LED_R_GPIOHS, 1, 0);
    k210_gpiohs_config_pin(K210_LED_G_PIN, K210_LED_G_GPIOHS, 1, 0);
    k210_gpiohs_config_pin(K210_LED_B_PIN, K210_LED_B_GPIOHS, 1, 0);
    k210_gpiohs_write(K210_LED_R_GPIOHS, 1);
    k210_gpiohs_write(K210_LED_G_GPIOHS, 1);
    k210_gpiohs_write(K210_LED_B_GPIOHS, 1);

    /* KEY0: GPIOHS3, input, pull-up (active low). */
    k210_gpiohs_config_pin(K210_KEY_PIN, K210_KEY_GPIOHS, 0, 1);
}

void
k210_rgb_set(int r, int g, int b)
{
    k210_gpio_init();
    /* Active low: logical 1 -> pin low. */
    k210_gpiohs_write(K210_LED_R_GPIOHS, r ? 0 : 1);
    k210_gpiohs_write(K210_LED_G_GPIOHS, g ? 0 : 1);
    k210_gpiohs_write(K210_LED_B_GPIOHS, b ? 0 : 1);
}

int
k210_rgb_test(void)
{
    static const unsigned char colors[5][3] = {
        {1, 0, 0},   /* red */
        {0, 1, 0},   /* green */
        {0, 0, 1},   /* blue */
        {1, 1, 1},   /* white */
        {0, 0, 0}    /* off */
    };
    static int index;
    int current = index;

    k210_rgb_set(colors[current][0], colors[current][1], colors[current][2]);
    index = (index + 1) % 5;
    return current;
}

int
k210_key_get(void)
{
    k210_gpio_init();
    return k210_gpiohs_read(K210_KEY_GPIOHS);
}

int
k210_key_pressed(void)
{
    return !k210_key_get();
}
