/*
 * K210 WebRadio task
 *
 * hart0: HTTP MP3 stream -> minimp3 -> shared PCM ring
 * hart1: PCM ring -> I2S DMA (k210_amp.c / k210_i2s.c)
 */
#include <stdint.h>
#include <stddef.h>
#include <kernel.h>
#include <t_syslog.h>
#include "k210_webradio.h"
#include "k210_esp32.h"
#include "k210_mp3.h"
#include "k210_amp.h"
#include "minimp3.h"

void *memmove(void *dst, const void *src, size_t n);

#define WEBRADIO_HOST   "stream.radioparadise.com"
#define WEBRADIO_PATH   "/mp3-128"
#define WEBRADIO_PORT   80U

static volatile int webradio_request;
static volatile int webradio_running;
static volatile int webradio_stop;
static volatile int audio_mode;      /* 1 = MP3, 2 = ListenRadio HLS */

/* ------------------------------------------------------------------ */
/* Small string helpers                                               */
/* ------------------------------------------------------------------ */
static int
lower(int c)
{
    if (c >= 'A' && c <= 'Z') {
        return c + ('a' - 'A');
    }
    return c;
}

static const char *
find_ci(const char *hay, const char *needle)
{
    int i;
    int j;

    if (*needle == '\0') {
        return hay;
    }
    for (i = 0; hay[i] != '\0'; i++) {
        for (j = 0; needle[j] != '\0'; j++) {
            if (lower((unsigned char)hay[i + j])
                    != lower((unsigned char)needle[j])) {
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
parse_int(const char *p)
{
    int value = 0;

    while (*p == ' ' || *p == '\t') {
        p++;
    }
    while (*p >= '0' && *p <= '9') {
        value = value * 10 + (*p - '0');
        p++;
    }
    return value;
}

static int
header_int(const char *hdr, const char *key, int def)
{
    const char *p = find_ci(hdr, key);

    if (p == 0) {
        return def;
    }
    p += 0;
    while (*p != '\0' && *p != ':' && *p != '=') {
        p++;
    }
    if (*p == ':' || *p == '=') {
        p++;
    }
    return parse_int(p);
}

static char *
append_str(char *dst, const char *src)
{
    while (*src != '\0') {
        *dst++ = *src++;
    }
    *dst = '\0';
    return dst;
}

/* ------------------------------------------------------------------ */
/* Icecast metadata removal                                           */
/* ------------------------------------------------------------------ */
typedef struct {
    int metaint;
    int audio_left;
    int meta_left;
} ICY_STATE;

static int
icy_extract(const uint8_t *in, int n, uint8_t *out, int out_max,
            ICY_STATE *st)
{
    int i;
    int o = 0;

    for (i = 0; i < n; i++) {
        if (st->metaint == 0) {
            if (o < out_max) {
                out[o++] = in[i];
            }
        }
        else if (st->audio_left > 0) {
            if (o < out_max) {
                out[o++] = in[i];
            }
            st->audio_left--;
        }
        else if (st->meta_left > 0) {
            st->meta_left--;
            if (st->meta_left == 0) {
                st->audio_left = st->metaint;
            }
        }
        else {
            int len = (int)in[i] * 16;

            if (len == 0) {
                st->audio_left = st->metaint;
            }
            else {
                st->meta_left = len;
            }
        }
    }
    return o;
}

/* ------------------------------------------------------------------ */
/* Stream loop                                                        */
/* ------------------------------------------------------------------ */
static int
webradio_run(void)
{
    static char hdr[2048];
    static uint8_t raw[3800];
    static uint8_t mp3[32768];
    static int16_t pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
    static int16_t stereo[MINIMP3_MAX_SAMPLES_PER_FRAME * 2];
    char req[256];
    char *p;
    int hlen = 0;
    int header_done = 0;
    int body_off = 0;
    int body_len = 0;
    int mp3_len = 0;
    int metaint;
    int samplerate;
    int frames = 0;
    unsigned int pcm_frames = 0;
    unsigned int mp3_in = 0;
    unsigned int audio_bytes = 0;
    unsigned int decode_us = 0;
    unsigned int tcp_reads = 0;
    unsigned int tcp_bytes = 0;
    unsigned int tcp_min = 0xFFFFFFFFU;
    unsigned int tcp_max = 0;
    unsigned int tcp_zero = 0;
    int rate_checked = 0;
    int stream_started = 0;
    int idle = 0;
    ICY_STATE icy;
    K210_MP3_INFO info;
    SYSTIM t0;
    SYSTIM t1;
    SYSTIM d0;
    SYSTIM d1;
    int n;
    int i;

    info.frame_bytes = 0;
    info.channels = 0;
    info.hz = 0;
    info.bitrate_kbps = 0;
    info.layer = 0;

    if (k210_esp32_tcp_open(WEBRADIO_HOST, WEBRADIO_PORT) != 0) {
        return -1;
    }

    p = req;
    p = append_str(p, "GET ");
    p = append_str(p, WEBRADIO_PATH);
    p = append_str(p, " HTTP/1.0\r\nHost: ");
    p = append_str(p, WEBRADIO_HOST);
    p = append_str(p, "\r\nUser-Agent: K210-FMP3\r\n"
                      "Connection: close\r\n\r\n");
    if (k210_esp32_tcp_send(req, (unsigned int)(p - req)) <= 0) {
        (void)k210_esp32_tcp_close();
        return -2;
    }

    /* Read the HTTP response header. */
    while (!header_done && hlen < (int)sizeof(hdr) - 1) {
        n = k210_esp32_tcp_recv(raw, sizeof(raw), 5000U);
        if (n <= 0) {
            break;
        }
        for (i = 0; i < n && hlen < (int)sizeof(hdr) - 1; i++) {
            hdr[hlen++] = (char)raw[i];
        }
        hdr[hlen] = '\0';
        for (i = 0; i + 3 < hlen; i++) {
            if (hdr[i] == '\r' && hdr[i + 1] == '\n'
                    && hdr[i + 2] == '\r' && hdr[i + 3] == '\n') {
                header_done = 1;
                body_off = i + 4;
                break;
            }
        }
    }
    if (!header_done) {
        syslog(LOG_ERROR, "WebRadio no HTTP header");
        (void)k210_esp32_tcp_close();
        return -3;
    }

    body_len = hlen - body_off;
    if (body_len > (int)sizeof(raw)) {
        body_len = (int)sizeof(raw);
    }
    for (i = 0; i < body_len; i++) {
        raw[i] = (uint8_t)hdr[body_off + i];
    }
    hdr[body_off - 4] = '\0';

    metaint = header_int(hdr, "icy-metaint:", 0);
    samplerate = header_int(hdr, "samplerate=", 44100);
    if (samplerate != 48000 && samplerate != 44100) {
        samplerate = 44100;
    }
    if (find_ci(hdr, "audio/") == 0) {
        syslog(LOG_ERROR, "WebRadio not an audio stream");
        (void)k210_esp32_tcp_close();
        return -4;
    }
    syslog(LOG_NOTICE, "WebRadio header metaint=%d rate=%d",
           metaint, samplerate);
    if (hdr[0] != 'H') {
        syslog(LOG_WARNING, "WebRadio response is not HTTP");
    }

    k210_mp3_init();
    icy.metaint = metaint;
    icy.audio_left = metaint;
    icy.meta_left = 0;
    mp3_len = icy_extract(raw, body_len, mp3, sizeof(mp3), &icy);
    audio_bytes += (unsigned int)mp3_len;
    (void)get_tim(&t0);

    while (!webradio_stop) {
        if (mp3_len < 8192) {
            int avail = k210_esp32_tcp_avail();
            unsigned int want;

            if (avail < 0) {
                break;
            }
            /*
             * Read whatever is available immediately.  Waiting for a
             * large chunk lets the NINA/lwip 5.7 KB receive window
             * fill and can stall the sender; the TCP window is kept
             * open by draining it promptly.
             */
            if (avail <= 0) {
                tcp_zero++;
                idle++;
                if (idle > 2000) {
                    syslog(LOG_ERROR, "WebRadio stream idle timeout");
                    break;
                }
                dly_tsk(2000U);
                continue;
            }
            if (avail < 64) {
                dly_tsk(1000U);
                continue;
            }
            want = ((unsigned int)avail > sizeof(raw))
                   ? (unsigned int)sizeof(raw) : (unsigned int)avail;
            n = k210_esp32_tcp_recv(raw, want, 100U);
            if (n > 0) {
                int out;
                idle = 0;
                mp3_in += (unsigned int)n;
                tcp_reads++;
                tcp_bytes += (unsigned int)n;
                if ((unsigned int)n < tcp_min) {
                    tcp_min = (unsigned int)n;
                }
                if ((unsigned int)n > tcp_max) {
                    tcp_max = (unsigned int)n;
                }
                out = icy_extract(raw, n, mp3 + mp3_len,
                                  (int)sizeof(mp3) - mp3_len, &icy);
                mp3_len += out;
                audio_bytes += (unsigned int)out;
            }
            else if (n == 0) {
                continue;
            }
            else {
                break;
            }
        }

        (void)get_tim(&d0);
        n = k210_mp3_decode(mp3, mp3_len, pcm, &info);
        (void)get_tim(&d1);
        decode_us += (unsigned int)(d1 - d0);
        if (info.frame_bytes == 0) {
            if (mp3_len >= (int)sizeof(mp3) - 1) {
                memmove(mp3, mp3 + 1, (size_t)mp3_len - 1U);
                mp3_len--;
            }
            continue;
        }

        if (n > 0) {
            if (!rate_checked && info.hz > 0) {
                rate_checked = 1;
                if ((unsigned int)info.hz != (unsigned int)samplerate) {
                    syslog(LOG_NOTICE, "WebRadio I2S rate %d -> %d",
                           samplerate, info.hz);
                    if (stream_started) {
                        k210_amp_stream_stop();
                        if (k210_amp_stream_start((unsigned int)info.hz,
                                                  K210_WEBRADIO_VOLUME) != 0) {
                            break;
                        }
                    }
                    samplerate = info.hz;
                }
            }

            if (info.channels == 1) {
                for (i = 0; i < n; i++) {
                    stereo[2 * i] = pcm[i];
                    stereo[2 * i + 1] = pcm[i];
                }
            }
            else {
                for (i = 0; i < n * 2; i++) {
                    stereo[i] = pcm[i];
                }
            }

            while (k210_amp_pcm_free() < (unsigned int)n) {
                if (webradio_stop) {
                    break;
                }
                dly_tsk(2000U);
            }
            if (webradio_stop) {
                break;
            }
            pcm_frames += k210_amp_pcm_write(stereo, (unsigned int)n);

            /*
             * Prefill about 1.5 s of PCM before starting the I2S so
             * the first DMA buffers do not underrun.
             */
            if (!stream_started && pcm_frames >= 66150U) {
                if (k210_amp_stream_start((unsigned int)samplerate,
                                          K210_WEBRADIO_VOLUME) != 0) {
                    syslog(LOG_ERROR, "WebRadio AMP stream start failed");
                    break;
                }
                syslog(LOG_NOTICE, "WebRadio I2S start rate=%d", samplerate);
                stream_started = 1;
            }
        }

        if (info.frame_bytes > 0) {
            memmove(mp3, mp3 + info.frame_bytes,
                    (size_t)(mp3_len - info.frame_bytes));
            mp3_len -= info.frame_bytes;
            frames++;
        }

        (void)get_tim(&t1);
        if ((t1 - t0) > 5000000ULL) {
            unsigned int min_level = k210_amp_pcm_min_level();

            syslog(LOG_NOTICE, "WebRadio frames=%d pcm=%u under=%u",
                   frames, pcm_frames, k210_amp_pcm_underruns());
            syslog(LOG_NOTICE, "WebRadio tcp reads=%u bytes=%u zero=%u",
                   tcp_reads, tcp_bytes, tcp_zero);
            syslog(LOG_NOTICE, "WebRadio tcp min=%u max=%u level_min=%u",
                   (tcp_reads != 0U) ? tcp_min : 0U, tcp_max,
                   (min_level == 0xFFFFFFFFU) ? 0U : min_level);
            syslog(LOG_NOTICE, "WebRadio in=%u audio=%u dec_us=%u",
                   mp3_in, audio_bytes, decode_us);
            syslog(LOG_NOTICE, "WebRadio rate=%d ch=%d br=%d buf=%d",
                   info.hz, info.channels, info.bitrate_kbps, mp3_len);
            syslog(LOG_NOTICE, "WebRadio tor=%u",
                   k210_i2s_stream_overrun());
            t0 = t1;
        }
    }

    k210_amp_stream_stop();
    (void)k210_esp32_tcp_close();
    syslog(LOG_NOTICE, "WebRadio stopped frames=%d pcm=%u",
           frames, pcm_frames);
    return 0;
}

/* ------------------------------------------------------------------ */
/* TOPPERS task                                                       */
/* ------------------------------------------------------------------ */
int
k210_webradio_toggle(void)
{
    if (webradio_running) {
        webradio_stop = 1;
        return 0;
    }
    webradio_stop = 0;
    audio_mode = 1;
    webradio_request = 1;
    return 1;
}

int
k210_listenradio_toggle(void)
{
    if (webradio_running) {
        webradio_stop = 1;
        return 0;
    }
    webradio_stop = 0;
    audio_mode = 2;
    webradio_request = 1;
    return 1;
}

int
k210_audio_stop_requested(void)
{
    return webradio_stop;
}

int
k210_webradio_running(void)
{
    return webradio_running;
}

void
audio_task(EXINF exinf)
{
    (void)exinf;

    for (;;) {
        if (webradio_request && !webradio_running) {
            int r;

            webradio_running = 1;
            if (audio_mode == 2) {
                r = k210_listenradio_run();
            }
            else {
                r = webradio_run();
            }
            webradio_running = 0;
            webradio_request = 0;
            webradio_stop = 0;
            if (r != 0) {
                syslog(LOG_ERROR, "WebRadio failed (%d)", r);
            }
        }
        dly_tsk(20000U);
    }
}
