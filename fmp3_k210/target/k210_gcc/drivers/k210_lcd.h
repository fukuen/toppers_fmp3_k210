/*
 * K210 ST7789 LCD driver (Maixduino 2.4" LCD, 240x320)
 */
#ifndef K210_LCD_H
#define K210_LCD_H

#ifdef __cplusplus
extern "C" {
#endif

/* Initialize the panel and fill it with the next test color. */
int k210_lcd_test(void);

/* Rotation: 0 = landscape 320x240 (default), 1 = portrait 240x320,
 * 2 = landscape mirrored, 3 = portrait mirrored. */
#define K210_LCD_ROT_LANDSCAPE       0
#define K210_LCD_ROT_PORTRAIT        1
#define K210_LCD_ROT_LANDSCAPE_FLIP  2
#define K210_LCD_ROT_PORTRAIT_FLIP   3

/* Explicit API. */
void k210_lcd_init(void);
void k210_lcd_set_rotation(int rotation);
void k210_lcd_fill(unsigned int rgb565);
void k210_lcd_fill_rect(unsigned int x, unsigned int y,
                        unsigned int w, unsigned int h,
                        unsigned int rgb565);
void k210_lcd_set_area(unsigned int x1, unsigned int y1,
                       unsigned int x2, unsigned int y2);

/* Fill with an orientation pattern (border + colored corners). */
void k210_lcd_test_pattern(int rotation);

#ifdef __cplusplus
}
#endif

#endif /* K210_LCD_H */
