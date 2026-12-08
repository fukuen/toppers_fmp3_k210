/*
 * K210 hardware I2C1 master for Maixduino (SCL=IO30, SDA=IO31)
 *
 * This drives the on-chip DesignWare I2C controller at 0x50290000,
 * the same controller path used by the Arduino Wire library on this
 * board.  Transfers are polled (no interrupts, no DMA).
 */
#include <stdint.h>
#include <sil.h>
#include "k210_i2c.h"

#define K210_I2C1_BASE      0x50290000UL
#define K210_SYSCTL_BASE    0x50440000UL
#define K210_FPIOA_BASE     0x502B0000UL

/* SYSCTL registers */
#define SYSCTL_CLKEN_CENT   0x28UL
#define SYSCTL_CLKEN_PERI   0x2CUL
#define SYSCTL_CLK_TH5      0x4CUL

#define CLKEN_CENT_APB0     (1UL << 3)
#define CLKEN_PERI_I2C1     (1UL << 14)
#define CLKEN_PERI_FPIOA    (1UL << 20)

/* FPIOA function numbers */
#define FPIOA_FUNC_I2C1_SCLK  128UL
#define FPIOA_FUNC_I2C1_SDA   129UL

/*
 * FPIOA pad configuration for I2C:
 *   oe_en=1, pu=1, sl=1, ie_en=1, st=1  (same as the SDK table)
 */
#define FPIOA_I2C_CFG(func) \
    ((func) | (1UL << 12) | (1UL << 16) | (1UL << 19) \
     | (1UL << 20) | (1UL << 23))

/* DesignWare I2C register offsets */
#define IC_CON              0x00UL
#define IC_TAR              0x04UL
#define IC_DATA_CMD         0x10UL
#define IC_SS_SCL_HCNT      0x14UL
#define IC_SS_SCL_LCNT      0x18UL
#define IC_INTR_MASK        0x30UL
#define IC_RX_TL            0x38UL
#define IC_TX_TL            0x3CUL
#define IC_CLR_TX_ABRT      0x54UL
#define IC_ENABLE           0x6CUL
#define IC_STATUS           0x70UL
#define IC_TXFLR            0x74UL
#define IC_RXFLR            0x78UL
#define IC_TX_ABRT_SOURCE   0x80UL
#define IC_DMA_CR           0x88UL
#define IC_FS_SPKLEN        0xA0UL

/* IC_CON bits */
#define IC_CON_MASTER        (1UL << 0)
#define IC_CON_SPEED_STD     (1UL << 1)
#define IC_CON_RESTART_EN    (1UL << 5)
#define IC_CON_SLAVE_DISABLE (1UL << 6)

/* IC_DATA_CMD bits */
#define IC_DATA_CMD_READ     (1UL << 8)

/* IC_ENABLE bits */
#define IC_ENABLE_ENABLE     (1UL << 0)

/* IC_STATUS bits */
#define IC_STATUS_ACTIVITY   (1UL << 0)
#define IC_STATUS_TFNF       (1UL << 1)
#define IC_STATUS_TFE        (1UL << 2)
#define IC_STATUS_RFNE       (1UL << 3)

/*
 * SCL high/low counts.  The I2C1 clock is PLL0 / 8 (SYSCTL threshold 3),
 * i.e. about 48.75-97.5 MHz, giving roughly 50-100 kHz SCL.
 */
#define I2C_SCL_COUNT        500UL

/* Poll iteration limit (a few tens of milliseconds at 390 MHz). */
#define I2C_SPIN_LIMIT       2000000UL

static int i2c_initialized;
static unsigned int i2c_scl_pin = 30U;
static unsigned int i2c_sda_pin = 31U;

static uint32_t
i2c_read(uint32_t off)
{
    return sil_rew_mem((uint32_t *)(K210_I2C1_BASE + off));
}

static void
i2c_write(uint32_t off, uint32_t value)
{
    sil_wrw_mem((uint32_t *)(K210_I2C1_BASE + off), value);
}

static void
fpioa_config(unsigned int pin, uint32_t cfg)
{
    sil_wrw_mem((uint32_t *)(K210_FPIOA_BASE + ((pin) * 4UL)), cfg);
}

static uint32_t
sysctl_read(uint32_t off)
{
    return sil_rew_mem((uint32_t *)(K210_SYSCTL_BASE + off));
}

static void
sysctl_write(uint32_t off, uint32_t value)
{
    sil_wrw_mem((uint32_t *)(K210_SYSCTL_BASE + off), value);
}

void
k210_i2c_set_pins(unsigned int scl_pin, unsigned int scl_ch,
                  unsigned int sda_pin, unsigned int sda_ch)
{
    (void)scl_ch;
    (void)sda_ch;

    i2c_scl_pin = scl_pin;
    i2c_sda_pin = sda_pin;

    fpioa_config(scl_pin, FPIOA_I2C_CFG(FPIOA_FUNC_I2C1_SCLK));
    fpioa_config(sda_pin, FPIOA_I2C_CFG(FPIOA_FUNC_I2C1_SDA));
}

void
k210_i2c_init(void)
{
    if (i2c_initialized) {
        return;
    }
    i2c_initialized = 1;

    /* APB0 + I2C1/FPIOA clocks, I2C1 clock = PLL0 / 8. */
    sysctl_write(SYSCTL_CLKEN_CENT,
                 sysctl_read(SYSCTL_CLKEN_CENT) | CLKEN_CENT_APB0);
    sysctl_write(SYSCTL_CLKEN_PERI,
                 sysctl_read(SYSCTL_CLKEN_PERI)
                 | CLKEN_PERI_I2C1 | CLKEN_PERI_FPIOA);
    sysctl_write(SYSCTL_CLK_TH5,
                 (sysctl_read(SYSCTL_CLK_TH5) & ~(0xFFUL << 16))
                 | (3UL << 16));

    k210_i2c_set_pins(30U, 0U, 31U, 0U);

    i2c_write(IC_ENABLE, 0U);
    i2c_write(IC_CON, IC_CON_MASTER | IC_CON_SLAVE_DISABLE
              | IC_CON_RESTART_EN | IC_CON_SPEED_STD);
    i2c_write(IC_SS_SCL_HCNT, I2C_SCL_COUNT);
    i2c_write(IC_SS_SCL_LCNT, I2C_SCL_COUNT);
    i2c_write(IC_TAR, 0U);
    i2c_write(IC_INTR_MASK, 0U);
    i2c_write(IC_RX_TL, 0U);
    i2c_write(IC_TX_TL, 0U);
    i2c_write(IC_DMA_CR, 0U);
    i2c_write(IC_FS_SPKLEN, 1U);
    i2c_write(IC_ENABLE, IC_ENABLE_ENABLE);
}

void
k210_i2c_lines(int *sda, int *scl)
{
    uint32_t scl_reg;
    uint32_t sda_reg;

    k210_i2c_init();

    /* FPIOA bit 31 is the read-only pad input value. */
    scl_reg = sil_rew_mem((uint32_t *)(K210_FPIOA_BASE
                                       + ((i2c_scl_pin) * 4UL)));
    sda_reg = sil_rew_mem((uint32_t *)(K210_FPIOA_BASE
                                       + ((i2c_sda_pin) * 4UL)));

    if (sda != 0) {
        *sda = (int)((sda_reg >> 31) & 1U);
    }
    if (scl != 0) {
        *scl = (int)((scl_reg >> 31) & 1U);
    }
}

static int
i2c_wait_idle(void)
{
    uint32_t spins = I2C_SPIN_LIMIT;

    for (;;) {
        uint32_t status = i2c_read(IC_STATUS);

        if ((status & IC_STATUS_ACTIVITY) == 0U
                && (status & IC_STATUS_TFE) != 0U) {
            return 0;
        }
        if (i2c_read(IC_TX_ABRT_SOURCE) != 0U) {
            (void)i2c_read(IC_CLR_TX_ABRT);
            return -1;
        }
        if (--spins == 0U) {
            return -1;
        }
    }
}

static int
i2c_write_prefix(unsigned char addr, const unsigned char *prefix,
                 unsigned int prefix_len, const unsigned char *buf,
                 unsigned int len)
{
    unsigned int total = prefix_len + len;
    unsigned int sent = 0U;
    unsigned int fifo_len;
    unsigned int i;

    if (total == 0U) {
        return 0;
    }

    i2c_write(IC_TAR, (uint32_t)addr);
    (void)i2c_read(IC_CLR_TX_ABRT);

    while (sent < total) {
        fifo_len = 8U - i2c_read(IC_TXFLR);
        if (fifo_len > (total - sent)) {
            fifo_len = total - sent;
        }
        for (i = 0U; i < fifo_len; i++, sent++) {
            uint32_t value;

            if (sent < prefix_len) {
                value = (uint32_t)prefix[sent];
            }
            else {
                value = (uint32_t)buf[sent - prefix_len];
            }
            i2c_write(IC_DATA_CMD, value);
        }

        if (i2c_read(IC_TX_ABRT_SOURCE) != 0U) {
            (void)i2c_read(IC_CLR_TX_ABRT);
            return -1;
        }
    }

    return i2c_wait_idle();
}

static int
i2c_write_bytes(unsigned char addr, const unsigned char *buf,
                unsigned int len)
{
    return i2c_write_prefix(addr, 0, 0U, buf, len);
}

static int
i2c_read_bytes(unsigned char addr, unsigned char *buf, unsigned int len)
{
    unsigned int remaining = len;
    unsigned int rx_left = len;
    unsigned int fifo_len;
    unsigned int i;
    uint32_t idle_spins = 0U;

    if (len == 0U) {
        return 0;
    }

    i2c_write(IC_TAR, (uint32_t)addr);
    (void)i2c_read(IC_CLR_TX_ABRT);

    while (rx_left != 0U) {
        unsigned int progress = 0U;

        if (i2c_read(IC_TX_ABRT_SOURCE) != 0U) {
            (void)i2c_read(IC_CLR_TX_ABRT);
            return -1;
        }

        fifo_len = i2c_read(IC_RXFLR);
        if (fifo_len > rx_left) {
            fifo_len = rx_left;
        }
        for (i = 0U; i < fifo_len; i++) {
            buf[i] = (unsigned char)(i2c_read(IC_DATA_CMD) & 0xFFU);
        }
        buf += fifo_len;
        rx_left -= fifo_len;
        if (fifo_len != 0U) {
            progress = 1U;
        }

        if (remaining != 0U) {
            fifo_len = 8U - i2c_read(IC_TXFLR);
            if (fifo_len > remaining) {
                fifo_len = remaining;
            }
            for (i = 0U; i < fifo_len; i++) {
                i2c_write(IC_DATA_CMD, IC_DATA_CMD_READ);
            }
            remaining -= fifo_len;
            if (fifo_len != 0U) {
                progress = 1U;
            }
        }

        if (progress != 0U) {
            idle_spins = 0U;
        }
        else if (++idle_spins > I2C_SPIN_LIMIT) {
            (void)i2c_read(IC_CLR_TX_ABRT);
            return -1;
        }
    }

    /* Wait for the STOP condition. */
    idle_spins = I2C_SPIN_LIMIT;
    while ((i2c_read(IC_STATUS) & IC_STATUS_ACTIVITY) != 0U) {
        if (i2c_read(IC_TX_ABRT_SOURCE) != 0U) {
            (void)i2c_read(IC_CLR_TX_ABRT);
            return -1;
        }
        if (--idle_spins == 0U) {
            return -1;
        }
    }

    return 0;
}

int
k210_i2c_write_reg(unsigned char addr, unsigned char reg,
                   const unsigned char *data, unsigned int len)
{
    k210_i2c_init();

    return i2c_write_prefix(addr, &reg, 1U, data, len);
}

int
k210_i2c_read_regs(unsigned char addr, unsigned char reg,
                   unsigned char *buf, unsigned int len)
{
    k210_i2c_init();

    if (i2c_write_bytes(addr, &reg, 1U) != 0) {
        return -1;
    }
    return i2c_read_bytes(addr, buf, len);
}

int
k210_i2c_probe(unsigned char addr)
{
    unsigned char dummy;

    k210_i2c_init();
    return i2c_read_bytes(addr, &dummy, 1U) == 0 ? 1 : 0;
}

int
k210_i2c_scan(unsigned char *found, int max)
{
    unsigned char addr;
    int count = 0;

    for (addr = 0x08U; addr <= 0x77U; addr++) {
        if (k210_i2c_probe(addr)) {
            if (count < max) {
                found[count] = addr;
            }
            count++;
        }
    }
    return count;
}
