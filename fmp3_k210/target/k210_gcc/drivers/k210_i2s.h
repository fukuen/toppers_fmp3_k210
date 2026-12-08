/*
 * K210 I2S output (Maixduino / Maix Go PT8211 DAC)
 */
#ifndef K210_I2S_H
#define K210_I2S_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Play a sine tone on I2S (SCLK=IO35, WS=IO33, DA=IO34).
 * amplitude is the peak sample value (0..8000); 1600 is a low volume.
 * Returns the number of samples written (for diagnostics).
 */
int k210_i2s_play_tone(unsigned int freq_hz, unsigned int amplitude,
                       unsigned int duration_ms);
unsigned int k210_i2s_last_overrun(void);
unsigned int k210_i2s_pll2_hz(void);
unsigned int k210_i2s_threshold(void);

/*
 * Continuous PCM playback for the WebRadio path.
 *
 * k210_i2s_stream_start() configures the I2S/PLL2 for the requested
 * sample rate (44100 or 48000) and enables the PA.
 *
 * k210_i2s_stream_write() accepts interleaved stereo int16 frames and
 * mixes them to the mono PT8211/NS4150 path.  volume is 0..256
 * (256 = 0 dB).  It blocks only when a DMA buffer boundary is reached.
 *
 * These functions run on hart1 (bare-metal AMP) and do not use the
 * FMP3 kernel.
 */
int k210_i2s_stream_start(unsigned int sample_rate, unsigned int volume);
int k210_i2s_stream_write(const int16_t *pcm, unsigned int frames);
void k210_i2s_stream_stop(void);
int k210_i2s_stream_active(void);
void k210_i2s_diag(void);
unsigned int k210_i2s_stream_overrun(void);

#ifdef __cplusplus
}
#endif

#endif /* K210_I2S_H */
