#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cover.h"
#include "offline.h"
#include "plat.h"
#define MAXA 1000

/* offline/index.txt: je Album eine Zeile, "S <id>" fertig, "P <id>" noch zu laden.
 * offline/<schluessel>/album.json ist die Antwort des Servers, daneben die Titel und Texte. */
enum { NONE, SAVED, PENDING, GONE };
static struct { char id[48]; int state, done, total; Album a; } al[MAXA];
static int nal, version = 1, busy;
static char dir[128], msg[160];
static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake = PTHREAD_COND_INITIALIZER;

static void key(char out[17], const char *id)   /* die Karte unterscheidet Gross und Klein nicht */
{
    unsigned long long h = 1469598103934665603ULL;
    for (; *id; id++) h = (h ^ (unsigned char)*id) * 1099511628211ULL;
    snprintf(out, 17, "%08x%08x", (unsigned)(h >> 32), (unsigned)h);
}
static void album_path(char *p, size_t n, const char *id, const char *file)
{
    char k[17];
    key(k, id);
    snprintf(p, n, "%s/%s%s%s", dir, k, file[0] ? "/" : "", file);
}
static void track_path(char *p, size_t n, const Track *t, const char *ext)
{
    char k[17], f[40];
    key(k, t->id);
    snprintf(f, sizeof(f), "%s.%s", k, ext);
    album_path(p, n, t->albumid, f);
}
static int exists(const char *p) { FILE *f = fopen(p, "rb"); if (f) fclose(f); return f != NULL; }
static volatile int quality;
void offline_quality(int kbit) { quality = kbit; }
static int saved_path(char *p, size_t n, const Track *t)         /* 0 = da; frueher vielleicht in anderer Qualitaet geladen */
{
    if (!strcmp(t->suffix, "flac")) { track_path(p, n, t, "flac"); if (exists(p)) return 0; }
    track_path(p, n, t, "mp3");
    return exists(p) ? 0 : -1;
}

static int slurp(const char *p, Buf *b)
{
    FILE *f = fopen(p, "rb");
    long n;
    b->n = 0;
    if (!f) return -1;
    fseek(f, 0, SEEK_END); n = ftell(f); rewind(f);
    if (n > 0 && n < (16 << 20)) {
        char *q = realloc(b->p, (size_t)n + 1);
        if (q) { b->p = q; b->cap = (size_t)n + 1; b->n = fread(q, 1, (size_t)n, f); q[b->n] = 0; }
    }
    fclose(f);
    return b->n ? 0 : -1;
}
static int spill(const char *p, const char *d, size_t n)
{
    char t[260];
    FILE *f;
    int ok;
    snprintf(t, sizeof(t), "%s.part", p);
    if (!(f = fopen(t, "wb"))) return -1;
    ok = fwrite(d, 1, n, f) == n;
    if (fclose(f) || !ok) { remove(t); return -1; }
    return plat_rename(t, p);
}
static void say(const char *s)
{
    pthread_mutex_lock(&m);
    snprintf(msg, sizeof(msg), "%s", s);
    pthread_mutex_unlock(&m);
}
static void index_save(void)                    /* nur der Ladefaden */
{
    char p[200], *b = malloc(MAXA * 52 + 1);
    size_t n = 0;
    if (!b) return;
    pthread_mutex_lock(&m);
    for (int i = 0; i < nal; i++)
        if (al[i].state == SAVED || al[i].state == PENDING) n += (size_t)sprintf(b + n, "%c %s\n", al[i].state == SAVED ? 'S' : 'P', al[i].id);
    pthread_mutex_unlock(&m);
    snprintf(p, sizeof(p), "%s/index.txt", dir);
    spill(p, b, n);
    free(b);
}
static int find(const char *id) { for (int i = 0; i < nal; i++) if (!strcmp(al[i].id, id)) return i; return -1; }

static int wanted(const char *id)
{
    int i, r;
    pthread_mutex_lock(&m);
    i = find(id); r = i >= 0 && al[i].state == PENDING;
    pthread_mutex_unlock(&m);
    return r;
}

typedef struct { const char *id; FILE *f; CURL *c; int first, refused, full; } Get;
static size_t on_file(char *d, size_t a, size_t b, void *u)
{
    Get *g = u;
    if (g->first) {
        char *ct = NULL;
        g->first = 0;
        curl_easy_getinfo(g->c, CURLINFO_CONTENT_TYPE, &ct);
        if (ct && (strstr(ct, "json") || strstr(ct, "xml") || strstr(ct, "html"))) { g->refused = 1; return 0; }
    }
    if (fwrite(d, 1, a * b, g->f) != a * b) { g->full = 1; return 0; }
    return a * b;
}
static int on_progress(void *u, curl_off_t a, curl_off_t b, curl_off_t c, curl_off_t d)
{
    (void)a; (void)b; (void)c; (void)d;
    return !wanted(((Get *)u)->id);
}
/* 0 = da, 1 = der Server gibt den Titel nicht her, -1 = Netz, -2 = Karte voll */
static int get_track(CURL *c, const Track *t)
{
    char p[260], part[270], x[160], url[1024];
    Get g = { t->albumid, NULL, c, 1, 0, 0 };
    CURLcode rc;
    long st = 0;

    const int q = quality;
    if (!saved_path(p, sizeof(p), t)) return 0;
    track_path(p, sizeof(p), t, !q && !strcmp(t->suffix, "flac") ? "flac" : "mp3");
    snprintf(part, sizeof(part), "%s.part", p);
    if (!(g.f = fopen(part, "wb"))) return -2;
    setvbuf(g.f, NULL, _IOFBF, 128 * 1024);
    if (!q && (!strcmp(t->suffix, "mp3") || !strcmp(t->suffix, "flac"))) snprintf(x, sizeof(x), "&id=%s&format=raw", t->id);
    else snprintf(x, sizeof(x), "&id=%s&format=mp3&maxBitRate=%d", t->id, q ? q : 256);
    sub_url(url, sizeof(url), "stream", x);
    net_prepare(c);
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, on_file);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &g);
    curl_easy_setopt(c, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, on_progress);
    curl_easy_setopt(c, CURLOPT_XFERINFODATA, &g);
    curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
    rc = curl_easy_perform(c);
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &st);
    if (fclose(g.f)) g.full = 1;
    if (!rc && !g.full && !g.first) return plat_rename(part, p) ? -2 : 0;
    remove(part);
    plat_log("offline: %s, HTTP %ld", curl_easy_strerror(rc), st);
    return g.full ? -2 : g.refused || st >= 400 || (!rc && g.first) ? 1 : -1;
}

static void lyrics_path(char *p, size_t n, const Track *t) { track_path(p, n, t, "lrc"); }
static void get_lyrics(CURL *c, const Track *t)
{
    char p[260], *b;
    Lyrics l;
    size_t n = 1;
    lyrics_path(p, sizeof(p), t);
    if (exists(p) || sub_lyrics(c, t, &l)) return;      /* Netzfehler: dann eben spaeter online */
    for (int i = 0; i < l.n; i++) n += strlen(l.line[i]) + 16;
    if ((b = malloc(n))) {
        size_t k = 0;
        b[0] = 0;
        for (int i = 0; i < l.n; i++) {
            if (l.ms[i] >= 0) k += (size_t)sprintf(b + k, "[%02d:%02d.%02d]", l.ms[i] / 60000 % 1000, l.ms[i] / 1000 % 60, l.ms[i] / 10 % 100);
            k += (size_t)sprintf(b + k, "%s\n", l.line[i]);
        }
        if (!k) b[k++] = '\n';                  /* gemerkt: es gibt keinen Text */
        spill(p, b, k);
        free(b);
    }
    lyrics_free(&l);
}

static void wipe(const char *id)
{
    Buf b = { 0 };
    Album a;
    Track *t = NULL;
    char p[260];
    int n = 0;
    album_path(p, sizeof(p), id, "album.json");
    if (!slurp(p, &b)) sub_album_parse(b.p, &a, &t, &n);
    for (int i = 0; i < n; i++) {
        for (int k = 0; k < 2; k++) {
            track_path(p, sizeof(p), &t[i], k ? "flac" : "mp3"); remove(p);
            strcat(p, ".part"); remove(p);
        }
        lyrics_path(p, sizeof(p), &t[i]); remove(p);
    }
    free(t); free(b.p);
    album_path(p, sizeof(p), id, "album.json"); remove(p);
    album_path(p, sizeof(p), id, ""); plat_rmdir(p);
}

/* Zwischendurch: Abbestelltes loeschen und den Stand sichern. Um current kuemmert sich der Ladevorgang selbst. */
static void tidy(const char *current)
{
    static int saved_version;
    int v;
    for (;;) {
        char id[48];
        int i;
        pthread_mutex_lock(&m);
        for (i = 0; i < nal && (al[i].state != GONE || !strcmp(al[i].id, current)); i++) ;
        if (i < nal) memcpy(id, al[i].id, sizeof(id));
        v = version;
        if (i == nal) { pthread_mutex_unlock(&m); break; }
        pthread_mutex_unlock(&m);
        index_save();                           /* erst austragen, dann loeschen */
        wipe(id);
        pthread_mutex_lock(&m);
        if ((i = find(id)) >= 0 && al[i].state == GONE) {
            memmove(&al[i], &al[i + 1], (size_t)(nal - i - 1) * sizeof(al[0]));
            nal--; version++;
        }
        pthread_mutex_unlock(&m);
    }
    if (v != saved_version) { saved_version = v; index_save(); }
}

static int get_album(CURL *c, const char *id)   /* 0 = fertig, 1 = aufgeben, -1 = spaeter noch einmal */
{
    Buf b = { 0 };
    Album a;
    Track *t = NULL;
    char p[260], err[128] = "";
    int n = 0, bad = 0, i, r = 0;

    album_path(p, sizeof(p), id, "");
    plat_mkdir(p);
    album_path(p, sizeof(p), id, "album.json");
    if (slurp(p, &b)) {
        r = sub_album_text(c, id, &b, err, sizeof(err));
        if (r) { free(b.p); if (r > 0) say(err); return r; }
        if (spill(p, b.p, b.n)) { free(b.p); say("Memory card is full"); return 1; }
    }
    if (sub_album_parse(b.p, &a, &t, &n) || !n) { remove(p); free(b.p); free(t); say("Album could not be read"); return 1; }
    free(b.p);
    pthread_mutex_lock(&m);
    if ((i = find(id)) >= 0) { al[i].a = a; al[i].total = n; al[i].done = 0; version++; }
    pthread_mutex_unlock(&m);
    cover_fetch(c, id);
    for (int k = 0; k < n && !r; k++) {
        int e;
        tidy(id);
        if (!wanted(id)) { r = 1; break; }
        e = get_track(c, &t[k]);
        if (e == 1) bad++;
        else if (e == -1) r = -1;
        else if (e == -2) { say("Memory card is full"); r = 1; }
        else get_lyrics(c, &t[k]);
        pthread_mutex_lock(&m);
        if ((i = find(id)) >= 0) al[i].done = k + 1;
        pthread_mutex_unlock(&m);
    }
    if (!r && bad == n) { say("Server does not deliver these tracks"); r = 1; }
    else if (!r) {
        snprintf(err, sizeof(err), bad ? "Saved: %.60s (%d tracks missing)" : "Saved: %.60s", a.title, bad);
        say(err);
    }
    free(t);
    return r;
}

static void load_index(void)
{
    Buf b = { 0 };
    char p[260];
    snprintf(p, sizeof(p), "%s/index.txt", dir);
    if (slurp(p, &b)) { snprintf(p, sizeof(p), "%s/index.txt.part", dir); slurp(p, &b); }
    for (char *l = b.n ? strtok(b.p, "\r\n") : NULL; l; l = strtok(NULL, "\r\n")) {
        Buf j = { 0 };
        Album a = { 0 };
        Track *t = NULL;
        int n = 0, ok;
        if (strlen(l) < 3 || strlen(l) > 49) continue;
        album_path(p, sizeof(p), l + 2, "album.json");
        ok = !slurp(p, &j) && !sub_album_parse(j.p, &a, &t, &n);
        free(t); free(j.p);
        if (l[0] == 'S' && !ok) continue;
        pthread_mutex_lock(&m);
        if (nal < MAXA && find(l + 2) < 0) {
            snprintf(al[nal].id, sizeof(al[nal].id), "%s", l + 2);
            al[nal].state = l[0] == 'S' ? SAVED : PENDING; al[nal].a = a; al[nal].total = n;
            nal++; version++;
        }
        pthread_mutex_unlock(&m);
    }
    free(b.p);
}

static void *worker(void *arg)
{
    CURL *c = curl_easy_init();
    (void)arg;
    for (;;) {
        char id[48];
        int i, r;

        tidy("");
        pthread_mutex_lock(&m);
        for (i = 0; i < nal && al[i].state != PENDING && al[i].state != GONE; i++) ;
        if (i == nal) {
            busy = 0;
            pthread_cond_wait(&wake, &m);
            pthread_mutex_unlock(&m);
            continue;
        }
        if (al[i].state == GONE) { pthread_mutex_unlock(&m); continue; }
        memcpy(id, al[i].id, sizeof(id));
        busy = 1;
        pthread_mutex_unlock(&m);

        r = get_album(c, id);
        pthread_mutex_lock(&m);
        if (r < 0) busy = 0;
        else if ((i = find(id)) >= 0 && al[i].state == PENDING) { al[i].state = r ? GONE : SAVED; version++; }
        pthread_mutex_unlock(&m);
        if (r < 0) for (int k = 0; k < 100 && wanted(id); k++) { tidy(id); plat_sleep_ms(100); }     /* kein Netz */
    }
    return NULL;
}

int offline_init(const char *d)
{
    pthread_t t;
    pthread_attr_t a;
    snprintf(dir, sizeof(dir), "%s/offline", d);
    plat_mkdir(dir);
    load_index();                               /* vor dem Wiederherstellen des letzten Titels */
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 512 * 1024);
    return pthread_create(&t, &a, worker, NULL);
}
void offline_add(const char *id)
{
    int i;
    if (!id[0]) return;
    pthread_mutex_lock(&m);
    i = find(id);
    if (i >= 0 && al[i].state == GONE) { al[i].state = PENDING; version++; pthread_cond_signal(&wake); }
    else if (i < 0 && nal < MAXA) {
        i = nal++;
        memset(&al[i], 0, sizeof(al[i]));
        snprintf(al[i].id, sizeof(al[i].id), "%s", id);
        al[i].state = PENDING; version++;
        pthread_cond_signal(&wake);
    }
    pthread_mutex_unlock(&m);
}
void offline_remove(const char *id)
{
    int i;
    pthread_mutex_lock(&m);
    if ((i = find(id)) >= 0) { al[i].state = GONE; version++; pthread_cond_signal(&wake); }
    pthread_mutex_unlock(&m);
}
int ui_saved(const char *id, int *done, int *total)
{
    int i, r = 0;
    pthread_mutex_lock(&m);
    if ((i = find(id)) >= 0 && al[i].state != GONE) {
        r = al[i].state == SAVED ? 1 : 2;
        if (done) *done = al[i].done;
        if (total) *total = al[i].total;
    }
    pthread_mutex_unlock(&m);
    return r;
}
int offline_busy(void) { int r; pthread_mutex_lock(&m); r = busy; pthread_mutex_unlock(&m); return r; }
static int by_name(const void *a, const void *b) { return strcasecmp(((const Album *)a)->title, ((const Album *)b)->title); }
int offline_albums(Album **copy, int *n)
{
    static int seen;
    int r = 0;
    pthread_mutex_lock(&m);
    if (seen != version) {
        Album *c = malloc((size_t)(nal + 1) * sizeof(*c));
        if (c) {
            *n = 0;
            for (int i = 0; i < nal; i++) if (al[i].state != GONE && al[i].a.id[0]) c[(*n)++] = al[i].a;
            *copy = c; seen = version; r = 1;
        }
    }
    pthread_mutex_unlock(&m);
    if (r) qsort(*copy, (size_t)*n, sizeof(Album), by_name);
    return r;
}
int offline_tracks(const char *id, Track **t, int *n)
{
    Buf b = { 0 };
    Album a;
    char p[260];
    int r;
    if (ui_saved(id, NULL, NULL) != 1) return -1;
    album_path(p, sizeof(p), id, "album.json");
    r = slurp(p, &b) || sub_album_parse(b.p, &a, t, n);
    free(b.p);
    return r ? -1 : 0;
}
int offline_file(const Track *t, char *p, size_t size)
{
    if (!t->albumid[0] || !ui_saved(t->albumid, NULL, NULL)) return -1;
    return saved_path(p, size, t);
}
int offline_lyrics(const Track *t, Lyrics *l)
{
    Buf b = { 0 };
    char p[260];
    memset(l, 0, sizeof(*l));
    if (!t->albumid[0] || !ui_saved(t->albumid, NULL, NULL)) return -1;
    lyrics_path(p, sizeof(p), t);
    if (slurp(p, &b)) return -1;
    if (b.n > 1) lyrics_parse(l, b.p);
    free(b.p);
    return 0;
}
int offline_message(char *out, size_t size)
{
    int r;
    pthread_mutex_lock(&m);
    if ((r = msg[0] != 0)) { snprintf(out, size, "%s", msg); msg[0] = 0; }
    pthread_mutex_unlock(&m);
    return r;
}
