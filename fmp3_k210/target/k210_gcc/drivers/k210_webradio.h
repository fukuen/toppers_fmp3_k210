/*
 * K210 WebRadio task (HTTP MP3 stream -> minimp3 -> AMP I2S)
 */
#ifndef K210_WEBRADIO_H
#define K210_WEBRADIO_H

#include <kernel.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 0..256; 32 is a low volume for the Maixduino NS4150. */
#define K210_WEBRADIO_VOLUME 32U

/* TOPPERS task entry, started by sample1.cfg. */
void audio_task(EXINF exinf);

/*
 * Toggle the stream.  Returns 1 when a start was requested and 0
 * when a stop was requested.
 */
int k210_webradio_toggle(void);
int k210_webradio_running(void);

/* Shared stop flag for the AUDIO_TASK stream loops. */
int k210_audio_stop_requested(void);

/* ListenRadio HLS/AAC mode (same AUDIO_TASK). */
int k210_listenradio_toggle(void);
int k210_listenradio_run(void);

#ifdef __cplusplus
}
#endif

#endif /* K210_WEBRADIO_H */
