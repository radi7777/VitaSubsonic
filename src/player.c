#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "plat.h"
#include "player.h"
#include "stream.h"
#include "mp4.h"
#include "offline.h"
#include "pod.h"
#define ARDUINO 1                             /* sonst kennt aacdec.h den Mac nicht */
#include "../vendor/helix-aac/aacdec.h"
#include "sub.h"
#define DR_MP3_IMPLEMENTATION
#define DR_MP3_NO_STDIO
#include "../vendor/dr_mp3.h"
#define DR_FLAC_IMPLEMENTATION
#define DR_FLAC_NO_STDIO
#define DR_FLAC_NO_OGG
#include "../vendor/dr_flac.h"

#define INBUF 16384
#define RING  8192
enum { MP3, FLAC, CONVERTED, RADIO, M4A };     /* RADIO: MP3 oder AAC, sagt der Sender; M4A nur eigene Dateien */

typedef struct {                              /* ein geoeffneter Titel */
    Stream st;
    Track t;
    int used, kind, broken;
    drmp3dec mp3;
    unsigned char in[INBUF];
    int inlen, inpos, skip;
    long long audio0;                         /* hier beginnt die Musik in der Datei */
    long xing_bytes;
    long long left;                           /* so viele Werte noch, -1 = bis zum Ende */
    int frames, delay, pad, has_toc;
    unsigned char toc[100];
    drflac *fl;
    HAACDecoder aac;                          /* bleibt erhalten, gut 80 KB */
    int is_aac;
    Mp4 mp4;
    int frame, fresh;                         /* fresh: skip und left noch nicht bestimmt */
    int rate, ch;
    double start, dur;
    long long done;
} Dec;

static Dec dec[2];
static int cur;
static short pcm[DRMP3_MAX_SAMPLES_PER_FRAME * 4], out[AUDIO_N * 2];
static int nout, out_rate;
static short ring[RING];
static volatile unsigned ringpos;

static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake = PTHREAD_COND_INITIALIZER;
static struct {                               /* Auftraege, geschuetzt durch m */
    int play, stop, seek, paused, has_next, next_tag;
    double from;
    Track t, next;
    PlayerState s;
} q;

/* ---------------------------------------------------------------- MP3 */

static void fill(Dec *d)
{
    if (d->inpos) {
        memmove(d->in, d->in + d->inpos, (size_t)(d->inlen - d->inpos));
        d->inlen -= d->inpos; d->inpos = 0;
    }
    if (d->inlen < INBUF / 2) d->inlen += stream_read(&d->st, d->in + d->inlen, INBUF / 2);
}
static unsigned be32(const unsigned char *p) { return (unsigned)p[0] << 24 | (unsigned)p[1] << 16 | (unsigned)p[2] << 8 | p[3]; }

static void mp3_head(Dec *d)                  /* ID3 ueberspringen, Xing/LAME auswerten */
{
    drmp3dec_frame_info fi;
    long long at = 0;
    fill(d);
    while (d->inlen - d->inpos >= 10 && !memcmp(d->in + d->inpos, "ID3", 3)) {
        unsigned char *h = d->in + d->inpos;
        long n = 10 + ((h[6] & 127L) << 21 | (h[7] & 127L) << 14 | (h[8] & 127L) << 7 | (h[9] & 127L));
        at += n;
        if (n < d->inlen - d->inpos) d->inpos += (int)n;
        else { d->inlen = d->inpos = 0; stream_seek(&d->st, at); }
        fill(d);
    }
    d->audio0 = at;
    drmp3dec_init(&d->mp3);
    if (drmp3dec_decode_frame(&d->mp3, d->in, d->inlen, pcm, &fi) > 0 && fi.frame_bytes > 40) {
        for (int i = 0; i + 160 < fi.frame_bytes && i + 160 < d->inlen; i++) {
            unsigned char *x = d->in + i;
            unsigned fl;
            int spf = fi.sample_rate >= 32000 ? 1152 : 576;
            if (memcmp(x, "Xing", 4) && memcmp(x, "Info", 4)) continue;
            fl = be32(x + 4); x += 8;
            if (fl & 1) { d->frames = (int)be32(x); x += 4; }
            if (fl & 2) { d->xing_bytes = (long)be32(x); x += 4; }
            if (fl & 4) { memcpy(d->toc, x, 100); d->has_toc = 1; x += 100; }
            if (fl & 8) x += 4;
            if (x + 24 <= d->in + fi.frame_bytes && (!memcmp(x, "LAME", 4) || !memcmp(x, "Lavc", 4) || !memcmp(x, "Lavf", 4))) {
                d->delay = x[21] << 4 | x[22] >> 4;
                d->pad = (x[22] & 15) << 8 | x[23];
            }
            if (d->frames > 0) {
                d->dur = (double)d->frames * spf / fi.sample_rate;
                d->left = (long long)d->frames * spf - d->delay - d->pad;
                d->skip = d->delay + 529;
            }
            d->inpos = fi.frame_bytes;        /* diese Angaben sind keine Musik */
            break;
        }
        /* Folgen: Die Dauer im Feed stimmt wegen eingespielter Werbung oft nicht, dann laege die gemerkte Stelle daneben. */
        if (!d->frames && IS_POD(&d->t) && fi.bitrate_kbps && d->st.size > d->audio0) d->dur = (double)(d->st.size - d->audio0) / (fi.bitrate_kbps * 125.);
    }
    drmp3dec_init(&d->mp3);
}
static int mp3_read(Dec *d)
{
    for (int bad = 0; bad < 200; ) {
        drmp3dec_frame_info fi;
        int n, have;
        fill(d);
        have = d->inlen - d->inpos;
        if (!have) return 0;
        n = drmp3dec_decode_frame(&d->mp3, d->in + d->inpos, have, pcm, &fi);
        d->inpos += fi.frame_bytes;
        if (n > 0) {
            int k = d->skip < n ? d->skip : n;
            d->rate = fi.sample_rate; d->ch = fi.channels;
            d->skip -= k; n -= k;
            if (!n) continue;
            if (k) memmove(pcm, pcm + k * d->ch, (size_t)(n * d->ch) * sizeof(short));
            if (d->left >= 0) { if (n > d->left) n = (int)d->left; d->left -= n; }
            return n;
        }
        if (!fi.frame_bytes) {                /* kein ganzer Rahmen mehr: Ende oder Muell */
            if (have < INBUF / 2 || stream_loaded(&d->st)) return 0;
            d->inpos += have / 2; bad++;
        }
    }
    return 0;
}
static void mp3_seek(Dec *d, double sec)
{
    double f = d->dur > 0 ? sec / d->dur : 0;
    long long len = (d->xing_bytes ? d->xing_bytes : d->st.size - d->audio0), at;
    if (f < 0) f = 0;
    if (f > .999) f = .999;
    if (d->has_toc) {
        int i = (int)(f * 100);
        double a = d->toc[i], b = i < 99 ? d->toc[i + 1] : 256;
        at = (long long)((a + (b - a) * (f * 100 - i)) / 256 * (double)len);
    } else at = (long long)(f * (double)len);
    stream_seek(&d->st, d->audio0 + at);
    d->inlen = d->inpos = 0;
    d->skip = sec > 0 || !d->frames ? 0 : d->delay + 529;
    d->left = d->frames && sec <= 0 ? (long long)(d->dur * d->rate) - d->delay - d->pad : -1;
    drmp3dec_init(&d->mp3);
}

/* ---------------------------------------------------------------- Radio */

static int aac_read(Dec *d)
{
    for (int bad = 0; bad < 400; bad++) {
        AACFrameInfo fi;
        unsigned char *p;
        int left, at, n;
        fill(d);
        left = d->inlen - d->inpos;
        if (left < 8) return 0;
        p = d->in + d->inpos;
        at = AACFindSyncWord(p, left);
        if (at < 0) { d->inpos = d->inlen - 1; continue; }
        p += at; left -= at;
        n = AACDecode(d->aac, &p, &left, pcm);
        if (n) { d->inpos = (int)(p - d->in) + (d->in + d->inpos + at == p); continue; }     /* ein Byte weiter suchen */
        d->inpos = (int)(p - d->in);
        AACGetLastFrameInfo(d->aac, &fi);
        if (fi.nChans < 1 || fi.outputSamps < 1) continue;
        d->rate = fi.sampRateOut; d->ch = fi.nChans;
        return fi.outputSamps / fi.nChans;
    }
    return 0;
}
static void radio_head(Dec *d)
{
    const char *t = d->st.ctype;
    fill(d);
    d->is_aac = strstr(t, "aac") != NULL || strstr(t, "mp4") != NULL;
    if (!d->is_aac && !strstr(t, "mpeg") && !strstr(t, "mp3")) {      /* der Sender sagt nichts: nachsehen */
        for (int i = 0; i + 1 < d->inlen; i++)
            if (d->in[i] == 0xFF && (d->in[i + 1] & 0xE0) == 0xE0) { d->is_aac = (d->in[i + 1] & 0xF6) == 0xF0; break; }
    }
    if (d->is_aac) { AACFreeDecoder(d->aac); d->aac = AACInitDecoder(); }      /* frisch: er merkt sich, ob es M4A war */
    drmp3dec_init(&d->mp3);
}

/* ---------------------------------------------------------------- M4A */

static int m4a_open(Dec *d)
{
    FILE *f = fopen(d->t.url, "rb");
    AACFrameInfo fi;
    int r;
    if (!f) return -1;
    mp4_close(&d->mp4);
    r = mp4_open(&d->mp4, f, 1);
    fclose(f);
    if (r) return -1;
    AACFreeDecoder(d->aac);
    if (!(d->aac = AACInitDecoder())) return -1;
    memset(&fi, 0, sizeof(fi));
    fi.nChans = d->mp4.ch; fi.sampRateCore = d->mp4.rate; fi.profile = AAC_PROFILE_LC;
    if (AACSetRawBlockParams(d->aac, 0, &fi)) return -1;
    d->dur = d->mp4.dur; d->rate = d->mp4.rate; d->ch = d->mp4.ch;
    d->frame = 0; d->fresh = 1;
    return 0;
}
static int m4a_read(Dec *d)
{
    static unsigned char b[8192 + 64];
    for (int bad = 0; bad < 400 && d->frame < d->mp4.n; ) {
        const int size = (int)d->mp4.size[d->frame], i = d->frame;
        unsigned char *p = b;
        int left = size, n;
        AACFrameInfo fi;
        if (size < 1 || size > 8192) { d->frame++; bad++; continue; }
        if (d->st.rpos != d->mp4.off[i]) stream_seek(&d->st, d->mp4.off[i]);
        if (stream_read(&d->st, b, size) < size) return 0;
        memset(b + size, 0, 64);
        d->frame++;
        if (AACDecode(d->aac, &p, &left, pcm)) { bad++; continue; }
        AACGetLastFrameInfo(d->aac, &fi);
        if (fi.nChans < 1 || fi.outputSamps < 1) { bad++; continue; }
        d->rate = fi.sampRateOut; d->ch = fi.nChans;
        n = fi.outputSamps / fi.nChans;
        if (d->fresh) { d->fresh = 0; d->skip = (int)((double)d->mp4.lead / d->mp4.scale * d->rate); d->left = (long long)(d->dur * d->rate); }
        if (d->skip) {
            const int k = d->skip < n ? d->skip : n;
            d->skip -= k; n -= k;
            if (!n) continue;
            memmove(pcm, pcm + k * d->ch, (size_t)(n * d->ch) * sizeof(short));
        }
        if (d->left >= 0) { if (n > d->left) n = (int)d->left; d->left -= n; }
        return n;
    }
    return 0;
}
static void m4a_seek(Dec *d, double sec)
{
    d->frame = (int)((sec * d->mp4.scale + d->mp4.lead) / d->mp4.step);
    if (d->frame >= d->mp4.n) d->frame = d->mp4.n - 1;
    d->fresh = sec <= 0; d->skip = 0; d->left = -1;
    if (d->fresh) d->frame = 0;
    AACFlushCodec(d->aac);
}

/* ---------------------------------------------------------------- FLAC */

static size_t fl_read(void *u, void *p, size_t n)
{
    int got = stream_read(&((Dec *)u)->st, p, (int)n);
    if (got < (int)n && ((Dec *)u)->st.interrupt) ((Dec *)u)->broken = 1;
    return (size_t)got;
}
static drflac_bool32 fl_seek(void *u, int off, drflac_seek_origin o)
{
    Stream *s = &((Dec *)u)->st;
    long long to = o == DRFLAC_SEEK_SET ? off : o == DRFLAC_SEEK_CUR ? s->rpos + off : s->size + off;
    if (to < 0 || (s->size && to > s->size) || (o == DRFLAC_SEEK_END && !s->size)) return DRFLAC_FALSE;
    stream_seek(s, to);
    return DRFLAC_TRUE;
}
static drflac_bool32 fl_tell(void *u, drflac_int64 *c) { *c = ((Dec *)u)->st.rpos; return DRFLAC_TRUE; }

static int fl_open(Dec *d)
{
    if (d->fl) drflac_close(d->fl);
    d->broken = 0;
    d->fl = drflac_open(fl_read, fl_seek, fl_tell, d, NULL);
    if (!d->fl || d->fl->channels > 8) return -1;
    d->rate = (int)d->fl->sampleRate; d->ch = d->fl->channels;
    if (d->fl->totalPCMFrameCount) d->dur = (double)d->fl->totalPCMFrameCount / d->rate;
    return 0;
}

/* ---------------------------------------------------------------- gemeinsam */

static void dec_close(Dec *d)
{
    if (!d->used) return;
    stream_close(&d->st);
    if (d->fl) drflac_close(d->fl);
    d->fl = NULL;
    mp4_close(&d->mp4);
    d->used = 0;
}
static void dec_url(Dec *d, double from)
{
    char x[200], url[1024];
    if (d->kind == RADIO) { stream_open(&d->st, d->t.url, ST_LIVE); return; }
    if (IS_POD(&d->t)) {                        /* abbestellt: die leere Datei meldet den Fehler */
        if (pod_file(&d->t, url, sizeof(url)) && pod_url(&d->t, url, sizeof(url))) strcpy(url, "-");
        stream_open(&d->st, url, ST_RANGE);
        return;
    }
    if (IS_FILE(&d->t)) { stream_open(&d->st, d->t.url, ST_RANGE); return; }
    if (!offline_file(&d->t, url, sizeof(url))) {       /* liegt auf der Karte */
        d->kind = !strcmp(url + strlen(url) - 4, "flac") ? FLAC : MP3;            /* je nach Einstellung umgewandelt gesichert */
        stream_open(&d->st, url, ST_RANGE);
        return;
    }
    if (d->kind == CONVERTED)
        snprintf(x, sizeof(x), "&id=%s&format=mp3&maxBitRate=256&timeOffset=%d", d->t.id, (int)from);
    else snprintf(x, sizeof(x), "&id=%s&format=raw", d->t.id);
    sub_url(url, sizeof(url), "stream", x);
    stream_open(&d->st, url, d->kind != CONVERTED ? ST_RANGE : ST_ONCE);
}
/* Nur die Verbindung; der Kopf wird gelesen, wenn der Titel dran ist. */
static void dec_open(Dec *d, const Track *t, double from)
{
    dec_close(d);
    d->t = *t;
    d->kind = IS_RADIO(t) ? RADIO : IS_FILE(t) && !strcmp(t->suffix, "m4a") ? M4A : !strcmp(t->suffix, "mp3") ? MP3 : !strcmp(t->suffix, "flac") ? FLAC : CONVERTED;
    d->inlen = d->inpos = d->skip = d->frames = d->delay = d->pad = d->has_toc = d->broken = 0;
    d->xing_bytes = 0; d->audio0 = 0; d->left = -1; d->rate = 44100; d->ch = 2;
    d->start = 0; d->done = 0; d->dur = t->secs;
    d->used = 1;
    dec_url(d, from);
}
static void dec_seek(Dec *d, double sec)
{
    if (d->dur > 0 && sec > d->dur - 1) sec = d->dur - 1;
    if (sec < 0) sec = 0;
    if (d->kind == RADIO) return;
    d->done = 0;
    d->start = sec;
    if (d->kind == MP3) mp3_seek(d, sec);
    else if (d->kind == M4A) { if (d->mp4.n) m4a_seek(d, sec); }
    else if (d->kind == FLAC) {
        if (d->broken || !d->fl) { stream_seek(&d->st, 0); if (fl_open(d)) return; }
        if (!drflac_seek_to_pcm_frame(d->fl, (drflac_uint64)(sec * d->rate))) d->start = 0;
    } else {
        d->start = (int)sec;
        d->inlen = d->inpos = d->skip = 0; d->left = -1;
        dec_url(d, sec);
        drmp3dec_init(&d->mp3);
    }
}
static int dec_start(Dec *d, double from)
{
    if (d->kind == FLAC) { if (fl_open(d)) return -1; }
    else if (d->kind == RADIO) { radio_head(d); return d->is_aac && !d->aac ? -1 : 0; }
    else if (d->kind == MP3) mp3_head(d);
    else if (d->kind == M4A) { if (m4a_open(d)) return -1; }
    else { drmp3dec_init(&d->mp3); d->start = (int)from; return 0; }
    if (from > 0) dec_seek(d, from);
    return 0;
}
static int dec_read(Dec *d)                   /* Werte in pcm, 0 = Ende */
{
    int n = d->kind == FLAC ? (d->fl ? (int)drflac_read_pcm_frames_s16(d->fl, (drflac_uint64)(sizeof(pcm) / sizeof(short) / (size_t)d->ch < 1024 ? sizeof(pcm) / sizeof(short) / (size_t)d->ch : 1024), pcm) : 0)
                            : d->kind == M4A ? m4a_read(d) : d->kind == RADIO && d->is_aac ? aac_read(d) : mp3_read(d);
    d->done += n;
    return n;
}

static void flush(void)
{
    if (!nout) return;
    memset(out + nout * 2, 0, (size_t)(AUDIO_N - nout) * 2 * sizeof(short));
    plat_audio_out(out_rate, out);
    nout = 0;
}
static void push(const Dec *d, int n)
{
    int step = d->rate > 96000 ? 4 : d->rate > 48000 ? 2 : 1, rate = d->rate / step;
    if (rate != out_rate) { flush(); out_rate = rate; }
    for (int i = 0; i + step <= n; i += step) {
        int l = 0, r = 0;
        for (int k = 0; k < step; k++) {
            const short *p = pcm + (i + k) * d->ch;
            l += p[0]; r += d->ch > 1 ? p[1] : p[0];
        }
        l /= step; r /= step;
        out[nout * 2] = (short)l; out[nout * 2 + 1] = (short)r;
        ring[ringpos % RING] = (short)((l + r) / 2); ringpos++;
        if (++nout == AUDIO_N) { plat_audio_out(out_rate, out); nout = 0; }
    }
}

static void fail(const Dec *d)
{
    snprintf(q.s.error, sizeof(q.s.error), "%s", d->st.msg[0] ? d->st.msg : "This file cannot be played");
    q.s.active = 0; q.s.ended = 1;
}

static void *run(void *arg)
{
    (void)arg;
    plat_audio_thread();
    pthread_mutex_lock(&m);
    for (;;) {
        Dec *d = &dec[cur], *nx = &dec[cur ^ 1];
        int n;

        if (q.play) {
            Track t = q.t;
            double from = q.from;
            q.play = q.seek = 0;
            stream_interrupt(&d->st, 0); stream_interrupt(&nx->st, 0);
            pthread_mutex_unlock(&m);
            nout = 0;
            if (nx->used && !strcmp(nx->t.id, t.id) && from <= 0) { dec_close(d); cur ^= 1; d = nx; }   /* schon geladen */
            else { dec_close(nx); dec_open(d, &t, from); }
            n = dec_start(d, from);
            pthread_mutex_lock(&m);
            if (q.play || q.stop) continue;
            if (n) { fail(d); continue; }
            q.s.dur = d->dur;
            continue;                         /* cur kann gewechselt haben: d und nx neu holen */
        }
        if (q.stop) {
            q.stop = 0;
            pthread_mutex_unlock(&m);
            stream_interrupt(&d->st, 0); stream_interrupt(&nx->st, 0);
            dec_close(d); dec_close(nx); nout = 0;
            pthread_mutex_lock(&m);
            continue;
        }
        if (q.seek && q.s.active) {
            double to = q.from;
            q.seek = 0;
            stream_interrupt(&d->st, 0); stream_interrupt(&nx->st, 0);
            pthread_mutex_unlock(&m);
            nout = 0;
            dec_seek(d, to);
            pthread_mutex_lock(&m);
            if (!q.seek && !q.play) q.s.pos = d->start;
            continue;
        }
        if (!q.s.active || q.paused) { pthread_cond_wait(&wake, &m); continue; }

        /* Den naechsten Titel erst holen, wenn dieser ganz da ist. */
        if (q.has_next && (!nx->used || strcmp(nx->t.id, q.next.id)) && stream_loaded(&d->st)) {
            Track t = q.next;
            pthread_mutex_unlock(&m);
            dec_open(nx, &t, 0);
            pthread_mutex_lock(&m);
            continue;
        }
        pthread_mutex_unlock(&m);
        n = dec_read(d);
        if (!n && d->kind == RADIO && !d->st.error && !d->st.interrupt) {       /* Muell im Strom, kein Ende */
            plat_sleep_ms(50);
            pthread_mutex_lock(&m);
            continue;
        }
        if (n) push(d, n);
        pthread_mutex_lock(&m);
        if (q.play || q.stop || q.seek) continue;
        if (n) { q.s.pos = d->start + (double)d->done / d->rate; q.s.dur = d->dur; continue; }

        if (d->st.error) { fail(d); continue; }
        if (!d->done && d->start <= 0) { fail(d); continue; }
        if (!q.has_next) {
            pthread_mutex_unlock(&m); flush(); pthread_mutex_lock(&m);
            if (!q.play && !q.has_next) { q.s.active = 0; q.s.ended = 1; }
            continue;
        }
        {
            Track t = q.next;
            q.s.tag = q.next_tag; q.s.pos = 0; q.s.dur = t.secs;
            q.has_next = 0;
            pthread_mutex_unlock(&m);
            if (!nx->used || strcmp(nx->t.id, t.id)) dec_open(nx, &t, 0);
            dec_close(d);
            cur ^= 1;
            n = dec_start(nx, 0);
            pthread_mutex_lock(&m);
            if (n && !q.play) fail(nx);
        }
    }
    return NULL;
}

int player_init(void)
{
    pthread_t t;
    pthread_attr_t a;
    if (stream_init(&dec[0].st) || stream_init(&dec[1].st)) return -1;
    plat_log("strom ok");
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 256 * 1024);
    return pthread_create(&t, &a, run, NULL);
}
static void kick(void)                        /* m ist gesperrt */
{
    stream_interrupt(&dec[0].st, 1); stream_interrupt(&dec[1].st, 1);
    pthread_cond_signal(&wake);
}
void player_play(const Track *t, int tag, double from, int paused)
{
    pthread_mutex_lock(&m);
    q.t = *t; q.from = from; q.play = 1; q.stop = q.seek = 0; q.has_next = 0; q.paused = paused;
    memset(&q.s, 0, sizeof(q.s));
    q.s.tag = tag; q.s.active = 1; q.s.pos = from; q.s.dur = t->secs;
    kick();
    pthread_mutex_unlock(&m);
}
void player_next(const Track *t, int tag)
{
    pthread_mutex_lock(&m);
    q.has_next = t != NULL;
    if (t) { q.next = *t; q.next_tag = tag; }
    pthread_mutex_unlock(&m);
}
void player_pause(int on)
{
    pthread_mutex_lock(&m);
    q.paused = on;
    pthread_cond_signal(&wake);
    pthread_mutex_unlock(&m);
}
void player_seek(double sec)
{
    pthread_mutex_lock(&m);
    if (q.s.active) {
        if (!q.play) { q.seek = 1; kick(); }
        q.from = q.s.pos = sec;
    }
    pthread_mutex_unlock(&m);
}
void player_stop(void)
{
    pthread_mutex_lock(&m);
    q.stop = 1; q.play = q.seek = q.has_next = 0;
    memset(&q.s, 0, sizeof(q.s));
    kick();
    pthread_mutex_unlock(&m);
}
void player_state(PlayerState *s)
{
    pthread_mutex_lock(&m);
    *s = q.s;
    s->paused = q.paused;
    snprintf(s->title, sizeof(s->title), "%s", q.s.active ? dec[cur].st.title : "");
    s->buffering = q.s.active && !q.paused && dec[cur].st.waiting;
    pthread_mutex_unlock(&m);
}
void player_pcm(short *o, int n)
{
    unsigned e = ringpos;
    for (int i = 0; i < n; i++) o[i] = ring[(e - (unsigned)n + (unsigned)i) % RING];
}
