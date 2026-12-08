/*
 * BME280 sensor driver (I2C, Maixduino)
 */
#ifndef K210_BME280_H
#define K210_BME280_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int temp_c_x100;   /* 0.01 degC */
    int press_pa;      /* Pa */
    int hum_x100;      /* 0.01 %RH */
} K210_BME280_DATA;

/* Returns 0 on success, negative on failure. */
int k210_bme280_init(void);
int k210_bme280_read(K210_BME280_DATA *out);

#ifdef __cplusplus
}
#endif

#endif /* K210_BME280_H */
