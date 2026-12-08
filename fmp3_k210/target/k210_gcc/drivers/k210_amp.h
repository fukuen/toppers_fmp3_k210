/*
 * K210 AMP support (hart0 = FMP3, hart1 = bare-metal audio monitor)
 */
#ifndef K210_AMP_H
#define K210_AMP_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define K210_AMP_MAGIC  0x414D5031UL   /* "AMP1" */

#define K210_AMP_CMD_NONE         0U
#define K210_AMP_CMD_PING         1U
#define K210_AMP_CMD_START        2U
#define K210_AMP_CMD_STOP         3U
#define K210_AMP_CMD_TONE         4U
#define K210_AMP_CMD_STREAM_START 5U
#define K210_AMP_CMD_STREAM_STOP  6U

#define K210_AMP_STATUS_BOOT     0U
#define K210_AMP_STATUS_IDLE     1U
#define K210_AMP_STATUS_RUNNING  2U
#define K210_AMP_STATUS_STOPPED  3U
#define K210_AMP_STATUS_TRAP     4U

#define K210_AMP_PCM_FRAMES      131072U

typedef struct {
    volatile unsigned int magic;
    volatile unsigned int ready;
    volatile unsigned int seq;
    volatile unsigned int command;
    volatile unsigned int arg0;
    volatile unsigned int arg1;
    volatile unsigned int arg2;
    volatile unsigned int ack;
    volatile unsigned int heartbeat;
    volatile unsigned int running;
    volatile unsigned int status;
    volatile unsigned int trap_cause;
    volatile unsigned int trap_epc_lo;
    volatile unsigned int trap_epc_hi;
    volatile unsigned int tone_written;
    volatile unsigned int pll2_lock;
    volatile unsigned int tone_overrun;
    volatile unsigned int pll2_hz;
    volatile unsigned int i2s_thr;
    volatile unsigned int stream_active;
    volatile unsigned int stream_rate;
    volatile unsigned int stream_volume;
    volatile unsigned int pcm_frames;
    volatile unsigned int pcm_overrun;
    volatile unsigned int pcm_underrun;
    volatile unsigned int pcm_min_level;
} K210_AMP_MAILBOX;

/* hart0: initialise the mailbox after .bss is cleared. */
void k210_amp_init(void);

/* hart1: never returns. */
void k210_amp_secondary_main(void);

/* hart0: send commands / inspect state. */
void k210_amp_start(void);
void k210_amp_stop(void);
void k210_amp_ping(void);
void k210_amp_tone(unsigned int freq_hz, unsigned int amplitude,
                   unsigned int duration_ms);
const K210_AMP_MAILBOX *k210_amp_mailbox(void);

/*
 * hart0 -> hart1 WebRadio PCM path.
 * start() waits until hart1 has enabled the I2S stream.
 * write() returns the number of frames accepted (0 if the ring is
 * full); the caller may poll free() and retry.
 */
int k210_amp_stream_start(unsigned int sample_rate, unsigned int volume);
void k210_amp_stream_stop(void);
unsigned int k210_amp_pcm_free(void);
unsigned int k210_amp_pcm_write(const int16_t *pcm, unsigned int frames);
unsigned int k210_amp_pcm_underruns(void);
unsigned int k210_amp_pcm_min_level(void);

#ifdef __cplusplus
}
#endif

#endif /* K210_AMP_H */
