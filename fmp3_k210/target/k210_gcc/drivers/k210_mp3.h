/*
 * K210 MP3 decoder wrapper (minimp3)
 */
#ifndef K210_MP3_H
#define K210_MP3_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define K210_MP3_MAX_SAMPLES 1152

typedef struct {
    int frame_bytes;
    int channels;
    int hz;
    int bitrate_kbps;
    int layer;
} K210_MP3_INFO;

/* Reset the decoder state. */
int k210_mp3_init(void);

/*
 * Decode one MP3 frame from data[0..len-1].
 * Returns the number of samples per channel (0 if more data is needed)
 * and fills info.  info.frame_bytes is the number of input bytes
 * consumed; when it is 0, the caller should append more data.
 * pcm must have room for K210_MP3_MAX_SAMPLES * 2 int16_t samples.
 */
int k210_mp3_decode(const uint8_t *data, int len, int16_t *pcm,
                    K210_MP3_INFO *info);

#ifdef __cplusplus
}
#endif

#endif /* K210_MP3_H */
