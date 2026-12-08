/*
 * K210 I2S tone output
 *
 * Maixduino onboard I2S DAC:
 *   SCLK = IO35, WS = IO33, DA = IO34
 *   audio PA enable = IO2 (active high)
 *
 * I2S0 is clocked from PLL2; the SYSCTL threshold is calculated from
 * the actual PLL2 frequency for 44.1 kHz, 16-bit stereo, 32 SCLK
 * cycles per channel.  Samples are fed to the channel-0 FIFO by
 * polling TXFE; this runs on hart1 (AMP), so blocking is fine.
 */
#include <stdint.h>
#include <sil.h>
#include <t_syslog.h>
#include "k210_i2s.h"
#include "k210_gpio.h"
#include "k210_spi.h"

#define K210_I2S0_BASE      0x50250000UL
#define K210_SYSCTL_BASE    0x50440000UL
#define K210_FPIOA_BASE     0x502B0000UL

#define I2S_IER             0x000UL
#define I2S_IRER            0x004UL
#define I2S_ITER            0x008UL
#define I2S_CER             0x00CUL
#define I2S_CCR             0x010UL
#define I2S_TXFFR           0x018UL
#define I2S_CHANNEL         0x020UL
#define I2S_CH_WINDOW       0x040UL

#define I2SC_LEFT_RXTX      0x000UL
#define I2SC_RIGHT_RXTX     0x004UL
#define I2SC_TER            0x00CUL
#define I2SC_TCR            0x014UL
#define I2SC_ISR            0x018UL
#define I2SC_TFCR           0x02CUL
#define I2SC_TFF            0x034UL

#define I2SC_ISR_TXFE       0x00000010UL
#define I2SC_TOR            0x00000024UL

#define SYSCTL_PLL2         0x010UL
#define SYSCTL_PLL0         0x008UL
#define SYSCTL_PLL1         0x00CUL
#define SYSCTL_PLL_LOCK     0x018UL
#define SYSCTL_CLK_EN_CENT  0x028UL
#define SYSCTL_CLK_EN_PERI  0x02CUL
#define SYSCTL_PERI_RESET   0x034UL
#define SYSCTL_CLK_TH3      0x044UL

#define CLKEN_CENT_APB0     (1UL << 3)
#define CLKEN_PERI_I2S0     (1UL << 10)
#define RESET_I2S0          (1UL << 10)

#define FPIOA_I2S0_SCLK     88UL
#define FPIOA_I2S0_WS       89UL
#define FPIOA_I2S0_OUT_D0   94UL
#define FPIOA_CFG(func) \
    ((func) | (0xFUL << 8) | (1UL << 12))   /* ds=15, oe_en=1 */

#define I2S_SAMPLE_RATE     44100UL

#define K210_DMAC_BASE      0x50000000UL
#define K210_DMA_CH         4U
#define K210_DMA_CH_BASE    (K210_DMAC_BASE + 0x100UL + K210_DMA_CH * 0x100UL)
#define DMAC_CHEN           0x18UL
#define DMAC_CH_SAR         0x00UL
#define DMAC_CH_DAR         0x08UL
#define DMAC_CH_BLOCK_TS    0x10UL
#define DMAC_CH_CTL         0x18UL
#define DMAC_CH_CFG         0x20UL
#define DMAC_CH_INTCLEAR    0x98UL
#define SYSCTL_DMA_SEL0     0x064UL

#define I2S_TXDMA           0x1C8UL

#define TONE_MAX_SAMPLES    (I2S_SAMPLE_RATE * 1500UL / 1000UL)
#define TONE_BUF_WORDS      (TONE_MAX_SAMPLES * 2UL)

static uint32_t tone_buf[TONE_BUF_WORDS] __attribute__((aligned(16)));
static int stream_active;
static unsigned int stream_volume;
static uint32_t last_overrun;
static uint32_t last_pll2_hz;
static uint32_t last_threshold;

static const int16_t sine_table[256] = {
    0, 804, 1608, 2410, 3212, 4011, 4808, 5602,
    6393, 7179, 7962, 8739, 9512, 10278, 11039, 11793,
    12539, 13279, 14010, 14732, 15446, 16151, 16846, 17530,
    18204, 18868, 19519, 20159, 20787, 21403, 22005, 22594,
    23170, 23731, 24279, 24811, 25329, 25832, 26319, 26790,
    27245, 27683, 28105, 28510, 28898, 29268, 29621, 29956,
    30273, 30571, 30852, 31113, 31356, 31580, 31785, 31971,
    32137, 32285, 32412, 32521, 32609, 32678, 32728, 32757,
    32767, 32757, 32728, 32678, 32609, 32521, 32412, 32285,
    32137, 31971, 31785, 31580, 31356, 31113, 30852, 30571,
    30273, 29956, 29621, 29268, 28898, 28510, 28105, 27683,
    27245, 26790, 26319, 25832, 25329, 24811, 24279, 23731,
    23170, 22594, 22005, 21403, 20787, 20159, 19519, 18868,
    18204, 17530, 16846, 16151, 15446, 14732, 14010, 13279,
    12539, 11793, 11039, 10278, 9512, 8739, 7962, 7179,
    6393, 5602, 4808, 4011, 3212, 2410, 1608, 804,
    0, -804, -1608, -2410, -3212, -4011, -4808, -5602,
    -6393, -7179, -7962, -8739, -9512, -10278, -11039, -11793,
    -12539, -13279, -14010, -14732, -15446, -16151, -16846, -17530,
    -18204, -18868, -19519, -20159, -20787, -21403, -22005, -22594,
    -23170, -23731, -24279, -24811, -25329, -25832, -26319, -26790,
    -27245, -27683, -28105, -28510, -28898, -29268, -29621, -29956,
    -30273, -30571, -30852, -31113, -31356, -31580, -31785, -31971,
    -32137, -32285, -32412, -32521, -32609, -32678, -32728, -32757,
    -32767, -32757, -32728, -32678, -32609, -32521, -32412, -32285,
    -32137, -31971, -31785, -31580, -31356, -31113, -30852, -30571,
    -30273, -29956, -29621, -29268, -28898, -28510, -28105, -27683,
    -27245, -26790, -26319, -25832, -25329, -24811, -24279, -23731,
    -23170, -22594, -22005, -21403, -20787, -20159, -19519, -18868,
    -18204, -17530, -16846, -16151, -15446, -14732, -14010, -13279,
    -12539, -11793, -11039, -10278, -9512, -8739, -7962, -7179,
    -6393, -5602, -4808, -4011, -3212, -2410, -1608, -804
};

static void
i2s_write(uint32_t off, uint32_t value)
{
    sil_wrw_mem((uint32_t *)(K210_I2S0_BASE + off), value);
}

static uint32_t
i2s_read(uint32_t off)
{
    return sil_rew_mem((uint32_t *)(K210_I2S0_BASE + off));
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

static void
fpioa_set(uint32_t pin, uint32_t cfg)
{
    sil_wrw_mem((uint32_t *)(K210_FPIOA_BASE + pin * 4UL), cfg);
}

static uint32_t
pll_freq_from_reg(uint32_t pll, uint32_t fin)
{
    uint32_t nr = (pll & 0xFUL) + 1UL;
    uint32_t nf = ((pll >> 4) & 0x3FUL) + 1UL;
    uint32_t od = ((pll >> 10) & 0xFUL) + 1UL;

    return (uint32_t)(((uint64_t)fin * nf) / (nr * od));
}

static uint32_t
pll2_frequency(void)
{
    uint32_t pll2 = sysctl_read(SYSCTL_PLL2);
    uint32_t select = (pll2 >> 26) & 0x3UL;
    uint32_t fin;

    switch (select) {
    case 0:
        fin = 26000000UL;                     /* IN0 */
        break;
    case 1:
        fin = pll_freq_from_reg(sysctl_read(SYSCTL_PLL0), 26000000UL);
        break;
    case 2:
        fin = pll_freq_from_reg(sysctl_read(SYSCTL_PLL1), 26000000UL);
        break;
    default:
        fin = 26000000UL;
        break;
    }
    return pll_freq_from_reg(pll2, fin);
}

/*
 * Configure PLL2 for audio.
 *
 *   44100 Hz: 26 MHz * 26 / 15 = 45.066 MHz
 *   48000 Hz: 26 MHz * 17 / 9  = 49.111 MHz
 *
 * The FMP3 port does not otherwise use PLL2 (the KPU is unused).
 */
static void
pll2_configure_audio(unsigned int sample_rate)
{
    uint32_t reg;
    uint32_t spins = 0U;
    uint32_t nf;
    uint32_t od;

    if (sample_rate == 48000U) {
        nf = 17U;
        od = 9U;
    }
    else {
        nf = 26U;
        od = 15U;
    }

    /*
     * Follow the known-good ASP sequence:
     * output off -> power down -> set dividers -> power on ->
     * reset pulse -> wait for lock -> output on.
     */
    reg = sysctl_read(SYSCTL_PLL2);
    reg &= ~(1UL << 25);              /* output enable off */
    sysctl_write(SYSCTL_PLL2, reg);
    reg &= ~(1UL << 21);              /* power down */
    sysctl_write(SYSCTL_PLL2, reg);

    reg &= ~(0xFUL | (0x3FUL << 4) | (0xFUL << 10) | (0x3FUL << 14));
    reg &= ~(0x3UL << 26);            /* input = IN0 (26 MHz) */
    reg |= (nf - 1UL) << 4;           /* nf */
    reg |= (od - 1UL) << 10;          /* od */
    reg |= (nf - 1UL) << 14;          /* bwadj */
    sysctl_write(SYSCTL_PLL2, reg);

    reg |= (1UL << 21);               /* power on */
    sysctl_write(SYSCTL_PLL2, reg);
    for (volatile uint32_t i = 0U; i < 1000U; i++) {
        __asm__ volatile("nop");
    }

    reg &= ~(1UL << 20);              /* reset release */
    sysctl_write(SYSCTL_PLL2, reg);
    reg |= (1UL << 20);               /* reset assert */
    sysctl_write(SYSCTL_PLL2, reg);
    for (volatile uint32_t i = 0U; i < 1000U; i++) {
        __asm__ volatile("nop");
    }
    reg &= ~(1UL << 20);              /* reset release */
    sysctl_write(SYSCTL_PLL2, reg);

    /* Wait for PLL2 lock (bit 16). */
    while (((sysctl_read(SYSCTL_PLL_LOCK) >> 16) & 1U) == 0U) {
        sysctl_write(SYSCTL_PLL_LOCK,
                     sysctl_read(SYSCTL_PLL_LOCK) | (1UL << 18));
        if (++spins > 1000000U) {
            break;
        }
    }

    reg |= (1UL << 25);               /* output enable on */
    sysctl_write(SYSCTL_PLL2, reg);
    for (volatile uint32_t i = 0U; i < 1000U; i++) {
        __asm__ volatile("nop");
    }
}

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
i2s_dma_init(void)
{
    uint32_t sel;

    k210_dma_init_shared();
    sel = sysctl_read(SYSCTL_DMA_SEL0);
    sel &= ~(0x3FUL << (K210_DMA_CH * 6U));
    sel |= (25UL << (K210_DMA_CH * 6U));      /* I2S0 TX request */
    sysctl_write(SYSCTL_DMA_SEL0, sel);
}

static void
i2s_dma_config(const uint32_t *buf, uint32_t count)
{
    uint64_t cfg;
    uint64_t ctl;

    dmac_write(K210_DMA_CH_BASE + DMAC_CH_INTCLEAR, 0xFFFFFFFFULL);
    dmac_write(K210_DMA_CH_BASE + DMAC_CH_SAR,
               (uint64_t)(uintptr_t)buf);
    dmac_write(K210_DMA_CH_BASE + DMAC_CH_DAR,
               (uint64_t)(K210_I2S0_BASE + I2S_TXDMA));
    dmac_write(K210_DMA_CH_BASE + DMAC_CH_BLOCK_TS,
               (uint64_t)count - 1ULL);

    cfg = (1ULL << 32)           /* memory -> peripheral */
          | (1ULL << 35)         /* software source handshake */
          | ((uint64_t)K210_DMA_CH << 39)
          | ((uint64_t)K210_DMA_CH << 44)
          | (4ULL << 49);        /* priority */
    dmac_write(K210_DMA_CH_BASE + DMAC_CH_CFG, cfg);

    ctl = (1ULL << 2)            /* destination master 2 */
          | (1ULL << 6)          /* destination no increment */
          | (2ULL << 8) | (2ULL << 11);  /* 32-bit */
    dmac_write(K210_DMA_CH_BASE + DMAC_CH_CTL, ctl);
}

static void
i2s_dma_start(void)
{
    dmac_write(K210_DMAC_BASE + DMAC_CHEN,
               (1ULL << K210_DMA_CH)
               | (1ULL << (K210_DMA_CH + 8U)));
}

static int
i2s_dma_busy(void)
{
    return (dmac_read(K210_DMAC_BASE + DMAC_CHEN)
            & (1ULL << K210_DMA_CH)) != 0ULL;
}

static void
i2s_dma_stop(void)
{
    dmac_write(K210_DMAC_BASE + DMAC_CHEN,
               1ULL << (K210_DMA_CH + 8U));
    dmac_write(K210_DMA_CH_BASE + DMAC_CH_INTCLEAR, 0xFFFFFFFFULL);
}

static int
i2s_dma_send(const uint32_t *buf, uint32_t count)
{
    uint32_t timeout;

    i2s_dma_config(buf, count);
    i2s_dma_start();

    /*
     * The 1.5 s tone takes about 1.5 s at 44.1 kHz.  Allow a
     * generous margin so the channel is not disabled mid-transfer.
     */
    timeout = 500000000UL;
    while (i2s_dma_busy()) {
        if (--timeout == 0UL) {
            break;
        }
    }

    i2s_dma_stop();
    return timeout != 0UL ? 0 : -1;
}

static void
i2s_hw_init(unsigned int sample_rate)
{
    uint32_t pll2;
    uint32_t denominator;
    uint32_t threshold;

    if (sample_rate != 48000U) {
        sample_rate = I2S_SAMPLE_RATE;
    }

    /* APB0 and I2S0 clocks, then reset the block. */
    sysctl_write(SYSCTL_CLK_EN_CENT,
                 sysctl_read(SYSCTL_CLK_EN_CENT) | CLKEN_CENT_APB0);
    sysctl_write(SYSCTL_CLK_EN_PERI,
                 sysctl_read(SYSCTL_CLK_EN_PERI) | CLKEN_PERI_I2S0);
    sysctl_write(SYSCTL_PERI_RESET,
                 sysctl_read(SYSCTL_PERI_RESET) | RESET_I2S0);
    for (volatile uint32_t i = 0U; i < 1000U; i++) {
        __asm__ volatile("nop");
    }
    sysctl_write(SYSCTL_PERI_RESET,
                 sysctl_read(SYSCTL_PERI_RESET) & ~RESET_I2S0);

    i2s_dma_init();

    /* I2S0 pins. */
    fpioa_set(35U, FPIOA_CFG(FPIOA_I2S0_SCLK));
    fpioa_set(33U, FPIOA_CFG(FPIOA_I2S0_WS));
    fpioa_set(34U, FPIOA_CFG(FPIOA_I2S0_OUT_D0));

    i2s_write(I2S_IER, 1U);
    i2s_write(I2S_IRER, 0U);
    i2s_write(I2S_ITER, 0U);
    i2s_write(I2S_CER, 0U);
    i2s_write(I2S_TXFFR, 1U);

    /* 32 SCLK cycles per channel, RIGHT_JUSTIFYING_MODE for the
     * PT8211, no clock gating, TX DMA request enabled.  Each
     * 32-bit DMA word carries one channel sample in its lower
     * 16 bits; the upper 16 bits are zero padding. */
    i2s_write(I2S_CCR, (2UL << 3) | (2UL << 5) | (1UL << 8));

    /* Channel 0: 16-bit samples, TX FIFO trigger level 16. */
    i2s_write(I2S_CHANNEL + I2SC_TER, 0U);
    i2s_write(I2S_CHANNEL + I2SC_TFF, 1U);
    i2s_write(I2S_CHANNEL + I2SC_TCR, 2U);
    i2s_write(I2S_CHANNEL + I2SC_TFCR, 15U);
    i2s_write(I2S_CHANNEL + I2SC_TER, 1U);

    /*
     * I2S clock = PLL2 / ((threshold + 1) * 2)
     * LRCLK    = I2S clock / (2 * 32)
     */
    pll2_configure_audio(sample_rate);
    pll2 = pll2_frequency();
    /*
     * The K210 I2S0 frame clock is PLL2 / ((threshold + 1) * 128)
     * for the 32-SCLK frame used by the PT8211.  This matches the
     * Kendryte SDK i2s_set_sample_rate() formula.
     */
    denominator = sample_rate * 128UL;
    threshold = (pll2 + denominator / 2UL) / denominator;
    if (threshold > 0U) {
        threshold--;
    }
    if (threshold > 0xFFFFUL) {
        threshold = 0xFFFFUL;
    }
    sysctl_write(SYSCTL_CLK_TH3,
                 (sysctl_read(SYSCTL_CLK_TH3) & ~0xFFFFUL) | threshold);
    last_pll2_hz = pll2;
    last_threshold = threshold;

    i2s_write(I2S_CER, 1U);
    i2s_write(I2S_ITER, 1U);
}

static void
audio_pa(int on)
{
    k210_gpio_init();
    k210_gpiohs_config_pin(2U, 4U, 1, 0);
    k210_gpiohs_write(4U, on ? 1 : 0);
}

int
k210_i2s_play_tone(unsigned int freq_hz, unsigned int amplitude,
                   unsigned int duration_ms)
{
    uint32_t samples;
    uint32_t phase = 0U;
    uint32_t phase_inc;
    int dma_result;

    if (stream_active) {
        return -1;
    }
    if (freq_hz < 50U) {
        freq_hz = 50U;
    }
    if (amplitude > 8000U) {
        amplitude = 8000U;
    }
    if (duration_ms == 0U) {
        duration_ms = 1000U;
    }
    if (duration_ms > 1500U) {
        duration_ms = 1500U;
    }

    samples = (I2S_SAMPLE_RATE * duration_ms) / 1000U;
    phase_inc = (uint32_t)(((uint64_t)freq_hz * 256ULL * 65536ULL)
                           / I2S_SAMPLE_RATE);

    for (uint32_t i = 0U; i < samples; i++) {
        uint32_t idx;
        uint32_t frac;
        int32_t s0;
        int32_t s1;
        int32_t interp;
        int32_t sample;
        uint16_t s16;

        idx = (phase >> 16) & 0xFFU;
        frac = (phase >> 8) & 0xFFU;
        s0 = sine_table[idx];
        s1 = sine_table[(idx + 1U) & 0xFFU];
        interp = s0 + ((s1 - s0) * (int32_t)frac) / 256;
        sample = (interp * (int32_t)amplitude) / 32767;
        phase += phase_inc;
        s16 = (uint16_t)(int16_t)sample;
        /* Each 32-bit DMA word is one channel sample (lower 16 bits).
         * Two words per frame; both L and R carry the same sample so
         * the mono NS4150 gets the tone regardless of LCH/RCH wiring. */
        tone_buf[2U * i] = (uint32_t)s16;
        tone_buf[2U * i + 1U] = (uint32_t)s16;
    }

    i2s_hw_init(I2S_SAMPLE_RATE);
    audio_pa(1);
    dma_result = i2s_dma_send(tone_buf, samples * 2U);

    /* Let the last FIFO entries drain before muting the DAC/PA. */
    for (volatile uint32_t i = 0U; i < 200000U; i++) {
        __asm__ volatile("nop");
    }

    last_overrun = i2s_read(I2S_CHANNEL + I2SC_TOR) & 0x1U;

    i2s_write(I2S_ITER, 0U);
    i2s_write(I2S_CER, 0U);
    i2s_write(I2S_IER, 0U);
    audio_pa(0);

    return dma_result == 0 ? (int)samples : 0;
}

unsigned int
k210_i2s_last_overrun(void)
{
    return last_overrun;
}

unsigned int
k210_i2s_pll2_hz(void)
{
    return last_pll2_hz;
}

unsigned int
k210_i2s_threshold(void)
{
    return last_threshold;
}

/* ------------------------------------------------------------------ */
/* Continuous PCM streaming (hart1)                                   */
/*                                                                    */
/* The I2S TX FIFO is fed directly from the CPU.  The previous        */
/* DMA ping-pong stopped the DMA at every buffer boundary and could   */
/* leave the FIFO empty while the next buffer was started, which      */
/* produced periodic clicks.  Polling TXFE and writing left/right     */
/* words keeps the FIFO continuously supplied and removes the         */
/* boundary entirely.  hart1 is dedicated to audio, so busy-waiting   */
/* here does not steal cycles from the FMP3 kernel on hart0.          */
/* ------------------------------------------------------------------ */
int
k210_i2s_stream_active(void)
{
    return stream_active;
}

int
k210_i2s_stream_start(unsigned int sample_rate, unsigned int volume)
{
    if (stream_active) {
        return 0;
    }
    if (volume > 256U) {
        volume = 256U;
    }

    stream_volume = volume;
    i2s_hw_init(sample_rate);
    /*
     * The CPU FIFO path does not use the I2S DMA request.  Clear
     * CCR.DMA_TX_EN so the FIFO is drained by the transmitter and
     * filled only by the left/right register writes.
     */
    i2s_write(I2S_CCR, i2s_read(I2S_CCR) & ~(1UL << 8));
    audio_pa(1);
    stream_active = 1;
    return 0;
}

int
k210_i2s_stream_write(const int16_t *pcm, unsigned int frames)
{
    unsigned int i;

    if (!stream_active) {
        return -1;
    }

    for (i = 0U; i < frames; i++) {
        int32_t l = pcm[2U * i];
        int32_t r = pcm[2U * i + 1U];
        int32_t mono = (l + r) / 2;

        mono = (mono * (int32_t)stream_volume) >> 8;
        if (mono > 32767) {
            mono = 32767;
        }
        else if (mono < -32768) {
            mono = -32768;
        }

        /*
         * The Maixduino NS4150 is driven from one side of the
         * PT8211 output, so put the mono mix in the left word and
         * keep the right word at zero.
         *
         * TXFE is "TX FIFO trigger level not reached".  Waiting for
         * it before each frame keeps the FIFO between the trigger
         * level and full without ever writing into a full FIFO.
         */
        while ((i2s_read(I2S_CHANNEL + I2SC_ISR) & I2SC_ISR_TXFE) == 0U) {
            ;
        }
        i2s_write(I2S_CHANNEL + I2SC_LEFT_RXTX,
                  (uint32_t)(uint16_t)(int16_t)mono);
        i2s_write(I2S_CHANNEL + I2SC_RIGHT_RXTX, 0U);
    }
    return 0;
}

void
k210_i2s_stream_stop(void)
{
    if (!stream_active) {
        return;
    }

    i2s_write(I2S_ITER, 0U);
    i2s_write(I2S_CER, 0U);
    i2s_write(I2S_IER, 0U);
    audio_pa(0);

    stream_active = 0;
}

void
k210_i2s_diag(void)
{
    uint64_t chen = dmac_read(K210_DMAC_BASE + DMAC_CHEN);
    uint64_t cfg = dmac_read(K210_DMA_CH_BASE + DMAC_CH_CFG);
    uint64_t ctl = dmac_read(K210_DMA_CH_BASE + DMAC_CH_CTL);

    syslog(LOG_NOTICE, "I2S CER=%x ITER=%x CCR=%x",
           (unsigned int)i2s_read(I2S_CER),
           (unsigned int)i2s_read(I2S_ITER),
           (unsigned int)i2s_read(I2S_CCR));
    syslog(LOG_NOTICE, "I2S CH TER=%x TCR=%x TFF=%x",
           (unsigned int)i2s_read(I2S_CHANNEL + I2SC_TER),
           (unsigned int)i2s_read(I2S_CHANNEL + I2SC_TCR),
           (unsigned int)i2s_read(I2S_CHANNEL + I2SC_TFF));
    syslog(LOG_NOTICE, "I2S DMAC CHEN=%x SAR=%x BLK=%u",
           (unsigned int)chen,
           (unsigned int)dmac_read(K210_DMA_CH_BASE + DMAC_CH_SAR),
           (unsigned int)dmac_read(K210_DMA_CH_BASE + DMAC_CH_BLOCK_TS));
    syslog(LOG_NOTICE, "I2S DMAC CFG=%x/%x CTL=%x/%x",
           (unsigned int)cfg, (unsigned int)(cfg >> 32),
           (unsigned int)ctl, (unsigned int)(ctl >> 32));
    syslog(LOG_NOTICE, "I2S PLL2=%x TH3=%x LOCK=%x",
           (unsigned int)sysctl_read(SYSCTL_PLL2),
           (unsigned int)sysctl_read(SYSCTL_CLK_TH3),
           (unsigned int)sysctl_read(SYSCTL_PLL_LOCK));
    syslog(LOG_NOTICE, "I2S active=%d volume=%u",
           stream_active, stream_volume);
    syslog(LOG_NOTICE, "I2S ISR=%x TOR=%x",
           (unsigned int)i2s_read(I2S_CHANNEL + I2SC_ISR),
           (unsigned int)i2s_read(I2S_CHANNEL + I2SC_TOR));
}

unsigned int
k210_i2s_stream_overrun(void)
{
    return (unsigned int)(i2s_read(I2S_CHANNEL + I2SC_TOR) & 0x1U);
}
