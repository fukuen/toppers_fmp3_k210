/*
 * K210 SPI0 low-level driver
 *
 * Pin usage on Maixduino:
 *   SPI0_SS0  : FPIOA 29 (SD card CS)
 *   SPI0_SS3  : FPIOA 36 (LCD CS)
 *   SPI0_SCLK : FPIOA 27 (SD) and 39 (LCD); both are routed to SCLK,
 *               the unselected device ignores the clock
 *   SPI0_D0   : FPIOA 28 (MOSI, shared)
 *   SPI0_D1   : FPIOA 26 (MISO, SD)
 *
 * SPI0 clock is PLL0/2 (390 MHz with the K210 boot clock).  baudr is
 * written directly, e.g. 100 -> about 3.9 MHz, 1000 -> about 390 kHz.
 */
#include <sil.h>
#include "k210_spi.h"

#define K210_SPI0_BASE      0x52000000UL
#define K210_SYSCTL_BASE    0x50440000UL
#define K210_FPIOA_BASE     0x502B0000UL
#define K210_DMAC_BASE      0x50000000UL
#define K210_SPI0_DR        0x52000060UL

#define K210_DMA_CH         3U
#define K210_DMA_WINDOW     0x100UL
#define K210_DMA_CH_BASE    (K210_DMAC_BASE + 0x100UL + K210_DMA_CH * K210_DMA_WINDOW)

#define DMAC_CFG            0x10UL
#define DMAC_CHEN           0x18UL
#define DMAC_RESET          0x58UL
#define DMAC_COM_INTCLEAR   0x38UL
#define DMAC_DMA_SEL0       0x64UL

#define DMAC_CH_SAR         0x00UL
#define DMAC_CH_DAR         0x08UL
#define DMAC_CH_BLOCK_TS    0x10UL
#define DMAC_CH_CTL         0x18UL
#define DMAC_CH_CFG         0x20UL
#define DMAC_CH_INTCLEAR    0x98UL

#define SPI_CTRLR0          0x00UL
#define SPI_SSIENR          0x08UL
#define SPI_SER             0x10UL
#define SPI_BAUDR           0x14UL
#define SPI_TXFLR           0x20UL
#define SPI_SR              0x28UL
#define SPI_IMR             0x2CUL
#define SPI_DMACR           0x4CUL
#define SPI_DR              0x60UL
#define SPI_SPI_CTRLR0      0xF4UL
#define SPI_ENDIAN          0x118UL

/* SPI status register bits. */
#define SPI_SR_TFNF         (1UL << 1)
#define SPI_SR_RFNE         (1UL << 3)

#define FPIOA_REG(pin) \
    ((uint32_t *)(K210_FPIOA_BASE + ((pin) * 4UL)))
#define SPI_REG(off) \
    ((uint32_t *)(K210_SPI0_BASE + (off)))

/* SPI output pin configuration: ds=0xF, oe_en=1. */
#define FPIOA_SPI_OUT(func) \
    ((uint32_t)(func) | (0xFUL << 8) | (1UL << 12))

/* SPI bidirectional (D0/D1) configuration, matching the SDK table. */
#define FPIOA_SPI_BIDIR(func) \
    ((uint32_t)(func) | (0xFUL << 8) | (1UL << 12) | (1UL << 13) \
     | (1UL << 20) | (1UL << 21) | (1UL << 23))

static int spi_initialized;
static int spi_tx_only;

static void
fpioa_set(unsigned int pin, uint32_t cfg)
{
    sil_wrw_mem(FPIOA_REG(pin), cfg);
}

void
k210_spi_init(void)
{
    uint32_t ctrl;

    if (spi_initialized) {
        return;
    }
    spi_initialized = 1;

    /* APB2, SPI0, and FPIOA clock gates. */
    sil_wrw_mem((uint32_t *)(K210_SYSCTL_BASE + 0x28UL),
                sil_rew_mem((uint32_t *)(K210_SYSCTL_BASE + 0x28UL))
                | (1UL << 5));                   /* APB2 */
    sil_wrw_mem((uint32_t *)(K210_SYSCTL_BASE + 0x2CUL),
                sil_rew_mem((uint32_t *)(K210_SYSCTL_BASE + 0x2CUL))
                | (1UL << 6) | (1UL << 20));      /* SPI0, FPIOA */
    /* SPI0 clock threshold = 0 -> PLL0 / 2. */
    sil_wrw_mem((uint32_t *)(K210_SYSCTL_BASE + 0x3CUL),
                sil_rew_mem((uint32_t *)(K210_SYSCTL_BASE + 0x3CUL))
                & ~0xFFUL);

    /*
     * Match the ASP Maixduino LCD setup: only SCLK and SS are routed
     * through FPIOA.  The LCD data bus is the K210 SPI0/DVP 8-bit bus,
     * whose data pads are fixed and selected by the SYSCTL MISC bit.
     */
    fpioa_set(39U, FPIOA_SPI_OUT(17U));           /* SPI0_SCLK: LCD WR */
    fpioa_set(36U, FPIOA_SPI_OUT(15U));           /* SPI0_SS3: LCD CS */

    sil_wrw_mem(SPI_REG(SPI_SSIENR), 0U);
    sil_wrw_mem(SPI_REG(SPI_IMR), 0U);
    sil_wrw_mem(SPI_REG(SPI_DMACR), 0U);
    sil_wrw_mem(SPI_REG(SPI_SER), 0U);
    ctrl = (0UL << 6) | (0UL << 21) | (7UL << 16); /* mode0, standard, 8bit */
    sil_wrw_mem(SPI_REG(SPI_CTRLR0), ctrl);
    sil_wrw_mem(SPI_REG(SPI_SPI_CTRLR0), 0U);
    sil_wrw_mem(SPI_REG(SPI_ENDIAN), 0U);
    sil_wrw_mem(SPI_REG(SPI_BAUDR), 100U);        /* about 3.9 MHz */
    sil_wrw_mem(SPI_REG(SPI_SSIENR), 0U);
}

void
k210_spi_set_mode(int lcd)
{
    k210_spi_init();
    sil_wrw_mem(SPI_REG(SPI_SSIENR), 0U);
    spi_tx_only = lcd ? 1 : 0;
    if (lcd) {
        /*
         * Match the K210 SDK LCD path: octal frame format, 8-bit
         * instruction length, address-transaction mode = frame format.
         * The Maixduino LCD uses the SPI0/DVP 8-bit data bus, so the
         * SPI0_DVP_DATA mux must be enabled as well.
         */
        sil_wrw_mem(SPI_REG(SPI_CTRLR0),
                    (0UL << 6) | (1UL << 8) | (3UL << 21) | (7UL << 16));
        sil_wrw_mem(SPI_REG(SPI_SPI_CTRLR0), 0x202UL);
        sil_wrw_mem((uint32_t *)(K210_SYSCTL_BASE + 0x54UL),
                    sil_rew_mem((uint32_t *)(K210_SYSCTL_BASE + 0x54UL))
                    | (1UL << 10));               /* SPI0 DVP data */
    }
    else {
        sil_wrw_mem(SPI_REG(SPI_CTRLR0),
                    (0UL << 6) | (0UL << 21) | (7UL << 16));
        sil_wrw_mem(SPI_REG(SPI_SPI_CTRLR0), 0U);
        sil_wrw_mem((uint32_t *)(K210_SYSCTL_BASE + 0x54UL),
                    sil_rew_mem((uint32_t *)(K210_SYSCTL_BASE + 0x54UL))
                    & ~(1UL << 10));              /* normal SPI */
    }
    sil_wrw_mem(SPI_REG(SPI_SSIENR), 0U);
}

void
k210_spi_set_format(unsigned int data_bits, unsigned int inst_bits,
                    unsigned int addr_bits)
{
    unsigned int inst_l = 0U;
    unsigned int addr_l;

    k210_spi_init();

    switch (inst_bits) {
    case 0U:  inst_l = 0U; break;
    case 4U:  inst_l = 1U; break;
    case 8U:  inst_l = 2U; break;
    case 16U: inst_l = 3U; break;
    default:  inst_l = 2U; break;
    }
    addr_l = addr_bits / 4U;

    sil_wrw_mem(SPI_REG(SPI_SSIENR), 0U);
    spi_tx_only = 1;
    sil_wrw_mem(SPI_REG(SPI_CTRLR0),
                (0UL << 6) | (1UL << 8) | (3UL << 21)
                | ((uint32_t)(data_bits - 1U) << 16));
    sil_wrw_mem(SPI_REG(SPI_SPI_CTRLR0),
                ((uint32_t)inst_l << 8) | ((uint32_t)addr_l << 2) | 2UL);
    sil_wrw_mem((uint32_t *)(K210_SYSCTL_BASE + 0x54UL),
                sil_rew_mem((uint32_t *)(K210_SYSCTL_BASE + 0x54UL))
                | (1UL << 10));               /* SPI0 DVP data */
    sil_wrw_mem(SPI_REG(SPI_SSIENR), 0U);
}

void
k210_spi_write32_repeat(unsigned int value, unsigned int count)
{
    uint32_t v = (uint32_t)value;

    while (count-- != 0U) {
        while ((sil_rew_mem(SPI_REG(SPI_SR)) & SPI_SR_TFNF) == 0U) {
            ;
        }
        sil_wrw_mem(SPI_REG(SPI_DR), v);
    }
    while ((sil_rew_mem(SPI_REG(SPI_SR)) & 0x01UL) != 0UL) {
        ;
    }
}

static int dma_initialized;
static uint32_t dma_words[8];
static uint32_t dma_fill_word;

static uint64_t
dmac_read(uintptr_t addr)
{
    return *((volatile uint64_t *)addr);
}

static void
dmac_write(uintptr_t addr, uint64_t value)
{
    *((volatile uint64_t *)addr) = value;
}

static void
k210_dma_init(void)
{
    uint32_t sel;

    if (dma_initialized) {
        return;
    }
    dma_initialized = 1;

    dmac_write(K210_DMAC_BASE + DMAC_RESET, 1ULL);
    while ((dmac_read(K210_DMAC_BASE + DMAC_RESET) & 1ULL) != 0ULL) {
        ;
    }
    dmac_write(K210_DMAC_BASE + DMAC_CFG, 0ULL);
    while (dmac_read(K210_DMAC_BASE + DMAC_CFG) != 0ULL) {
        ;
    }
    dmac_write(K210_DMAC_BASE + DMAC_COM_INTCLEAR, 0xFFFFFFFFULL);

    /* DMA channel 3 request = SSI0 TX. */
    sel = sil_rew_mem((uint32_t *)(K210_SYSCTL_BASE + DMAC_DMA_SEL0));
    sel &= ~(0x3FUL << (K210_DMA_CH * 6U));
    sel |= (1UL << (K210_DMA_CH * 6U));      /* DMA_SELECT_SSI0_TX_REQ */
    sil_wrw_mem((uint32_t *)(K210_SYSCTL_BASE + DMAC_DMA_SEL0), sel);

    dmac_write(K210_DMAC_BASE + DMAC_CFG, 1ULL);   /* dmac_en */
}

/*
 * Shared DMAC initialisation for other drivers (I2S).
 */
void
k210_dma_init_shared(void)
{
    k210_dma_init();
}

static void
k210_dma_send(const void *src, unsigned int count, int src_nochange,
              unsigned int cs)
{
    uint64_t cfg, ctl;
    uint32_t timeout;

    k210_dma_init();

    dmac_write(K210_DMA_CH_BASE + DMAC_CH_INTCLEAR, 0xFFFFFFFFULL);
    dmac_write(K210_DMA_CH_BASE + DMAC_CH_SAR, (uint64_t)(uintptr_t)src);
    dmac_write(K210_DMA_CH_BASE + DMAC_CH_DAR, K210_SPI0_DR);
    dmac_write(K210_DMA_CH_BASE + DMAC_CH_BLOCK_TS, (uint64_t)count - 1ULL);

    cfg = (1ULL << 32)           /* memory -> peripheral */
          | (1ULL << 35)         /* software source handshake */
          | ((uint64_t)K210_DMA_CH << 39)
          | ((uint64_t)K210_DMA_CH << 44)
          | (4ULL << 49);        /* priority */
    dmac_write(K210_DMA_CH_BASE + DMAC_CH_CFG, cfg);

    ctl = (1ULL << 2)            /* destination master 2 */
          | (src_nochange ? (1ULL << 4) : 0ULL)
          | (1ULL << 6)          /* destination no increment */
          | (2ULL << 8) | (2ULL << 11);  /* 32-bit */
    /*
     * A no-change source with MSIZE_4 is unreliable on the K210 DMAC
     * (occasional 0xFFFFFFFF words).  The ASP fill path uses MSIZE_1
     * for this case.
     */
    if (!src_nochange) {
        ctl |= (1ULL << 14) | (1ULL << 18);    /* burst 4 */
    }
    dmac_write(K210_DMA_CH_BASE + DMAC_CH_CTL, ctl);

    sil_wrw_mem(SPI_REG(SPI_DMACR), 0x2UL);      /* TX DMA */
    sil_wrw_mem(SPI_REG(SPI_SSIENR), 1UL);
    sil_wrw_mem(SPI_REG(SPI_SER), 1UL << cs);

    /* Enable channel 3 and its write-enable bit. */
    dmac_write(K210_DMAC_BASE + DMAC_CHEN,
               (1ULL << K210_DMA_CH)
               | (1ULL << (K210_DMA_CH + 8U)));

    timeout = 200000000UL;
    while ((dmac_read(K210_DMAC_BASE + DMAC_CHEN)
            & (1ULL << K210_DMA_CH)) != 0ULL) {
        if (timeout-- == 0UL) {
            break;
        }
    }

    /* Disable the channel explicitly. */
    dmac_write(K210_DMAC_BASE + DMAC_CHEN,
               (1ULL << (K210_DMA_CH + 8U)));

    while ((sil_rew_mem(SPI_REG(SPI_SR)) & 0x01UL) != 0UL) {
        ;
    }
    sil_wrw_mem(SPI_REG(SPI_SER), 0UL);
    sil_wrw_mem(SPI_REG(SPI_SSIENR), 0UL);
    sil_wrw_mem(SPI_REG(SPI_DMACR), 0UL);
    dmac_write(K210_DMA_CH_BASE + DMAC_CH_INTCLEAR, 0xFFFFFFFFULL);
}

void
k210_spi_dma_write8(const unsigned char *buf, unsigned int len,
                    unsigned int cs)
{
    unsigned int i;

    if (len > 8U) {
        return;
    }
    k210_spi_set_format(8U, 8U, 0U);
    for (i = 0U; i < len; i++) {
        dma_words[i] = buf[i];
    }
    k210_dma_send(dma_words, len, 0, cs);
}

void
k210_spi_dma_fill32(unsigned int value, unsigned int count,
                    unsigned int cs)
{
    k210_spi_set_format(32U, 0U, 32U);
    dma_fill_word = (uint32_t)value;
    k210_dma_send(&dma_fill_word, count, 1, cs);
}

void
k210_spi_set_baud(unsigned int baudr)
{
    k210_spi_init();
    if (baudr < 2U) {
        baudr = 2U;
    }
    sil_wrw_mem(SPI_REG(SPI_BAUDR), baudr);
}

void
k210_spi_select(unsigned int cs)
{
    k210_spi_init();
    /*
     * Match the SDK sequence: disable the SPI block, set SER, then
     * enable it again.  Leaving SSIENR set while changing SER can
     * prevent the first transfer from starting on K210.
     */
    sil_wrw_mem(SPI_REG(SPI_SSIENR), 0U);
    sil_wrw_mem(SPI_REG(SPI_SER), 1UL << cs);
    sil_wrw_mem(SPI_REG(SPI_SSIENR), 1U);
}

void
k210_spi_deselect(void)
{
    sil_wrw_mem(SPI_REG(SPI_SER), 0U);
    sil_wrw_mem(SPI_REG(SPI_SSIENR), 0U);
}

unsigned char
k210_spi_xfer(unsigned char data)
{
    while ((sil_rew_mem(SPI_REG(SPI_SR)) & SPI_SR_TFNF) == 0U) {
        ;
    }
    sil_wrw_mem(SPI_REG(SPI_DR), data);

    if (spi_tx_only) {
        /*
         * Transmit-only mode (LCD): the RX FIFO is not filled, so
         * waiting for RFNE would hang.  Wait until the shifter is no
         * longer busy instead.
         */
        while ((sil_rew_mem(SPI_REG(SPI_SR)) & 0x01UL) != 0UL) {
            ;
        }
        return 0;
    }

    while ((sil_rew_mem(SPI_REG(SPI_SR)) & SPI_SR_RFNE) == 0U) {
        ;
    }
    return (unsigned char)(sil_rew_mem(SPI_REG(SPI_DR)) & 0xFFUL);
}

void
k210_spi_write(const unsigned char *buf, unsigned int len)
{
    while (len-- != 0U) {
        (void)k210_spi_xfer(*buf++);
    }
}
