/*
 * BME280 driver (I2C)
 *
 * Integer compensation formulas from the Bosch BME280 datasheet.
 */
#include <stdint.h>
#include <kernel.h>
#include "k210_i2c.h"
#include "k210_bme280.h"

#define BME280_ADDR_PRIMARY    0x76U
#define BME280_ADDR_SECONDARY  0x77U

#define BME280_REG_ID          0xD0U
#define BME280_REG_RESET       0xE0U
#define BME280_REG_CTRL_HUM    0xF2U
#define BME280_REG_STATUS      0xF3U
#define BME280_REG_CTRL_MEAS   0xF4U
#define BME280_REG_CONFIG      0xF5U
#define BME280_REG_DATA        0xF7U

static int bme_initialized;
static int bme_is_bme280;
static unsigned char bme_addr;

static uint16_t dig_T1;
static int16_t  dig_T2, dig_T3;
static uint16_t dig_P1;
static int16_t  dig_P2, dig_P3, dig_P4, dig_P5, dig_P6, dig_P7, dig_P8, dig_P9;
static uint8_t  dig_H1;
static int16_t  dig_H2;
static uint8_t  dig_H3;
static int16_t  dig_H4, dig_H5;
static int8_t   dig_H6;

static int32_t t_fine;

static int16_t
s16(const unsigned char *p)
{
    return (int16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static int
bme_read_calibration(void)
{
    unsigned char b[26];
    unsigned char h[7];

    if (k210_i2c_read_regs(bme_addr, 0x88U, b, sizeof(b)) != 0) {
        return -1;
    }
    dig_T1 = (uint16_t)b[0] | ((uint16_t)b[1] << 8);
    dig_T2 = s16(&b[2]);
    dig_T3 = s16(&b[4]);
    dig_P1 = (uint16_t)b[6] | ((uint16_t)b[7] << 8);
    dig_P2 = s16(&b[8]);
    dig_P3 = s16(&b[10]);
    dig_P4 = s16(&b[12]);
    dig_P5 = s16(&b[14]);
    dig_P6 = s16(&b[16]);
    dig_P7 = s16(&b[18]);
    dig_P8 = s16(&b[20]);
    dig_P9 = s16(&b[22]);
    dig_H1 = b[25];

    if (k210_i2c_read_regs(bme_addr, 0xE1U, h, sizeof(h)) != 0) {
        return -1;
    }
    dig_H2 = s16(&h[0]);
    dig_H3 = h[2];
    dig_H4 = (int16_t)(((int16_t)(int8_t)h[3] << 4) | (h[4] & 0x0FU));
    dig_H5 = (int16_t)(((int16_t)(int8_t)h[5] << 4) | (h[4] >> 4));
    dig_H6 = (int8_t)h[6];
    return 0;
}

int
k210_bme280_init(void)
{
    unsigned char id = 0U;
    unsigned char cfg;

    if (bme_initialized) {
        return 0;
    }
    if (k210_i2c_read_regs(BME280_ADDR_PRIMARY, BME280_REG_ID, &id, 1U) == 0
            && (id == 0x60U || id == 0x58U)) {
        bme_addr = BME280_ADDR_PRIMARY;
    }
    else if (k210_i2c_read_regs(BME280_ADDR_SECONDARY, BME280_REG_ID, &id, 1U) == 0
             && (id == 0x60U || id == 0x58U)) {
        bme_addr = BME280_ADDR_SECONDARY;
    }
    else {
        return -1;
    }

    bme_is_bme280 = (id == 0x60U);
    if (bme_read_calibration() != 0) {
        return -2;
    }

    if (bme_is_bme280) {
        cfg = 0x01U;              /* humidity oversampling x1 */
        if (k210_i2c_write_reg(bme_addr, BME280_REG_CTRL_HUM, &cfg, 1U) != 0) {
            return -3;
        }
    }
    cfg = 0x27U;                  /* temp x1, press x1, normal mode */
    if (k210_i2c_write_reg(bme_addr, BME280_REG_CTRL_MEAS, &cfg, 1U) != 0) {
        return -3;
    }
    cfg = 0x00U;
    if (k210_i2c_write_reg(bme_addr, BME280_REG_CONFIG, &cfg, 1U) != 0) {
        return -3;
    }
    dly_tsk(10);

    bme_initialized = 1;
    return 0;
}

static int32_t
bme280_compensate_pressure(int32_t adc_P)
{
    int64_t var1, var2, var3, var4;

    var1 = ((int64_t)t_fine) - 128000;
    var2 = var1 * var1 * (int64_t)dig_P6;
    var2 = var2 + ((var1 * (int64_t)dig_P5) * 131072);
    var2 = var2 + ((int64_t)dig_P4 * 34359738368LL);
    var1 = ((var1 * var1 * (int64_t)dig_P3) / 256)
           + (var1 * (int64_t)dig_P2 * 4096);
    var3 = (int64_t)140737488355328LL;
    var1 = (var3 + var1) * (int64_t)dig_P1 / 8589934592LL;
    if (var1 == 0) {
        return 0;
    }

    var4 = 1048576 - adc_P;
    var4 = (((var4 * 2147483648LL) - var2) * 3125) / var1;
    var1 = ((int64_t)dig_P9 * (var4 / 8192) * (var4 / 8192)) / 33554432LL;
    var2 = ((int64_t)dig_P8 * var4) / 524288LL;
    var4 = ((var4 + var1 + var2) / 256) + ((int64_t)dig_P7 * 16);

    return (int32_t)(var4 / 256);
}

static int32_t
bme280_compensate_humidity(int32_t adc_H)
{
    int32_t var1, var2, var3, var4, var5;
    int32_t h;

    var1 = t_fine - 76800;
    var2 = adc_H * 16384;
    var3 = (int32_t)dig_H4 * 1048576;
    var4 = (int32_t)dig_H5 * var1;
    var5 = (((var2 - var3) - var4) + 16384) / 32768;
    var2 = (var1 * (int32_t)dig_H6) / 1024;
    var3 = (var1 * (int32_t)dig_H3) / 2048;
    var4 = ((var2 * (var3 + 32768)) / 1024) + 2097152;
    var2 = ((var4 * (int32_t)dig_H2) + 8192) / 16384;
    var3 = var5 * var2;
    var4 = ((var3 / 32768) * (var3 / 32768)) / 128;
    var5 = var3 - ((var4 * (int32_t)dig_H1) / 16);
    if (var5 < 0) {
        var5 = 0;
    }
    if (var5 > 419430400) {
        var5 = 419430400;
    }

    /* (var5 / 4096) is in 1/1024 %RH units; convert to 0.01 %RH. */
    h = var5 / 4096;
    return ((h * 100) + 512) / 1024;
}

int
k210_bme280_read(K210_BME280_DATA *out)
{
    unsigned char d[8];
    int32_t adc_T, adc_P, adc_H;
    int32_t temp;
    int32_t var1, var2;

    if (out == 0) {
        return -1;
    }
    if (!bme_initialized) {
        int ercd = k210_bme280_init();
        if (ercd != 0) {
            return ercd;
        }
    }

    if (k210_i2c_read_regs(bme_addr, BME280_REG_DATA, d, sizeof(d)) != 0) {
        return -4;
    }

    adc_P = ((int32_t)d[0] << 12) | ((int32_t)d[1] << 4) | (d[2] >> 4);
    adc_T = ((int32_t)d[3] << 12) | ((int32_t)d[4] << 4) | (d[5] >> 4);
    adc_H = ((int32_t)d[6] << 8) | (int32_t)d[7];

    var1 = ((((adc_T >> 3) - ((int32_t)dig_T1 << 1)))
            * (int32_t)dig_T2) >> 11;
    var2 = (((((adc_T >> 4) - (int32_t)dig_T1)
               * ((adc_T >> 4) - (int32_t)dig_T1)) >> 12)
            * (int32_t)dig_T3) >> 14;
    t_fine = var1 + var2;
    temp = (t_fine * 5 + 128) >> 8;

    out->temp_c_x100 = (int)temp;
    out->press_pa = (int)bme280_compensate_pressure(adc_P);

    if (!bme_is_bme280) {
        out->hum_x100 = 0;
        return 0;
    }

    out->hum_x100 = (int)bme280_compensate_humidity(adc_H);
    return 0;
}
