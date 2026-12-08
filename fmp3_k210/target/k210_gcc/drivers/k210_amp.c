/*
 * K210 AMP support
 *
 * hart0 runs the FMP3 kernel.  The K210 boot ROM starts both harts at
 * 0x80000000; start.S redirects hart1 to a dedicated stack and
 * hardware_init_hook() enters k210_amp_secondary_main() instead of
 * parking it.
 *
 * The two harts communicate through a small shared-memory mailbox.
 * The FMP3 K210 port runs with the data cache disabled, so normal
 * SRAM accesses are coherent between the harts; fences are used to
 * order the mailbox accesses.
 */
#include <stdint.h>
#include <sil.h>
#include <kernel.h>
#include "k210_amp.h"
#include "k210_i2s.h"

#define MSTATUS_MIE     (1UL << 3)
#define K210_SYSCTL_BASE 0x50440000UL
#define SYSCTL_PLL_LOCK  0x018UL

static volatile K210_AMP_MAILBOX amp_mb;
static int amp_initialized;

/*
 * Interleaved stereo PCM ring shared by hart0 (producer) and hart1
 * (consumer).  The indices are free-running frame counters modulo
 * 2^32; the mask maps them into the array.
 */
static int16_t amp_pcm_ring[K210_AMP_PCM_FRAMES * 2U];
static volatile uint32_t amp_pcm_wr;
static volatile uint32_t amp_pcm_rd;

#define AMP_PCM_MASK (K210_AMP_PCM_FRAMES - 1U)

static void
amp_fence(void)
{
    __asm__ volatile("fence rw, rw" ::: "memory");
}

static unsigned int
amp_pcm_read(int16_t *pcm, unsigned int frames)
{
    uint32_t rd = amp_pcm_rd;
    uint32_t wr = amp_pcm_wr;
    uint32_t avail = wr - rd;
    unsigned int i;

    if (avail > K210_AMP_PCM_FRAMES) {
        /* The producer overran; resynchronise to the oldest valid data. */
        rd = wr - K210_AMP_PCM_FRAMES;
        avail = K210_AMP_PCM_FRAMES;
    }
    if (frames > avail) {
        frames = avail;
    }
    for (i = 0U; i < frames; i++) {
        uint32_t idx = (rd + i) & AMP_PCM_MASK;
        pcm[2U * i] = amp_pcm_ring[2U * idx];
        pcm[2U * i + 1U] = amp_pcm_ring[2U * idx + 1U];
    }
    amp_fence();
    amp_pcm_rd = rd + frames;
    {
        uint32_t level = amp_pcm_wr - amp_pcm_rd;
        if (level < amp_mb.pcm_min_level) {
            amp_mb.pcm_min_level = level;
        }
    }
    return frames;
}

/*
 * hart1 playback loop.  It runs until hart0 sends STREAM_STOP.
 * Silence is fed on underrun so the I2S/DMA keeps running.
 */
static void
amp_stream_loop(uint32_t sample_rate, uint32_t volume)
{
    int16_t chunk[256 * 2];
    unsigned int i;

    k210_i2s_stream_start(sample_rate, volume);
    amp_mb.stream_rate = sample_rate;
    amp_mb.stream_volume = volume;
    amp_mb.stream_active = 1U;
    amp_mb.pcm_underrun = 0U;
    amp_mb.pcm_frames = 0U;
    amp_mb.pcm_min_level = 0xFFFFFFFFU;
    amp_fence();

    while (amp_mb.command != K210_AMP_CMD_STREAM_STOP) {
        unsigned int n = amp_pcm_read(chunk, 256U);

        if (n == 0U) {
            for (i = 0U; i < 256U; i++) {
                chunk[2U * i] = 0;
                chunk[2U * i + 1U] = 0;
            }
            n = 256U;
            amp_mb.pcm_underrun++;
        }
        k210_i2s_stream_write(chunk, n);
        amp_mb.pcm_frames += n;
        amp_mb.heartbeat++;
        amp_fence();
    }

    k210_i2s_stream_stop();
    amp_mb.stream_active = 0U;
    amp_mb.status = K210_AMP_STATUS_IDLE;
    amp_fence();
}

void
k210_amp_init(void)
{
    if (amp_initialized) {
        return;
    }
    amp_initialized = 1;

    amp_mb.magic = K210_AMP_MAGIC;
    amp_mb.ready = 0U;
    amp_mb.seq = 0U;
    amp_mb.command = K210_AMP_CMD_NONE;
    amp_mb.ack = 0U;
    amp_mb.heartbeat = 0U;
    amp_mb.running = 0U;
    amp_mb.status = K210_AMP_STATUS_BOOT;
    amp_mb.trap_cause = 0U;
    amp_mb.trap_epc_lo = 0U;
    amp_mb.trap_epc_hi = 0U;
    amp_mb.tone_written = 0U;
    amp_mb.pll2_lock = 0U;
    amp_mb.tone_overrun = 0U;
    amp_mb.pll2_hz = 0U;
    amp_mb.i2s_thr = 0U;
    amp_mb.stream_active = 0U;
    amp_mb.stream_rate = 0U;
    amp_mb.stream_volume = 0U;
    amp_mb.pcm_frames = 0U;
    amp_mb.pcm_overrun = 0U;
    amp_mb.pcm_underrun = 0U;
    amp_mb.pcm_min_level = 0U;

    amp_pcm_wr = 0U;
    amp_pcm_rd = 0U;

    amp_fence();
    amp_mb.ready = 1U;
    amp_fence();
}

static void __attribute__((interrupt("machine"), aligned(4)))
amp_trap(void)
{
    uint64_t cause;
    uint64_t epc;

    __asm__ volatile("csrr %0, mcause" : "=r"(cause));
    __asm__ volatile("csrr %0, mepc" : "=r"(epc));

    amp_mb.trap_cause = (unsigned int)cause;
    amp_mb.trap_epc_lo = (unsigned int)epc;
    amp_mb.trap_epc_hi = (unsigned int)(epc >> 32);
    amp_mb.status = K210_AMP_STATUS_TRAP;
    amp_fence();

    for (;;) {
        __asm__ volatile("wfi");
    }
}

void
k210_amp_secondary_main(void)
{
    uint32_t last_seq;

    /* hart1 has no interrupts; the mailbox is polled. */
    __asm__ volatile("csrw mie, zero");
    __asm__ volatile("csrc mstatus, %0" :: "r"(MSTATUS_MIE));
    __asm__ volatile("csrw mtvec, %0" :: "r"((uintptr_t)amp_trap));

    /* Wait until hart0 has cleared .bss and initialised the mailbox. */
    while (amp_mb.magic != K210_AMP_MAGIC || amp_mb.ready != 1U) {
        amp_fence();
    }

    amp_mb.status = K210_AMP_STATUS_IDLE;
    amp_fence();
    last_seq = amp_mb.seq;

    for (;;) {
        if (amp_mb.seq != last_seq) {
            last_seq = amp_mb.seq;
            switch (amp_mb.command) {
            case K210_AMP_CMD_START:
                amp_mb.heartbeat = 0U;
                amp_mb.running = 1U;
                amp_mb.status = K210_AMP_STATUS_RUNNING;
                break;
            case K210_AMP_CMD_STOP:
                amp_mb.running = 0U;
                amp_mb.status = K210_AMP_STATUS_STOPPED;
                break;
            case K210_AMP_CMD_TONE:
                amp_mb.tone_written =
                    (unsigned int)k210_i2s_play_tone(amp_mb.arg0,
                                                     amp_mb.arg1,
                                                     amp_mb.arg2);
                amp_mb.pll2_lock =
                    (unsigned int)((sil_rew_mem((uint32_t *)
                        (K210_SYSCTL_BASE + SYSCTL_PLL_LOCK)) >> 16) & 1U);
                amp_mb.tone_overrun = k210_i2s_last_overrun();
                amp_mb.pll2_hz = k210_i2s_pll2_hz();
                amp_mb.i2s_thr = k210_i2s_threshold();
                amp_mb.status = amp_mb.running ? K210_AMP_STATUS_RUNNING
                                               : K210_AMP_STATUS_IDLE;
                break;
            case K210_AMP_CMD_STREAM_START:
                amp_mb.running = 1U;
                amp_mb.status = K210_AMP_STATUS_RUNNING;
                amp_fence();
                amp_stream_loop(amp_mb.arg0, amp_mb.arg1);
                break;
            case K210_AMP_CMD_STREAM_STOP:
                amp_mb.stream_active = 0U;
                amp_mb.status = K210_AMP_STATUS_IDLE;
                break;
            case K210_AMP_CMD_PING:
            default:
                break;
            }
            amp_mb.ack++;
            amp_fence();
        }

        if (amp_mb.running) {
            amp_mb.heartbeat++;
            /* Keep the shared-memory traffic and heartbeat rate sane. */
            for (volatile uint32_t i = 0U; i < 1000U; i++) {
                __asm__ volatile("nop");
            }
        }
        amp_fence();
    }
}

static void
amp_send(unsigned int command)
{
    amp_mb.command = command;
    amp_fence();
    amp_mb.seq++;
    amp_fence();
}

void
k210_amp_start(void)
{
    amp_send(K210_AMP_CMD_START);
}

void
k210_amp_stop(void)
{
    amp_send(K210_AMP_CMD_STOP);
}

void
k210_amp_ping(void)
{
    amp_send(K210_AMP_CMD_PING);
}

void
k210_amp_tone(unsigned int freq_hz, unsigned int amplitude,
              unsigned int duration_ms)
{
    amp_mb.arg0 = freq_hz;
    amp_mb.arg1 = amplitude;
    amp_mb.arg2 = duration_ms;
    amp_mb.command = K210_AMP_CMD_TONE;
    amp_fence();
    amp_mb.seq++;
    amp_fence();
}

const K210_AMP_MAILBOX *
k210_amp_mailbox(void)
{
    return (const K210_AMP_MAILBOX *)&amp_mb;
}

/* ------------------------------------------------------------------ */
/* hart0 WebRadio PCM producer                                        */
/* ------------------------------------------------------------------ */
int
k210_amp_stream_start(unsigned int sample_rate, unsigned int volume)
{
    int i;

    if (amp_mb.stream_active) {
        return 0;
    }
    amp_mb.arg0 = sample_rate;
    amp_mb.arg1 = volume;
    amp_send(K210_AMP_CMD_STREAM_START);

    for (i = 0; i < 1000; i++) {
        if (amp_mb.stream_active) {
            return 0;
        }
        dly_tsk(1000U);
    }
    return -1;
}

void
k210_amp_stream_stop(void)
{
    int i;

    amp_send(K210_AMP_CMD_STREAM_STOP);
    for (i = 0; i < 1000; i++) {
        if (!amp_mb.stream_active) {
            break;
        }
        dly_tsk(1000U);
    }
    amp_pcm_rd = amp_pcm_wr;
}

unsigned int
k210_amp_pcm_free(void)
{
    uint32_t rd = amp_pcm_rd;
    uint32_t wr = amp_pcm_wr;
    uint32_t used = wr - rd;

    if (used >= K210_AMP_PCM_FRAMES) {
        return 0U;
    }
    return K210_AMP_PCM_FRAMES - used;
}

unsigned int
k210_amp_pcm_write(const int16_t *pcm, unsigned int frames)
{
    uint32_t wr = amp_pcm_wr;
    uint32_t rd = amp_pcm_rd;
    uint32_t used = wr - rd;
    unsigned int free_frames;
    unsigned int i;

    if (used >= K210_AMP_PCM_FRAMES) {
        free_frames = 0U;
    }
    else {
        free_frames = K210_AMP_PCM_FRAMES - used;
    }
    if (frames > free_frames) {
        frames = free_frames;
    }
    for (i = 0U; i < frames; i++) {
        uint32_t idx = (wr + i) & AMP_PCM_MASK;
        amp_pcm_ring[2U * idx] = pcm[2U * i];
        amp_pcm_ring[2U * idx + 1U] = pcm[2U * i + 1U];
    }
    amp_fence();
    amp_pcm_wr = wr + frames;
    return frames;
}

unsigned int
k210_amp_pcm_underruns(void)
{
    return amp_mb.pcm_underrun;
}

unsigned int
k210_amp_pcm_min_level(void)
{
    return amp_mb.pcm_min_level;
}
