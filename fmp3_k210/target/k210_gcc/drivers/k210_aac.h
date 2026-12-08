/*
 * K210 Helix AAC-LC decoder wrapper
 *
 * The Helix decoder is fixed-point and handles ADTS frames directly.
 * The decoder state is allocated from a static arena with
 * AACInitDecoderPre(), so no heap is needed.
 */
#ifndef K210_AAC_H
#define K210_AAC_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int rate;       /* output sample rate (Hz) */
    int channels;   /* 1 or 2 */
    int samples;    /* interleaved output samples */
    int consumed;   /* input bytes consumed */
} K210_AAC_INFO;

int k210_aac_init(void);

/*
 * Return the ADTS frame length at p, 0 if more bytes are needed, or
 * -1 if p does not start with a sync word.
 */
int k210_aac_frame_len(const uint8_t *p, int len);

/*
 * Decode one complete ADTS frame.  pcm must hold at least 4096
 * int16_t samples.  Returns 0 on success, a negative Helix error
 * otherwise.
 */
int k210_aac_decode(const uint8_t *data, int len, int16_t *pcm,
                    K210_AAC_INFO *info);

#ifdef __cplusplus
}
#endif

#endif /* K210_AAC_H */
