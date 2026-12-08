/*
 * K210 ListenRadio HLS/AAC player
 */
#ifndef K210_LISTENRADIO_H
#define K210_LISTENRADIO_H

#ifdef __cplusplus
extern "C" {
#endif

/* Blocking stream loop, called from AUDIO_TASK. */
int k210_listenradio_run(void);

#ifdef __cplusplus
}
#endif

#endif /* K210_LISTENRADIO_H */
