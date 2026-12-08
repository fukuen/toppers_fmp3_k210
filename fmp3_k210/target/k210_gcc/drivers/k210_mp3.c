/*
 * K210 MP3 decoder wrapper (minimp3)
 *
 * minimp3 is public domain (CC0).  It needs memcpy/memset/memmove;
 * this bare-metal port has no libc, so the small implementations
 * below are provided here.
 */
#include <stddef.h>
#include <stdint.h>

#define MINIMP3_NO_STDLIB
#define MINIMP3_IMPLEMENTATION
#include "minimp3.h"
#include "k210_mp3.h"

static mp3dec_t k210_mp3_dec;

int
k210_mp3_init(void)
{
    mp3dec_init(&k210_mp3_dec);
    return 0;
}

int
k210_mp3_decode(const uint8_t *data, int len, int16_t *pcm,
                K210_MP3_INFO *info)
{
    mp3dec_frame_info_t mi;
    int samples;

    memset(&mi, 0, sizeof(mi));
    samples = mp3dec_decode_frame(&k210_mp3_dec, data, len, pcm, &mi);
    info->frame_bytes = mi.frame_bytes;
    info->channels = mi.channels;
    info->hz = mi.hz;
    info->bitrate_kbps = mi.bitrate_kbps;
    info->layer = mi.layer;
    return samples;
}

/* ------------------------------------------------------------------ */
/* Minimal libc for minimp3                                           */
/* ------------------------------------------------------------------ */
void *
memset(void *dst, int c, size_t n)
{
    uint8_t *p = (uint8_t *)dst;

    while (n-- > 0U) {
        *p++ = (uint8_t)c;
    }
    return dst;
}

void *
memcpy(void *dst, const void *src, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;

    while (n-- > 0U) {
        *d++ = *s++;
    }
    return dst;
}

void *
memmove(void *dst, const void *src, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;

    if (d < s) {
        while (n-- > 0U) {
            *d++ = *s++;
        }
    }
    else if (d > s) {
        d += n;
        s += n;
        while (n-- > 0U) {
            *--d = *--s;
        }
    }
    return dst;
}

int
memcmp(const void *a, const void *b, size_t n)
{
    const uint8_t *pa = (const uint8_t *)a;
    const uint8_t *pb = (const uint8_t *)b;

    while (n-- > 0U) {
        if (*pa != *pb) {
            return (int)*pa - (int)*pb;
        }
        pa++;
        pb++;
    }
    return 0;
}
