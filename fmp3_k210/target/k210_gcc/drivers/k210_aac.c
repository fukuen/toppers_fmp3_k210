/*
 * K210 Helix AAC-LC decoder wrapper
 */
#include <stdint.h>
#include <stddef.h>
#include <kernel.h>
#include <t_syslog.h>
#include "k210_aac.h"
#include "aacdec.h"

/* The Helix preallocated API only needs AACDecInfo + PSInfoBase. */
#define K210_AAC_ARENA_SIZE (64U * 1024U)

static uint8_t aac_arena[K210_AAC_ARENA_SIZE];
static HAACDecoder aac_decoder;

/* Helix's AllocateBuffers() path is unused; keep the linker happy. */
void *
malloc(size_t size)
{
    (void)size;
    return 0;
}

void
free(void *ptr)
{
    (void)ptr;
}

int
k210_aac_init(void)
{
    void *p = aac_arena;
    int sz = (int)sizeof(aac_arena);

    aac_decoder = AACInitDecoderPre(p, sz);
    if (aac_decoder == 0) {
        syslog(LOG_ERROR, "AAC init failed");
        return -1;
    }
    syslog(LOG_NOTICE, "AAC decoder ready (arena %u bytes)",
           (unsigned int)sizeof(aac_arena));
    return 0;
}

int
k210_aac_frame_len(const uint8_t *p, int len)
{
    int fl;

    if (len < 2) {
        return 0;
    }
    if (p[0] != 0xffU || (p[1] & 0xf0U) != 0xf0U) {
        return -1;
    }
    if (len < 7) {
        return 0;
    }
    fl = ((int)(p[3] & 0x03U) << 11)
         | ((int)p[4] << 3)
         | ((int)(p[5] >> 5) & 0x07);
    if (fl < 7) {
        return -1;
    }
    return fl;
}

int
k210_aac_decode(const uint8_t *data, int len, int16_t *pcm,
                K210_AAC_INFO *info)
{
    AACFrameInfo fi;
    unsigned char *in = (unsigned char *)data;
    int left = len;
    int ret;

    if (aac_decoder == 0) {
        return -1;
    }
    ret = AACDecode(aac_decoder, &in, &left, pcm);
    if (ret != 0) {
        return ret;
    }
    AACGetLastFrameInfo(aac_decoder, &fi);
    if (info != 0) {
        info->rate = fi.sampRateOut;
        info->channels = fi.nChans;
        info->samples = fi.outputSamps;
        info->consumed = len - left;
    }
    return 0;
}
