/*
 * K210 PWM backlight driver (Maixduino LCD, IO17)
 */
#ifndef K210_PWM_H
#define K210_PWM_H

#ifdef __cplusplus
extern "C" {
#endif

void k210_pwm_init(void);

/*
 * Set the LCD backlight brightness (0-100 %).
 * The Maixduino backlight is active low (PMOS high-side switch).
 */
void k210_pwm_set_backlight(int percent);
int  k210_pwm_get_backlight(void);

#ifdef __cplusplus
}
#endif

#endif /* K210_PWM_H */
