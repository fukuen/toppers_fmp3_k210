/*
 * K210 ListenRadio player
 *
 * HTTP HLS (chunklist.m3u8) -> MPEG-TS (PID 0x101) -> ADTS AAC-LC
 * -> Helix AAC -> shared PCM ring -> hart1 I2S.
 *
 * ListenRadio requires Origin/Referer headers on the smartstream
 * server; without them nginx returns 403.
 */
#include <stdint.h>
#include <stddef.h>
#include <kernel.h>
#include <t_syslog.h>
#include "k210_listenradio.h"
#include "k210_webradio.h"
#include "k210_aac.h"
#include "k210_esp32.h"
#include "k210_amp.h"
#include "string.h"

#define LR_HOST          "mtist.as.smartstream.ne.jp"
#define LR_PORT          80U
#define LR_STATION       "30005"
#define LR_BASE          "/" LR_STATION "/livestream/"
#define LR_CHUNKLIST     LR_BASE "chunklist.m3u8"
#define LR_MAX_SEGMENTS  8
#define LR_NAME_LEN      64
#define LR_AAC_FIFO      8192

typedef struct {
    int status;
    int content_length;
    uint8_t body[4096];
    int body_len;
    int body_pos;
} LR_HTTP;

typedef struct {
    int media_seq;
    int count;
    char name[LR_MAX_SEGMENTS][LR_NAME_LEN];
} LR_PLAYLIST;

typedef struct {
    uint8_t pkt[188];
    int pkt_len;
    uint8_t aac[LR_AAC_FIFO];
    int aac_len;
    int audio_pid;
    unsigned int packets;
    unsigned int frames;
    unsigned int errors;
    unsigned int bytes;
} LR_TS;

static int16_t lr_pcm[2048 * 2];
static int16_t lr_stereo[2048 * 2];
static int lr_stream_started;
static int lr_rate;
static unsigned int lr_pcm_frames;
static unsigned int lr_segments;

/* ------------------------------------------------------------------ */
/* Small helpers                                                      */
/* ------------------------------------------------------------------ */
static int
lr_lower(int c)
{
    if (c >= 'A' && c <= 'Z') {
        return c + ('a' - 'A');
    }
    return c;
}

static int
lr_strlen(const char *s)
{
    int n = 0;

    while (s[n] != '\0') {
        n++;
    }
    return n;
}

static const char *
lr_find(const char *hay, const char *needle)
{
    int i;
    int j;

    if (*needle == '\0') {
        return hay;
    }
    for (i = 0; hay[i] != '\0'; i++) {
        for (j = 0; needle[j] != '\0'; j++) {
            if (lr_lower((unsigned char)hay[i + j])
                    != lr_lower((unsigned char)needle[j])) {
                break;
            }
        }
        if (needle[j] == '\0') {
            return &hay[i];
        }
    }
    return 0;
}

static int
lr_parse_int(const char *p)
{
    int v = 0;

    while (*p == ' ' || *p == '\t' || *p == ':') {
        p++;
    }
    while (*p >= '0' && *p <= '9') {
        v = v * 10 + (*p - '0');
        p++;
    }
    return v;
}

static char *
lr_append(char *dst, const char *src)
{
    while (*src != '\0') {
        *dst++ = *src++;
    }
    *dst = '\0';
    return dst;
}

/* ------------------------------------------------------------------ */
/* HTTP                                                               */
/* ------------------------------------------------------------------ */
static int
lr_http_begin(const char *path, LR_HTTP *h)
{
    char req[320];
    char hdr[1024];
    uint8_t tmp[512];
    char *p;
    int hl = 0;
    int done = 0;
    int n;
    int i;

    h->status = 0;
    h->content_length = -1;
    h->body_len = 0;
    h->body_pos = 0;

    p = lr_append(req, "GET ");
    p = lr_append(p, path);
    p = lr_append(p, " HTTP/1.0\r\nHost: " LR_HOST
                     "\r\nUser-Agent: Mozilla/5.0 (K210-FMP3)"
                     "\r\nOrigin: https://listenradio.jp"
                     "\r\nReferer: https://listenradio.jp/"
                     "\r\nConnection: close\r\n\r\n");

    if (k210_esp32_tcp_open(LR_HOST, LR_PORT) != 0) {
        return -1;
    }
    if (k210_esp32_tcp_send(req, (unsigned int)(p - req)) <= 0) {
        (void)k210_esp32_tcp_close();
        return -2;
    }

    while (!done) {
        n = k210_esp32_tcp_recv(tmp, sizeof(tmp), 1000U);
        if (n <= 0) {
            (void)k210_esp32_tcp_close();
            return -3;
        }
        for (i = 0; i < n; i++) {
            if (hl < (int)sizeof(hdr) - 1) {
                hdr[hl++] = (char)tmp[i];
                hdr[hl] = '\0';
            }
            if (hl >= 4
                    && hdr[hl - 4] == '\r' && hdr[hl - 3] == '\n'
                    && hdr[hl - 2] == '\r' && hdr[hl - 1] == '\n') {
                int left = n - i - 1;

                if (left > (int)sizeof(h->body)) {
                    left = (int)sizeof(h->body);
                }
                for (int k = 0; k < left; k++) {
                    h->body[k] = tmp[i + 1 + k];
                }
                h->body_len = left;
                done = 1;
                break;
            }
        }
    }

    {
        const char *s = lr_find(hdr, "HTTP/");
        if (s != 0) {
            while (*s != '\0' && *s != ' ') {
                s++;
            }
            h->status = lr_parse_int(s);
        }
        s = lr_find(hdr, "Content-Length:");
        if (s != 0) {
            h->content_length = lr_parse_int(s + 15);
        }
    }
    return 0;
}

static int
lr_http_read(LR_HTTP *h, uint8_t *buf, int max)
{
    if (h->body_pos < h->body_len) {
        int n = h->body_len - h->body_pos;

        if (n > max) {
            n = max;
        }
        for (int i = 0; i < n; i++) {
            buf[i] = h->body[h->body_pos + i];
        }
        h->body_pos += n;
        return n;
    }
    return k210_esp32_tcp_recv(buf, (unsigned int)max, 1000U);
}

static int
lr_fetch_text(const char *path, char *out, int cap)
{
    LR_HTTP h;
    int total = 0;
    int idle = 0;

    if (lr_http_begin(path, &h) != 0) {
        return -1;
    }
    if (h.status != 200) {
        (void)k210_esp32_tcp_close();
        return -(h.status != 0 ? h.status : 500);
    }
    while (total < cap - 1) {
        int n = lr_http_read(&h, (uint8_t *)out + total, cap - 1 - total);

        if (n <= 0) {
            if (++idle >= 2) {
                break;
            }
            continue;
        }
        idle = 0;
        total += n;
        if (h.content_length > 0 && total >= h.content_length) {
            break;
        }
    }
    out[total] = '\0';
    (void)k210_esp32_tcp_close();
    return total;
}

/* ------------------------------------------------------------------ */
/* HLS playlist                                                       */
/* ------------------------------------------------------------------ */
static void
lr_trim_line(char *s)
{
    int n = lr_strlen(s);

    while (n > 0 && (s[n - 1] == '\r' || s[n - 1] == '\n'
                     || s[n - 1] == ' ' || s[n - 1] == '\t')) {
        s[--n] = '\0';
    }
}

static int
lr_fetch_chunklist(LR_PLAYLIST *pl)
{
    static char text[1024];
    char *line;
    char *next;
    int len;

    pl->media_seq = 0;
    pl->count = 0;

    len = lr_fetch_text(LR_CHUNKLIST, text, sizeof(text));
    if (len <= 0) {
        return -1;
    }

    line = text;
    while (*line != '\0') {
        next = line;
        while (*next != '\0' && *next != '\n') {
            next++;
        }
        if (*next == '\n') {
            *next++ = '\0';
        }
        lr_trim_line(line);
        if (line[0] != '\0') {
            if (lr_find(line, "#EXT-X-MEDIA-SEQUENCE:") == line) {
                const char *v = line + 22;
                pl->media_seq = lr_parse_int(v);
            }
            else if (line[0] != '#') {
                int n = lr_strlen(line);

                if (n > 3 && line[n - 3] == '.' && line[n - 2] == 't'
                        && line[n - 1] == 's') {
                    int idx;
                    if (pl->count < LR_MAX_SEGMENTS) {
                        idx = pl->count++;
                    }
                    else {
                        for (int k = 1; k < LR_MAX_SEGMENTS; k++) {
                            for (int j = 0; j < LR_NAME_LEN; j++) {
                                pl->name[k - 1][j] = pl->name[k][j];
                            }
                        }
                        idx = LR_MAX_SEGMENTS - 1;
                    }
                    if (n > LR_NAME_LEN - 1) {
                        n = LR_NAME_LEN - 1;
                    }
                    for (int j = 0; j < n; j++) {
                        pl->name[idx][j] = line[j];
                    }
                    pl->name[idx][n] = '\0';
                }
            }
        }
        line = next;
    }
    return (pl->count > 0) ? 0 : -2;
}

static void
lr_segment_path(const char *name, char *path, int cap)
{
    char *p;

    if (name[0] == 'h' && name[1] == 't' && name[2] == 't'
            && name[3] == 'p') {
        p = lr_append(path, name);
    }
    else {
        p = lr_append(path, LR_BASE);
        p = lr_append(p, name);
    }
    (void)p;
    (void)cap;
}

/* ------------------------------------------------------------------ */
/* MPEG-TS demux and AAC decode                                       */
/* ------------------------------------------------------------------ */
static int
lr_write_pcm(const K210_AAC_INFO *info)
{
    int frames;
    int i;

    if (info->channels <= 0) {
        return -1;
    }
    frames = info->samples / info->channels;
    if (frames <= 0) {
        return 0;
    }
    if (info->channels == 1) {
        for (i = 0; i < frames; i++) {
            lr_stereo[2 * i] = lr_pcm[i];
            lr_stereo[2 * i + 1] = lr_pcm[i];
        }
    }
    else {
        for (i = 0; i < info->samples; i++) {
            lr_stereo[i] = lr_pcm[i];
        }
    }

    while (k210_amp_pcm_free() < (unsigned int)frames) {
        if (k210_audio_stop_requested()) {
            return -1;
        }
        dly_tsk(2000U);
    }
    k210_amp_pcm_write(lr_stereo, (unsigned int)frames);
    lr_pcm_frames += (unsigned int)frames;

    if (!lr_stream_started && lr_pcm_frames >= 66150U) {
        if (k210_amp_stream_start((unsigned int)info->rate,
                                  K210_WEBRADIO_VOLUME) != 0) {
            return -1;
        }
        lr_rate = info->rate;
        lr_stream_started = 1;
        syslog(LOG_NOTICE, "ListenRadio I2S start rate=%d", lr_rate);
    }
    else if (lr_stream_started && info->rate != lr_rate) {
        k210_amp_stream_stop();
        if (k210_amp_stream_start((unsigned int)info->rate,
                                  K210_WEBRADIO_VOLUME) != 0) {
            return -1;
        }
        lr_rate = info->rate;
    }
    return 0;
}

static void
lr_aac_drain(LR_TS *ts)
{
    while (ts->aac_len >= 7) {
        int fl;
        int ret;
        K210_AAC_INFO info;

        if (ts->aac[0] != 0xffU || (ts->aac[1] & 0xf0U) != 0xf0U) {
            memmove(ts->aac, ts->aac + 1, (size_t)ts->aac_len - 1U);
            ts->aac_len--;
            continue;
        }
        fl = k210_aac_frame_len(ts->aac, ts->aac_len);
        if (fl < 0) {
            memmove(ts->aac, ts->aac + 1, (size_t)ts->aac_len - 1U);
            ts->aac_len--;
            continue;
        }
        if (fl == 0 || fl > ts->aac_len) {
            break;
        }
        ret = k210_aac_decode(ts->aac, fl, lr_pcm, &info);
        if (ret == 0) {
            ts->frames++;
            if (lr_write_pcm(&info) != 0) {
                return;
            }
        }
        else {
            ts->errors++;
        }
        memmove(ts->aac, ts->aac + fl, (size_t)(ts->aac_len - fl));
        ts->aac_len -= fl;
    }
}

static void
lr_ts_packet(LR_TS *ts)
{
    uint8_t *p = ts->pkt;
    int pid;
    int afc;
    int pos;
    int plen;
    uint8_t *payload;

    ts->packets++;
    pid = ((p[1] & 0x1f) << 8) | p[2];
    if (pid != ts->audio_pid) {
        return;
    }
    afc = (p[3] >> 4) & 0x03;
    if (afc == 0 || afc == 2) {
        return;
    }
    pos = 4;
    if (afc == 3) {
        pos += 1 + p[4];
    }
    if (pos >= 188) {
        return;
    }
    payload = p + pos;
    plen = 188 - pos;

    if ((p[1] & 0x40) != 0) {
        if (plen >= 9 && payload[0] == 0x00 && payload[1] == 0x00
                && payload[2] == 0x01) {
            int hlen = payload[8];
            if (9 + hlen < plen) {
                payload += 9 + hlen;
                plen -= 9 + hlen;
            }
            else {
                plen = 0;
            }
        }
    }
    if (plen <= 0) {
        return;
    }
    if (ts->aac_len + plen > (int)sizeof(ts->aac)) {
        lr_aac_drain(ts);
        if (ts->aac_len + plen > (int)sizeof(ts->aac)) {
            ts->aac_len = 0;
        }
    }
    for (int i = 0; i < plen; i++) {
        ts->aac[ts->aac_len++] = payload[i];
    }
    lr_aac_drain(ts);
}

static void
lr_ts_feed(LR_TS *ts, const uint8_t *data, int len)
{
    while (len > 0) {
        if (ts->pkt_len == 0 && data[0] != 0x47U) {
            data++;
            len--;
            continue;
        }
        ts->pkt[ts->pkt_len++] = *data++;
        len--;
        if (ts->pkt_len == 188) {
            lr_ts_packet(ts);
            ts->pkt_len = 0;
        }
    }
}

static int
lr_stream_segment(const char *name, LR_TS *ts)
{
    char path[160];
    LR_HTTP h;
    uint8_t buf[3800];
    unsigned int total = 0U;
    int idle = 0;
    int n;

    lr_segment_path(name, path, sizeof(path));
    if (lr_http_begin(path, &h) != 0) {
        return -1;
    }
    if (h.status != 200) {
        (void)k210_esp32_tcp_close();
        return -(h.status != 0 ? h.status : 500);
    }
    syslog(LOG_NOTICE, "ListenRadio segment %s len=%d", name,
           h.content_length);

    for (;;) {
        if (k210_audio_stop_requested()) {
            break;
        }
        n = lr_http_read(&h, buf, sizeof(buf));
        if (n <= 0) {
            if (++idle >= 2) {
                break;
            }
            continue;
        }
        idle = 0;
        total += (unsigned int)n;
        ts->bytes += (unsigned int)n;
        lr_ts_feed(ts, buf, n);
        if (h.content_length > 0 && total >= (unsigned int)h.content_length) {
            break;
        }
    }
    (void)k210_esp32_tcp_close();
    return 0;
}

/* ------------------------------------------------------------------ */
/* Main loop                                                          */
/* ------------------------------------------------------------------ */
int
k210_listenradio_run(void)
{
    static LR_PLAYLIST pl;
    static LR_TS ts;
    char current[LR_NAME_LEN];
    SYSTIM t0;
    SYSTIM t1;
    unsigned int seg_bytes = 0;
    int r;

    if (k210_aac_init() != 0) {
        return -1;
    }
    memset(&ts, 0, sizeof(ts));
    ts.audio_pid = 0x101;
    lr_stream_started = 0;
    lr_pcm_frames = 0;
    lr_segments = 0;
    lr_rate = 0;

    if (lr_fetch_chunklist(&pl) != 0) {
        syslog(LOG_ERROR, "ListenRadio chunklist failed");
        return -2;
    }
    syslog(LOG_NOTICE, "ListenRadio chunklist seq=%d count=%d",
           pl.media_seq, pl.count);
    if (pl.count >= 2) {
        int n = lr_strlen(pl.name[pl.count - 2]);
        if (n > LR_NAME_LEN - 1) {
            n = LR_NAME_LEN - 1;
        }
        for (int i = 0; i < n; i++) {
            current[i] = pl.name[pl.count - 2][i];
        }
        current[n] = '\0';
    }
    else {
        int n = lr_strlen(pl.name[pl.count - 1]);
        for (int i = 0; i < n; i++) {
            current[i] = pl.name[pl.count - 1][i];
        }
        current[n] = '\0';
    }
    syslog(LOG_NOTICE, "ListenRadio start %s", current);

    (void)get_tim(&t0);
    while (!k210_audio_stop_requested()) {
        r = lr_stream_segment(current, &ts);
        if (k210_audio_stop_requested()) {
            break;
        }
        if (r == 0) {
            lr_segments++;
            seg_bytes = ts.bytes;
        }
        else {
            syslog(LOG_WARNING, "ListenRadio segment %s error %d",
                   current, r);
            dly_tsk(500000U);
        }

        /* Wait until the next segment appears in the chunklist. */
        for (;;) {
            int idx = -1;

            if (k210_audio_stop_requested()) {
                break;
            }
            if (lr_fetch_chunklist(&pl) != 0) {
                dly_tsk(1000000U);
                continue;
            }
            for (int i = 0; i < pl.count; i++) {
                const char *a = pl.name[i];
                const char *b = current;
                int j = 0;

                while (a[j] != '\0' && b[j] != '\0' && a[j] == b[j]) {
                    j++;
                }
                if (a[j] == '\0' && b[j] == '\0') {
                    idx = i;
                    break;
                }
            }
            if (idx >= 0 && idx + 1 < pl.count) {
                int n = lr_strlen(pl.name[idx + 1]);
                if (n > LR_NAME_LEN - 1) {
                    n = LR_NAME_LEN - 1;
                }
                for (int i = 0; i < n; i++) {
                    current[i] = pl.name[idx + 1][i];
                }
                current[n] = '\0';
                break;
            }
            if (idx < 0) {
                int n = lr_strlen(pl.name[pl.count - 1]);
                if (n > LR_NAME_LEN - 1) {
                    n = LR_NAME_LEN - 1;
                }
                for (int i = 0; i < n; i++) {
                    current[i] = pl.name[pl.count - 1][i];
                }
                current[n] = '\0';
                break;
            }
            dly_tsk(1000000U);
        }

        (void)get_tim(&t1);
        if ((t1 - t0) > 5000000ULL) {
            unsigned int min_level = k210_amp_pcm_min_level();

            syslog(LOG_NOTICE,
                   "ListenRadio seg=%u bytes=%u ts=%u frames=%u err=%u",
                   lr_segments, seg_bytes, ts.bytes, ts.frames, ts.errors);
            syslog(LOG_NOTICE,
                   "ListenRadio pcm=%u under=%u level_min=%u next=%s",
                   lr_pcm_frames, k210_amp_pcm_underruns(),
                   (min_level == 0xFFFFFFFFU) ? 0U : min_level, current);
            t0 = t1;
        }
    }

    k210_amp_stream_stop();
    (void)k210_esp32_tcp_close();
    syslog(LOG_NOTICE, "ListenRadio stopped seg=%u ts=%u frames=%u err=%u",
           lr_segments, ts.bytes, ts.frames, ts.errors);
    return 0;
}
