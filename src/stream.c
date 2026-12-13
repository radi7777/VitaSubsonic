#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "net.h"
#include "plat.h"
#include "stream.h"
#define KEEP (1 << 20)                       /* so viel bleibt hinter der Lesestelle liegen */

typedef struct {
    Stream *s; CURL *curl; int gen, first; long long skip;
    int metaint, left, want, nmeta;          /* ICY: alle metaint Bytes steht ein Textblock im Strom */
    char meta[4081], list[2048]; int nlist, playlist;
} Load;

static int is_file(const char *u) { return strncmp(u, "http://", 7) && strncmp(u, "https://", 8); }

static void title_from(Load *l)              /* StreamTitle='...'; */
{
    char *a = strstr(l->meta, "StreamTitle='"), *e;
    if (!a || !(e = strstr(a += 13, "';"))) return;
    *e = 0;
    pthread_mutex_lock(&l->s->m);
    if (l->s->gen == l->gen) {
        size_t n = 0;                        /* meist UTF-8, sonst Latin-1 */
        int utf = 1;
        for (unsigned char *p = (unsigned char *)a; *p; p++) {
            if (*p < 0x80) continue;
            if (*p >= 0xC2 && *p < 0xE0 && (p[1] & 0xC0) == 0x80) p++;
            else if (*p >= 0xE0 && *p < 0xF0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) p += 2;
            else { utf = 0; break; }
        }
        for (unsigned char *p = (unsigned char *)a; *p && n + 4 < sizeof(l->s->title); p++) {
            if (utf || *p < 0x80) l->s->title[n++] = (char)*p;
            else { l->s->title[n++] = (char)(0xC0 | *p >> 6); l->s->title[n++] = (char)(0x80 | (*p & 63)); }
        }
        l->s->title[n] = 0;
    }
    pthread_mutex_unlock(&l->s->m);
}
static size_t on_header(char *d, size_t a, size_t b, void *u)
{
    Load *l = u;
    char h[64];
    size_t n = a * b < 63 ? a * b : 63;
    memcpy(h, d, n); h[n] = 0;
    if (!strncasecmp(h, "icy-metaint:", 12)) l->metaint = l->left = atoi(h + 12);
    if (!strncasecmp(h, "HTTP/", 5)) l->metaint = l->left = 0;
    return a * b;
}

static size_t push(char *d, size_t n, Load *l)
{
    Stream *s = l->s;
    size_t left = n;

    pthread_mutex_lock(&s->m);
    if (l->first) {
        long st = 0;
        char *ct = NULL;
        curl_off_t len = -1;
        l->first = 0;
        curl_easy_getinfo(l->curl, CURLINFO_RESPONSE_CODE, &st);
        curl_easy_getinfo(l->curl, CURLINFO_CONTENT_TYPE, &ct);
        curl_easy_getinfo(l->curl, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &len);
        if (s->gen == l->gen && s->live && ct) {
            snprintf(s->ctype, sizeof(s->ctype), "%s", ct);
            if (strstr(ct, "mpegurl") || strstr(ct, "scpls")) l->playlist = 1;
            else if (!strncmp(ct, "video/", 6) || strstr(ct, "ogg") || strstr(ct, "flac") || strstr(ct, "html") || strstr(ct, "json")) {
                s->error = 1;
                snprintf(s->msg, sizeof(s->msg), "This station's format is not supported");
            }
        } else if (s->gen == l->gen && ct && (strstr(ct, "json") || strstr(ct, "xml") || strstr(ct, "html"))) {
            /* Subsonic meldet Fehler mit Status 200 und einem Text statt Musik */
            s->error = 1;
            snprintf(s->msg, sizeof(s->msg), "Server cannot play this track");
        }
        if (st == 206) l->skip = 0;          /* sonst hat der Server Range uebergangen */
        if (len > 0 && s->resumable) s->size = len + (st == 206 ? s->end : 0);
    }
    if (l->playlist) {                       /* .m3u/.pls: erst nur sammeln */
        size_t k = sizeof(l->list) - 1 - (size_t)l->nlist;
        if (k > n) k = n;
        memcpy(l->list + l->nlist, d, k);
        l->nlist += (int)k;
        pthread_mutex_unlock(&s->m);
        return n;
    }
    while (left && s->gen == l->gen && !s->error) {
        long long space;
        size_t k, at;
        if (l->skip) {
            k = l->skip < (long long)left ? (size_t)l->skip : left;
            l->skip -= (long long)k; d += k; left -= k;
            continue;
        }
        space = STREAM_CAP - KEEP - (s->end - s->rpos);
        if (space <= 0) { pthread_cond_wait(&s->c, &s->m); continue; }
        at = (size_t)(s->end % STREAM_CAP);
        k = left;
        if ((long long)k > space) k = (size_t)space;
        if (k > STREAM_CAP - at) k = STREAM_CAP - at;
        memcpy(s->buf + at, d, k);
        s->end += (long long)k; d += k; left -= k;
        if (s->end - s->base > STREAM_CAP) s->base = s->end - STREAM_CAP;
        pthread_cond_broadcast(&s->c);
    }
    pthread_mutex_unlock(&s->m);
    return left ? 0 : n;
}

static size_t on_data(char *d, size_t a, size_t b, void *u)
{
    Load *l = u;
    size_t n = a * b, at = 0;
    if (!l->metaint) return push(d, n, l);
    while (at < n) {
        if (l->left) {
            size_t k = n - at < (size_t)l->left ? n - at : (size_t)l->left;
            if (push(d + at, k, l) != k) return 0;
            at += k; l->left -= (int)k;
            if (!l->left) l->want = -1;      /* als naechstes kommt die Laenge */
        } else if (l->want < 0) {
            l->want = (unsigned char)d[at++] * 16; l->nmeta = 0;
            if (!l->want) l->left = l->metaint;
        } else {
            size_t k = n - at < (size_t)(l->want - l->nmeta) ? n - at : (size_t)(l->want - l->nmeta);
            memcpy(l->meta + l->nmeta, d + at, k);
            at += k; l->nmeta += (int)k;
            if (l->nmeta == l->want) { l->meta[l->nmeta] = 0; title_from(l); l->left = l->metaint; l->want = 0; }
        }
    }
    return n;
}

static void read_file(Load *l, const char *path, long long from)     /* Album von der Karte */
{
    Stream *s = l->s;
    FILE *f = fopen(path, "rb");
    char *b = malloc(65536);
    size_t n = 0;
    int ok = 0;
    if (f && b) {
        fseek(f, 0, SEEK_END);
        pthread_mutex_lock(&s->m);
        if (s->gen == l->gen) s->size = ftell(f);
        pthread_mutex_unlock(&s->m);
        fseek(f, (long)from, SEEK_SET);
        l->first = 0; l->skip = 0;
        while ((n = fread(b, 1, 65536, f)) > 0 && push(b, n, l) == n) ;
        ok = !ferror(f);
    }
    if (f) fclose(f);
    free(b);
    pthread_mutex_lock(&s->m);
    if (s->gen == l->gen && !n) {
        s->eof = ok; s->error = !ok;
        if (!ok) snprintf(s->msg, sizeof(s->msg), "File on the memory card cannot be read");
        pthread_cond_broadcast(&s->c);
    }
    pthread_mutex_unlock(&s->m);
}

static int entry(const char *t, char *out, size_t size)       /* erste Adresse einer .m3u/.pls */
{
    for (; (t = strstr(t, "http")); t++) {
        size_t n = strcspn(t, "\r\n \t\"");
        if ((strncmp(t, "http://", 7) && strncmp(t, "https://", 8)) || n >= size) continue;
        memcpy(out, t, n); out[n] = 0;
        return 0;
    }
    return -1;
}

/* bricht auch schon beim Verbinden ab, wenn inzwischen etwas anderes geladen werden soll */
static int on_progress(void *u, curl_off_t a, curl_off_t b, curl_off_t c, curl_off_t d)
{
    Load *l = u;
    int r;
    (void)a; (void)b; (void)c; (void)d;
    pthread_mutex_lock(&l->s->m);
    r = l->s->gen != l->gen;
    pthread_mutex_unlock(&l->s->m);
    return r;
}

static void *loader(void *arg)
{
    Stream *s = arg;
    CURL *c = curl_easy_init();
    int tries = 0, last = -1;

    for (;;) {
        Load l;
        struct curl_slist *hdr = NULL;
        char url[1024], range[40];
        int live;
        long long from;
        long st = 0;
        CURLcode rc;

        memset(&l, 0, sizeof(l));
        l.s = s; l.curl = c; l.first = 1;
        pthread_mutex_lock(&s->m);
        while (!s->active || s->eof || s->error) pthread_cond_wait(&s->c, &s->m);
        l.gen = s->gen;
        if (l.gen != last) { tries = 0; last = l.gen; }
        live = s->live;
        from = l.skip = live ? 0 : s->end;
        memcpy(url, s->url, sizeof(url));
        pthread_mutex_unlock(&s->m);

        if (is_file(url)) { read_file(&l, url, from); continue; }
        net_prepare(c);
        curl_easy_setopt(c, CURLOPT_URL, url);
        curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, on_data);
        curl_easy_setopt(c, CURLOPT_WRITEDATA, &l);
        curl_easy_setopt(c, CURLOPT_FAILONERROR, 1L);
        curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, on_progress);
        curl_easy_setopt(c, CURLOPT_XFERINFODATA, &l);
        curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
        if (from) {
            snprintf(range, sizeof(range), "%lld-", from);
            curl_easy_setopt(c, CURLOPT_RANGE, range);
        }
        if (live) {
            curl_easy_setopt(c, CURLOPT_HTTP200ALIASES, hdr = curl_slist_append(hdr, "ICY 200 OK"));
            curl_easy_setopt(c, CURLOPT_HEADERFUNCTION, on_header);
            curl_easy_setopt(c, CURLOPT_HEADERDATA, &l);
        }
        struct curl_slist *icy = live ? curl_slist_append(NULL, "Icy-MetaData: 1") : NULL;
        if (icy) curl_easy_setopt(c, CURLOPT_HTTPHEADER, icy);
        rc = curl_easy_perform(c);
        curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &st);
        if (hdr || icy) {
            curl_easy_setopt(c, CURLOPT_HTTP200ALIASES, NULL);
            curl_easy_setopt(c, CURLOPT_HTTPHEADER, NULL);
            curl_slist_free_all(hdr); curl_slist_free_all(icy);
        }

        pthread_mutex_lock(&s->m);
        if (s->gen == l.gen && s->active && !s->error) {
            if (live && l.playlist) {
                l.list[l.nlist] = 0;
                if (++tries > 3 || strstr(l.list, "#EXT-X-") || entry(l.list, s->url, sizeof(s->url))) {
                    s->error = 1;
                    snprintf(s->msg, sizeof(s->msg), "This station's format is not supported");
                    pthread_cond_broadcast(&s->c);
                }
                pthread_mutex_unlock(&s->m);
                continue;
            }
            if (live) {                      /* Sender reissen ab: neu verbinden und anhaengen */
                if (!l.first) tries = 0;
                if (rc == CURLE_OK) rc = CURLE_PARTIAL_FILE;
            } else if (s->end > from) tries = 0;
            if (rc == CURLE_OK || (s->size && s->end >= s->size) || st == 416) s->eof = 1;
            else if (st >= 400 || (!s->resumable && !live && s->end) || ++tries > (live && !s->end ? 2 : 20)) {
                s->error = 1;
                if (st >= 400) snprintf(s->msg, sizeof(s->msg), "%s answered with HTTP %ld", live ? "Station" : "Server", st);
                else snprintf(s->msg, sizeof(s->msg), "%s", curl_easy_strerror(rc));
                plat_log("strom aufgegeben: %s", s->msg);
            } else {                         /* WLAN weg: warten, dann weiter ab s->end */
                int ms = tries > 1 ? 2000 : 200;
                plat_log("strom neu ab %lld von %lld: %s", s->end, s->size, curl_easy_strerror(rc));
                while (ms > 0 && s->gen == l.gen) {
                    pthread_mutex_unlock(&s->m);
                    plat_sleep_ms(100); ms -= 100;
                    pthread_mutex_lock(&s->m);
                }
            }
            pthread_cond_broadcast(&s->c);
        }
        pthread_mutex_unlock(&s->m);
    }
    return NULL;
}

int stream_init(Stream *s)
{
    pthread_t t;
    pthread_attr_t a;
    memset(s, 0, sizeof(*s));
    s->buf = malloc(STREAM_CAP);
    if (!s->buf) return -1;
    if (pthread_mutex_init(&s->m, NULL) || pthread_cond_init(&s->c, NULL)) return -1;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 512 * 1024);
    return pthread_create(&t, &a, loader, s);
}
static void restart(Stream *s, long long pos)
{
    s->gen++;
    s->base = s->end = s->rpos = pos;
    s->eof = s->error = 0;
    if (s->size && pos >= s->size) s->eof = 1;
    pthread_cond_broadcast(&s->c);
}
void stream_open(Stream *s, const char *url, int mode)
{
    pthread_mutex_lock(&s->m);
    snprintf(s->url, sizeof(s->url), "%s", url);
    s->size = 0; s->msg[0] = 0; s->resumable = mode == ST_RANGE; s->live = mode == ST_LIVE; s->active = 1;
    s->ctype[0] = s->title[0] = 0;
    restart(s, 0);
    pthread_mutex_unlock(&s->m);
}
void stream_close(Stream *s)
{
    pthread_mutex_lock(&s->m);
    s->active = 0;
    restart(s, 0);
    pthread_mutex_unlock(&s->m);
}
int stream_read(Stream *s, void *dst, int n)
{
    int got = 0;
    pthread_mutex_lock(&s->m);
    while (got < n) {
        long long have = s->end - s->rpos;
        size_t at = (size_t)(s->rpos % STREAM_CAP);
        int k = n - got;
        if (s->interrupt || !s->active) break;
        if (!have) {
            if (s->eof || s->error) break;
            s->waiting = 1;
            pthread_cond_wait(&s->c, &s->m);
            continue;
        }
        if (k > have) k = (int)have;
        if (k > (int)(STREAM_CAP - at)) k = (int)(STREAM_CAP - at);
        memcpy((char *)dst + got, s->buf + at, (size_t)k);
        s->rpos += k; got += k;
        pthread_cond_broadcast(&s->c);
    }
    s->waiting = 0;
    pthread_mutex_unlock(&s->m);
    return got;
}
void stream_seek(Stream *s, long long pos)
{
    pthread_mutex_lock(&s->m);
    if (pos < 0) pos = 0;
    if (pos >= s->base && pos <= s->end) { s->rpos = pos; pthread_cond_broadcast(&s->c); }
    else if (pos > s->end && pos - s->end < 65536 && !s->eof) {      /* gleich da, keine neue Verbindung */
        while (s->end < pos && !s->eof && !s->error && !s->interrupt) {
            s->rpos = s->end; pthread_cond_broadcast(&s->c); pthread_cond_wait(&s->c, &s->m);
        }
        s->rpos = pos < s->end ? pos : s->end;
    } else if (s->resumable) restart(s, pos);
    pthread_mutex_unlock(&s->m);
}
void stream_interrupt(Stream *s, int on)
{
    pthread_mutex_lock(&s->m);
    s->interrupt = on;
    pthread_cond_broadcast(&s->c);
    pthread_mutex_unlock(&s->m);
}
int stream_loaded(Stream *s)
{
    int r;
    pthread_mutex_lock(&s->m);
    r = s->eof || s->error;
    pthread_mutex_unlock(&s->m);
    return r;
}
