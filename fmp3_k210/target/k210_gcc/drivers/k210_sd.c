/*
 * K210 SD card SPI driver (Maixduino)
 *
 * SPI1: SCLK=FPIOA 27, MOSI=28, MISO=26, CS=GPIOHS4/FPIOA 29.
 * Minimal SPI-mode initialization and CID read (no filesystem).
 */
#include <kernel.h>
#include <sil.h>
#include <t_syslog.h>
#include "k210_sd.h"

#define K210_SYSCTL_BASE    0x50440000UL
#define K210_FPIOA_BASE     0x502B0000UL
#define K210_SPI1_BASE      0x53000000UL

#define SPI_CTRLR0          0x00UL
#define SPI_SSIENR          0x08UL
#define SPI_SER             0x10UL
#define SPI_BAUDR           0x14UL
#define SPI_SR              0x28UL
#define SPI_IMR             0x2CUL
#define SPI_DMACR           0x4CUL
#define SPI_DR              0x60UL
#define SPI_SPI_CTRLR0      0xF4UL
#define SPI_ENDIAN          0x118UL

#define SPI_SR_TFNF         (1UL << 1)
#define SPI_SR_RFNE         (1UL << 3)

#define SPI_REG(off)        ((uint32_t *)(K210_SPI1_BASE + (off)))

#define SD_CS_PIN           29U
#define SD_CS_NO            3U

#define CMD0_CRC            0x95U
#define CMD8_CRC            0x87U
#define CMD_DEFAULT_CRC     0x01U

static unsigned int spi1_baudr;

static void
fpioa_spi1(unsigned int pin, uint32_t cfg)
{
    sil_wrw_mem((uint32_t *)(K210_FPIOA_BASE + pin * 4UL), cfg);
}

/* SPI1 output: ds=0xF, oe_en=1. */
#define FPIOA_SPI1_OUT(func) \
    ((uint32_t)(func) | (0xFUL << 8) | (1UL << 12))
/* SPI1 bidirectional data pin, matching the SDK table. */
#define FPIOA_SPI1_BIDIR(func) \
    ((uint32_t)(func) | (0xFUL << 8) | (1UL << 12) | (1UL << 13) \
     | (1UL << 20) | (1UL << 21) | (1UL << 23))

static void
spi1_init(unsigned int baudr)
{
    /* APB2, SPI1, FPIOA clocks; SPI1 threshold = 0. */
    sil_wrw_mem((uint32_t *)(K210_SYSCTL_BASE + 0x28UL),
                sil_rew_mem((uint32_t *)(K210_SYSCTL_BASE + 0x28UL))
                | (1UL << 3) | (1UL << 5));     /* APB0, APB2 */
    sil_wrw_mem((uint32_t *)(K210_SYSCTL_BASE + 0x2CUL),
                sil_rew_mem((uint32_t *)(K210_SYSCTL_BASE + 0x2CUL))
                | (1UL << 5) | (1UL << 7) | (1UL << 20)); /* GPIO, SPI1, FPIOA */
    sil_wrw_mem((uint32_t *)(K210_SYSCTL_BASE + 0x3CUL),
                sil_rew_mem((uint32_t *)(K210_SYSCTL_BASE + 0x3CUL))
                & ~(0xFFUL << 8));

    fpioa_spi1(27U, FPIOA_SPI1_OUT(83U));          /* SPI1_SCLK */
    fpioa_spi1(28U, FPIOA_SPI1_BIDIR(70U));        /* SPI1_D0 */
    fpioa_spi1(26U, FPIOA_SPI1_BIDIR(71U));        /* SPI1_D1 */
    fpioa_spi1(SD_CS_PIN, FPIOA_SPI1_OUT(81U));    /* SPI1_SS3 */

    sil_wrw_mem(SPI_REG(SPI_SSIENR), 0U);
    sil_wrw_mem(SPI_REG(SPI_IMR), 0U);
    sil_wrw_mem(SPI_REG(SPI_DMACR), 0U);
    sil_wrw_mem(SPI_REG(SPI_SER), 0U);
    sil_wrw_mem(SPI_REG(SPI_CTRLR0),
                (0UL << 6) | (0UL << 21) | (7UL << 16));
    sil_wrw_mem(SPI_REG(SPI_SPI_CTRLR0), 0U);
    sil_wrw_mem(SPI_REG(SPI_ENDIAN), 0U);
    sil_wrw_mem(SPI_REG(SPI_BAUDR), baudr);
    sil_wrw_mem(SPI_REG(SPI_SSIENR), 1U);
    spi1_baudr = baudr;
}

static unsigned char
spi1_xfer(unsigned char data)
{
    uint32_t timeout = 1000000UL;

    while ((sil_rew_mem(SPI_REG(SPI_SR)) & SPI_SR_TFNF) == 0U) {
        if (timeout-- == 0UL) {
            return 0xFFU;
        }
    }
    sil_wrw_mem(SPI_REG(SPI_DR), data);
    timeout = 1000000UL;
    while ((sil_rew_mem(SPI_REG(SPI_SR)) & SPI_SR_RFNE) == 0U) {
        if (timeout-- == 0UL) {
            return 0xFFU;
        }
    }
    return (unsigned char)(sil_rew_mem(SPI_REG(SPI_DR)) & 0xFFUL);
}

static void
sd_cs(int asserted)
{
    sil_wrw_mem(SPI_REG(SPI_SER),
                asserted ? (1UL << SD_CS_NO) : 0UL);
}

static unsigned char
sd_wait_r1(void)
{
    unsigned int i;
    unsigned char r;

    for (i = 0U; i < 16U; i++) {
        r = spi1_xfer(0xFFU);
        if ((r & 0x80U) == 0U) {
            return r;
        }
    }
    return 0xFFU;
}

static unsigned char
sd_cmd_r1(unsigned char cmd, uint32_t arg, unsigned char crc)
{
    unsigned char r;

    sd_cs(1);
    (void)spi1_xfer(0xFFU);
    (void)spi1_xfer(0x40U | cmd);
    (void)spi1_xfer((unsigned char)(arg >> 24));
    (void)spi1_xfer((unsigned char)(arg >> 16));
    (void)spi1_xfer((unsigned char)(arg >> 8));
    (void)spi1_xfer((unsigned char)arg);
    (void)spi1_xfer(crc);
    r = sd_wait_r1();
    sd_cs(0);
    return r;
}

static unsigned char
sd_cmd_r7(unsigned char cmd, uint32_t arg, unsigned char crc,
          unsigned char resp[4])
{
    unsigned char r;
    unsigned int i;

    sd_cs(1);
    (void)spi1_xfer(0xFFU);
    (void)spi1_xfer(0x40U | cmd);
    (void)spi1_xfer((unsigned char)(arg >> 24));
    (void)spi1_xfer((unsigned char)(arg >> 16));
    (void)spi1_xfer((unsigned char)(arg >> 8));
    (void)spi1_xfer((unsigned char)arg);
    (void)spi1_xfer(crc);
    r = sd_wait_r1();
    if (r <= 1U) {
        for (i = 0U; i < 4U; i++) {
            resp[i] = spi1_xfer(0xFFU);
        }
    }
    sd_cs(0);
    return r;
}

static int
sd_read_cid(unsigned char cid[16])
{
    unsigned char r;
    unsigned int i;
    unsigned int timeout;

    sd_cs(1);
    (void)spi1_xfer(0xFFU);
    (void)spi1_xfer(0x4AU);           /* CMD10 */
    (void)spi1_xfer(0U);
    (void)spi1_xfer(0U);
    (void)spi1_xfer(0U);
    (void)spi1_xfer(0U);
    (void)spi1_xfer(CMD_DEFAULT_CRC);
    r = sd_wait_r1();
    if (r != 0U) {
        sd_cs(0);
        return -1;
    }
    for (timeout = 0U; timeout < 1000U; timeout++) {
        r = spi1_xfer(0xFFU);
        if (r == 0xFEU) {
            break;
        }
        if ((r & 0x80U) == 0U) {
            sd_cs(0);
            return -1;
        }
    }
    if (r != 0xFEU) {
        sd_cs(0);
        return -1;
    }
    for (i = 0U; i < 16U; i++) {
        cid[i] = spi1_xfer(0xFFU);
    }
    (void)spi1_xfer(0xFFU);
    (void)spi1_xfer(0xFFU);
    sd_cs(0);
    return 0;
}

int
k210_sd_init(K210_SD_INFO *info)
{
    unsigned char r;
    unsigned char resp[4];
    unsigned int i;
    unsigned int retry;
    int type = 0;

    if (info == 0) {
        return -1;
    }
    info->type = -1;
    info->cid[0] = '\0';

    spi1_init(975U);                  /* about 400 kHz */
    syslog_0(LOG_NOTICE, "SD: SPI1 initialized");
    sd_cs(0);
    for (i = 0U; i < 10U; i++) {
        (void)spi1_xfer(0xFFU);       /* 80 clocks with CS high */
    }

    r = sd_cmd_r1(0U, 0U, CMD0_CRC);
    syslog_1(LOG_NOTICE, "SD: CMD0 r=%x", r);
    if (r != 0x01U) {
        return -1;
    }

    r = sd_cmd_r7(8U, 0x000001AAU, CMD8_CRC, resp);
    syslog_1(LOG_NOTICE, "SD: CMD8 r=%x", r);
    if (r == 0x01U && resp[3] == 0xAAU) {
        type = 1;
    }

    for (retry = 0U; retry < 1000U; retry++) {
        if (sd_cmd_r1(55U, 0U, CMD_DEFAULT_CRC) > 1U) {
            break;
        }
        r = sd_cmd_r1(41U, 0x40000000U, CMD_DEFAULT_CRC);
        if (r == 0U) {
            break;
        }
        if (r > 1U) {
            return -1;
        }
        dly_tsk(1);
    }
    syslog_1(LOG_NOTICE, "SD: ACMD41 retry=%d", retry);
    if (retry >= 1000U) {
        return -1;
    }

    sd_cmd_r7(58U, 0U, CMD_DEFAULT_CRC, resp);
    if ((resp[0] & 0x40U) != 0U) {
        type = 2;
    }

    if (sd_read_cid(info->cid) != 0) {
        syslog_0(LOG_ERROR, "SD: CID read failed");
        return -2;
    }
    syslog_0(LOG_NOTICE, "SD: CID read ok");

    for (i = 0U; i < 16U; i++) {
        static const char hex[] = "0123456789abcdef";
        info->cid_text[i * 2U] = hex[(info->cid[i] >> 4) & 0x0FU];
        info->cid_text[i * 2U + 1U] = hex[info->cid[i] & 0x0FU];
    }
    info->cid_text[32] = '\0';
    info->type = type;

    spi1_init(78U);                   /* about 5 MHz for later use */
    return 0;
}
