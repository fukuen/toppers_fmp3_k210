/*
 * K210 GPIO/FPIOA driver
 *
 * Maixduino RGB LED (active low):
 *   IO13 = LED_R, IO12 = LED_G, IO14 = LED_B
 * KEY0: IO16 (active low, pull-up)
 */
#ifndef K210_GPIO_H
#define K210_GPIO_H

#ifdef __cplusplus
extern "C" {
#endif

#define K210_LED_R_PIN   13U
#define K210_LED_G_PIN   12U
#define K210_LED_B_PIN   14U
#define K210_KEY_PIN     16U

#define K210_LED_R_GPIOHS   0U
#define K210_LED_G_GPIOHS   1U
#define K210_LED_B_GPIOHS   2U
#define K210_KEY_GPIOHS     3U

void k210_gpio_init(void);

/* Active-high logical color: r/g/b = 0 or 1. */
void k210_rgb_set(int r, int g, int b);
int  k210_rgb_test(void);   /* cycle red/green/blue/white/off */

/* Raw GPIOHS level: 1 = high (KEY released), 0 = low (KEY pressed). */
int  k210_key_get(void);
int  k210_key_pressed(void);

/* Generic GPIOHS API (channel 0..31). */
void k210_gpiohs_config(unsigned int ch, int output, int pullup);
void k210_gpiohs_config_pin(unsigned int fpioa_pin, unsigned int ch,
                            int output, int pullup);
void k210_gpiohs_write(unsigned int ch, int value);
int  k210_gpiohs_read(unsigned int ch);

#ifdef __cplusplus
}
#endif

#endif /* K210_GPIO_H */
