/*
 * K210 ST7789 LCD driver (Maixduino)
 *
 * Wiring:
 *   CS   : FPIOA 36 -> SPI0_SS3
 *   WR   : FPIOA 39 -> SPI0_SCLK
 *   DC   : FPIOA 38 -> GPIO0 bit 7
 *   RST  : FPIOA 37 -> GPIO0 bit 6
 *   Data : K210 SPI0/DVP 8-bit data bus
 */
#include <kernel.h>
#include <sil.h>
#include "k210_spi.h"
#include "k210_lcd.h"

#define LCD_CS          3U
#define LCD_DC_GPIO    7U
#define LCD_RST_GPIO   6U
#define LCD_DC_PIN     38U
#define LCD_RST_PIN    37U

#define K210_FPIOA_BASE   0x502B0000UL
#define K210_GPIO_BASE    0x50200000UL
#define GPIO_DATA_OUT     0x00UL
#define GPIO_DIRECTION    0x04UL

/*
 * FPIOA GPIO0 function configuration: ch_sel = FUNC_GPIO0 + ch,
 * ds = 0xF, oe_en = 1, ie_en = 1, st = 1.
 */
#define FPIOA_GPIO0_CFG(ch) \
    ((uint32_t)(56U + (ch)) | (0xFUL << 8) | (1UL << 12) \
     | (1UL << 20) | (1UL << 23))

#define ST7789_SWRESET  0x01U
#define ST7789_SLPOUT   0x11U
#define ST7789_DISPON   0x29U
#define ST7789_CASET    0x2AU
#define ST7789_RASET    0x2BU
#define ST7789_RAMWR    0x2CU
#define ST7789_MADCTL   0x36U
#define ST7789_COLMOD   0x3AU

static int lcd_initialized;
static unsigned int lcd_color_index;
static unsigned int lcd_width = 320U;
static unsigned int lcd_height = 240U;

/*
 * MADCTL values and dimensions:
 *   0: landscape 320x240 (MV|MY)
 *   1: portrait  240x320 (native)
 *   2: landscape mirrored
 *   3: portrait mirrored
 */
static const unsigned char lcd_madctl[4] = {0xA0U, 0x00U, 0x60U, 0xC0U};
static const unsigned int lcd_rot_width[4]  = {320U, 240U, 320U, 240U};
static const unsigned int lcd_rot_height[4] = {240U, 320U, 240U, 320U};

static void
lcd_gpio_set(unsigned int ch, int value)
{
    uint32_t bit = 1UL << ch;
    uint32_t reg = sil_rew_mem((uint32_t *)(K210_GPIO_BASE + GPIO_DATA_OUT));

    if (value) {
        reg |= bit;
    }
    else {
        reg &= ~bit;
    }
    sil_wrw_mem((uint32_t *)(K210_GPIO_BASE + GPIO_DATA_OUT), reg);
}

static void
lcd_gpio_init(unsigned int pin, unsigned int ch)
{
    sil_wrw_mem((uint32_t *)(K210_FPIOA_BASE + (pin * 4UL)),
                FPIOA_GPIO0_CFG(ch));
    sil_wrw_mem((uint32_t *)(K210_GPIO_BASE + GPIO_DIRECTION),
                sil_rew_mem((uint32_t *)(K210_GPIO_BASE + GPIO_DIRECTION))
                | (1UL << ch));
}

static void
lcd_dc(int data)
{
    lcd_gpio_set(LCD_DC_GPIO, data ? 1 : 0);
}

static void
lcd_cmd(unsigned char cmd)
{
    /* Set D/C before CS, matching the ASP/SDK sequence. */
    lcd_dc(0);
    k210_spi_dma_write8(&cmd, 1U, LCD_CS);
}

static void
lcd_data8(unsigned char data)
{
    lcd_dc(1);
    k210_spi_dma_write8(&data, 1U, LCD_CS);
}

static void
lcd_data(const unsigned char *buf, unsigned int len)
{
    lcd_dc(1);
    k210_spi_dma_write8(buf, len, LCD_CS);
}

void
k210_lcd_set_rotation(int rotation)
{
    if (rotation < 0 || rotation > 3) {
        return;
    }
    lcd_cmd(ST7789_MADCTL);
    lcd_data8(lcd_madctl[rotation]);
    lcd_width  = lcd_rot_width[rotation];
    lcd_height = lcd_rot_height[rotation];
}

void
k210_lcd_set_area(unsigned int x1, unsigned int y1,
                  unsigned int x2, unsigned int y2)
{
    unsigned char data[4];

    data[0] = (unsigned char)(x1 >> 8);
    data[1] = (unsigned char)x1;
    data[2] = (unsigned char)(x2 >> 8);
    data[3] = (unsigned char)x2;
    lcd_cmd(ST7789_CASET);
    lcd_data(data, 4U);

    data[0] = (unsigned char)(y1 >> 8);
    data[1] = (unsigned char)y1;
    data[2] = (unsigned char)(y2 >> 8);
    data[3] = (unsigned char)y2;
    lcd_cmd(ST7789_RASET);
    lcd_data(data, 4U);

    lcd_cmd(ST7789_RAMWR);
}

void
k210_lcd_fill(unsigned int rgb565)
{
    uint32_t color32 = ((uint32_t)rgb565 << 16) | (uint32_t)rgb565;

    /* Address window and RAMWR command are 8-bit transfers. */
    k210_lcd_set_area(0U, 0U, lcd_width - 1U, lcd_height - 1U);

    /*
     * Pixel data uses the SDK's 32-bit mode: two RGB565 pixels per
     * transfer, AddrLength=32, InstLength=0, via SPI TX DMA.
     */
    lcd_dc(1);
    k210_spi_dma_fill32(color32, (lcd_width * lcd_height) / 2U, LCD_CS);

    /* Restore 8-bit command/data mode. */
    k210_spi_set_mode(1);
}

void
k210_lcd_fill_rect(unsigned int x, unsigned int y,
                   unsigned int w, unsigned int h, unsigned int rgb565)
{
    uint32_t color32 = ((uint32_t)rgb565 << 16) | (uint32_t)rgb565;
    unsigned int pixels;

    if (w == 0U || h == 0U || x >= lcd_width || y >= lcd_height) {
        return;
    }
    if (x + w > lcd_width) {
        w = lcd_width - x;
    }
    if (y + h > lcd_height) {
        h = lcd_height - y;
    }

    pixels = w * h;
    k210_lcd_set_area(x, y, x + w - 1U, y + h - 1U);
    lcd_dc(1);
    /* An odd final pixel is left unwritten (all callers use even sizes). */
    k210_spi_dma_fill32(color32, pixels / 2U, LCD_CS);
    k210_spi_set_mode(1);
}

void
k210_lcd_test_pattern(int rotation)
{
    unsigned int w;
    unsigned int h;
    unsigned int cx;
    unsigned int cy;

    k210_lcd_init();
    k210_lcd_set_rotation(rotation);
    w = lcd_width;
    h = lcd_height;
    cx = w / 2U;
    cy = h / 2U;

    k210_lcd_fill(0x0000U);

    /* White border. */
    k210_lcd_fill_rect(0U, 0U, w, 4U, 0xFFFFU);
    k210_lcd_fill_rect(0U, h - 4U, w, 4U, 0xFFFFU);
    k210_lcd_fill_rect(0U, 0U, 4U, h, 0xFFFFU);
    k210_lcd_fill_rect(w - 4U, 0U, 4U, h, 0xFFFFU);

    /*
     * Corner colors identify the orientation:
     * top-left red, top-right green, bottom-left blue, bottom-right yellow.
     */
    k210_lcd_fill_rect(8U, 8U, 24U, 24U, 0xF800U);
    k210_lcd_fill_rect(w - 32U, 8U, 24U, 24U, 0x07E0U);
    k210_lcd_fill_rect(8U, h - 32U, 24U, 24U, 0x001FU);
    k210_lcd_fill_rect(w - 32U, h - 32U, 24U, 24U, 0xFFE0U);

    /*
     * Large mode letter: L for landscape (rotations 0/2),
     * P for portrait (rotations 1/3).
     */
    if (rotation == K210_LCD_ROT_LANDSCAPE
            || rotation == K210_LCD_ROT_LANDSCAPE_FLIP) {
        /* L */
        k210_lcd_fill_rect(cx - 35U, cy - 50U, 16U, 100U, 0xFFE0U);
        k210_lcd_fill_rect(cx - 35U, cy + 34U, 70U, 16U, 0xFFE0U);
    }
    else {
        /* P */
        k210_lcd_fill_rect(cx - 35U, cy - 50U, 16U, 100U, 0xFFE0U);
        k210_lcd_fill_rect(cx - 35U, cy - 50U, 70U, 16U, 0xFFE0U);
        k210_lcd_fill_rect(cx - 35U, cy - 14U, 70U, 16U, 0xFFE0U);
        k210_lcd_fill_rect(cx + 19U, cy - 50U, 16U, 52U, 0xFFE0U);
    }
}

void
k210_lcd_init(void)
{
    if (lcd_initialized) {
        return;
    }
    lcd_initialized = 1;

    /*
     * LCD DC/RST use GPIO0.  GPIO is under APB0 and has its own
     * peripheral clock gate; enable both explicitly (the SPI init only
     * enables APB2/SPI0/FPIOA).
     */
    sil_wrw_mem((uint32_t *)(0x50440000UL + 0x28UL),
                sil_rew_mem((uint32_t *)(0x50440000UL + 0x28UL))
                | (1UL << 3));                   /* APB0 */
    sil_wrw_mem((uint32_t *)(0x50440000UL + 0x2CUL),
                sil_rew_mem((uint32_t *)(0x50440000UL + 0x2CUL))
                | (1UL << 5) | (1UL << 20));      /* GPIO, FPIOA */

    k210_spi_init();
    k210_spi_set_mode(1);
    k210_spi_set_baud(100U);      /* about 3.9 MHz */

    lcd_gpio_init(LCD_DC_PIN, LCD_DC_GPIO);
    lcd_gpio_init(LCD_RST_PIN, LCD_RST_GPIO);

    lcd_gpio_set(LCD_RST_GPIO, 0);
    dly_tsk(10);
    lcd_gpio_set(LCD_RST_GPIO, 1);
    dly_tsk(120);

    lcd_cmd(ST7789_SWRESET);
    dly_tsk(120);
    lcd_cmd(ST7789_SLPOUT);
    dly_tsk(120);

    lcd_cmd(ST7789_COLMOD);
    lcd_data8(0x55);              /* 16-bit RGB565 */

    lcd_cmd(ST7789_MADCTL);
    lcd_data8(0xA0);              /* DIR_YX_RLDU */

    lcd_cmd(ST7789_DISPON);
    dly_tsk(20);
}

int
k210_lcd_test(void)
{
    static const unsigned int colors[] = {
        0xF800U, 0x07E0U, 0x001FU, 0xFFFFU, 0x0000U
    };
    unsigned int color;

    k210_lcd_init();
    color = colors[lcd_color_index];
    lcd_color_index = (lcd_color_index + 1U)
                      % (sizeof(colors) / sizeof(colors[0]));
    k210_lcd_fill(color);
    return (int)color;
}
