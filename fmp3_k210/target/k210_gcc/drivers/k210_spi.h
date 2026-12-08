/*
 * K210 SPI0 low-level driver (polled, 8-bit, mode 0)
 */
#ifndef K210_SPI_H
#define K210_SPI_H

#ifdef __cplusplus
extern "C" {
#endif

#define K210_SPI_CS_SD     0U
#define K210_SPI_CS_LCD    3U

void k210_spi_init(void);
void k210_spi_set_mode(int lcd);
void k210_spi_set_format(unsigned int data_bits, unsigned int inst_bits,
                         unsigned int addr_bits);
void k210_spi_write32_repeat(unsigned int value, unsigned int count);
void k210_spi_dma_write8(const unsigned char *buf, unsigned int len,
                         unsigned int cs);
void k210_spi_dma_fill32(unsigned int value, unsigned int count,
                         unsigned int cs);
void k210_dma_init_shared(void);
void k210_spi_set_baud(unsigned int baudr);
void k210_spi_select(unsigned int cs);
void k210_spi_deselect(void);
unsigned char k210_spi_xfer(unsigned char data);
void k210_spi_write(const unsigned char *buf, unsigned int len);

#ifdef __cplusplus
}
#endif

#endif /* K210_SPI_H */
