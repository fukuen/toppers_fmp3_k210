/*
 * K210 hardware I2C1 master for Maixduino (SCL=IO30, SDA=IO31)
 */
#ifndef K210_I2C_H
#define K210_I2C_H

#ifdef __cplusplus
extern "C" {
#endif

void k210_i2c_init(void);
void k210_i2c_set_pins(unsigned int scl_pin, unsigned int scl_ch,
                       unsigned int sda_pin, unsigned int sda_ch);
int  k210_i2c_write_reg(unsigned char addr, unsigned char reg,
                        const unsigned char *data, unsigned int len);
int  k210_i2c_read_regs(unsigned char addr, unsigned char reg,
                        unsigned char *buf, unsigned int len);
int  k210_i2c_probe(unsigned char addr);
int  k210_i2c_scan(unsigned char *found, int max);
void k210_i2c_lines(int *sda, int *scl);

#ifdef __cplusplus
}
#endif

#endif /* K210_I2C_H */
