#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <openssl/evp.h>
#include "json.h"
#include "plat.h"
#include "sub.h"

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static char base[200], auth[400];

void sub_setup(const Config *c)
{
    char in[128], user[200], hex[33];
    unsigned char d[EVP_MAX_MD_SIZE];
    unsigned salt = plat_random();
    const char *host = strstr(c->url, "://");
    size_t n;

    snprintf(in, sizeof(in), "%s%08x", c->pass, salt);
    EVP_Digest(in, strlen(in), d, NULL, EVP_md5(), NULL);
    for (int i = 0; i < 16; i++) snprintf(hex + i * 2, 3, "%02x", d[i]);
    net_escape(user, sizeof(user), c->user);
    pthread_mutex_lock(&lock);
    /* ohne Schema: http, dann gilt auch der Port von Navidrome als Vorgabe */
    snprintf(base, sizeof(base), "%s%s%s", host ? "" : "http://", c->url, host || strchr(c->url, ':') || !c->url[0] ? "" : ":4533");
    for (n = strlen(base); n && base[n - 1] == '/'; ) base[--n] = 0;
    snprintf(auth, sizeof(auth), "u=%s&t=%s&s=%08x&v=1.16.1&c=VitaSubsonic&f=json", user, hex, salt);
    pthread_mutex_unlock(&lock);
}
void sub_url(char *out, size_t size, const char *method, const char *extra)
{
    pthread_mutex_lock(&lock);
    snprintf(out, size, "%s/rest/%s.view?%s%s", base, method, auth, extra);
    pthread_mutex_unlock(&lock);
}

static int call(CURL *c, const char *method, const char *extra, Buf *b, const char **resp, char *err, size_t es)
{
    char url[1024], st[16];
    sub_url(url, sizeof(url), method, extra);
    if (net_get(c, url, 40, b, err, es)) return -1;
    *resp = js_get(b->p, "subsonic-response");
    js_str(js_get(*resp, "status"), st, sizeof(st));
    if (!strcmp(st, "ok")) return 0;
    js_str(js_get(*resp, "error.message"), err, es);
    if (!err[0]) snprintf(err, es, "This is not a Navidrome/Subsonic server");
    return -1;
}
int sub_ping(CURL *c, char *err, size_t es)
{
    Buf b = { 0 };
    const char *r;
    int rc = call(c, "ping", "", &b, &r, err, es);
    free(b.p);
    return rc;
}

static void song(const char *o, Track *t)
{
    js_str(js_get(o, "id"), t->id, sizeof(t->id));
    js_str(js_get(o, "albumId"), t->albumid, sizeof(t->albumid));
    js_str(js_get(o, "title"), t->title, sizeof(t->title));
    js_str(js_get(o, "artist"), t->artist, sizeof(t->artist));
    js_str(js_get(o, "album"), t->album, sizeof(t->album));
    js_str(js_get(o, "suffix"), t->suffix, sizeof(t->suffix));
    js_str(js_get(o, "year"), t->year, sizeof(t->year));
    t->secs = (int)js_int(js_get(o, "duration"));
}
static void album(const char *o, Album *a)
{
    js_str(js_get(o, "id"), a->id, sizeof(a->id));
    js_str(js_get(o, "name"), a->title, sizeof(a->title));
    js_str(js_get(o, "artist"), a->artist, sizeof(a->artist));
    js_str(js_get(o, "year"), a->year, sizeof(a->year));
}

static int fetch(CURL *c, const char *method, const char *extra, const char *path, size_t item,
                 void **list, int *n, char *err, size_t es)
{
    Buf b = { 0 };
    const char *r, *e;
    int k = 0, i = 0;
    char *p;

    if (call(c, method, extra, &b, &r, err, es)) { free(b.p); return -1; }
    r = js_get(r, path);
    for (e = js_first(r); e; e = js_next(e)) k++;
    if (k) {
        p = realloc(*list, (size_t)(*n + k) * item);
        if (!p) { free(b.p); snprintf(err, es, "Out of memory"); return -1; }
        *list = p;
        p += (size_t)*n * item;
        memset(p, 0, (size_t)k * item);
        for (e = js_first(r); e && i < k; e = js_next(e), i++) {
            if (item == sizeof(Track)) song(e, (Track *)(p + (size_t)i * item));
            else album(e, (Album *)(p + (size_t)i * item));
        }
        *n += k;
    }
    free(b.p);
    return k;
}
_Static_assert(sizeof(Track) != sizeof(Album), "fetch() unterscheidet nach Groesse");

int sub_albums(CURL *c, const char *type, int off, int size, Album **l, int *n, char *err, size_t es)
{
    char x[96];
    snprintf(x, sizeof(x), "&type=%s&size=%d&offset=%d", type, size, off);
    return fetch(c, "getAlbumList2", x, "albumList2.album", sizeof(Album), (void **)l, n, err, es);
}
int sub_songs(CURL *c, int off, int size, Track **l, int *n, char *err, size_t es)
{
    char x[128];
    snprintf(x, sizeof(x), "&query=&artistCount=0&albumCount=0&songCount=%d&songOffset=%d", size, off);
    return fetch(c, "search3", x, "searchResult3.song", sizeof(Track), (void **)l, n, err, es);
}
int sub_starred(CURL *c, Track **l, int *n, char *err, size_t es)
{
    return fetch(c, "getStarred2", "", "starred2.song", sizeof(Track), (void **)l, n, err, es);
}
int sub_album_songs(CURL *c, const char *id, Track **l, int *n, char *err, size_t es)
{
    char x[80];
    snprintf(x, sizeof(x), "&id=%s", id);
    return fetch(c, "getAlbum", x, "album.song", sizeof(Track), (void **)l, n, err, es);
}
int sub_album_text(CURL *c, const char *id, Buf *b, char *err, size_t es)
{
    char x[80];
    const char *r;
    snprintf(x, sizeof(x), "&id=%s", id);
    b->n = 0;
    if (!call(c, "getAlbum", x, b, &r, err, es)) return 0;
    return b->n ? 1 : -1;
}
int sub_album_parse(const char *json, Album *a, Track **t, int *n)
{
    const char *o = js_get(json, "subsonic-response.album"), *e;
    int k = 0;
    *n = 0;
    if (!o) return -1;
    memset(a, 0, sizeof(*a));
    album(o, a);
    for (e = js_first(js_get(o, "song")); e; e = js_next(e)) k++;
    if (!a->id[0] || !k || !(*t = calloc((size_t)k, sizeof(Track)))) return -1;
    for (e = js_first(js_get(o, "song")); e && *n < k; e = js_next(e)) song(e, &(*t)[(*n)++]);
    return 0;
}

/* Sender: ein Track mit url. suffix = Format, year = Bitrate, artist = Land, album = Stichworte */
static Track *add_radio(Track **l, int *n, const char *url, const char *name)
{
    Track *t;
    unsigned h = 5381, g = 0;
    if (strncmp(url, "http://", 7) && strncmp(url, "https://", 8)) return NULL;
    if (strlen(url) >= sizeof(t->url)) return NULL;
    for (int i = 0; i < *n; i++) if (!strcmp((*l)[i].url, url)) return NULL;
    if (!(t = realloc(*l, (size_t)(*n + 1) * sizeof(Track)))) return NULL;
    *l = t; t += (*n)++;
    memset(t, 0, sizeof(*t));
    snprintf(t->url, sizeof(t->url), "%s", url);
    while (*name == ' ' || *name == '\t') name++;
    snprintf(t->title, sizeof(t->title), "%s", *name ? name : url);
    for (; *url; url++) { h = h * 33 ^ (unsigned char)*url; g = g * 131 + (unsigned char)*url; }
    snprintf(t->id, sizeof(t->id), "radio-%08x%08x", h, g);
    return t;
}
int sub_radios(CURL *c, Track **l, int *n, char *err, size_t es)
{
    Buf b = { 0 };
    const char *r, *e;
    char url[400], name[128];
    int had = *n;
    if (call(c, "getInternetRadioStations", "", &b, &r, err, es)) { free(b.p); return -1; }
    for (e = js_first(js_get(r, "internetRadioStations.internetRadioStation")); e; e = js_next(e)) {
        js_str(js_get(e, "streamUrl"), url, sizeof(url));
        js_str(js_get(e, "name"), name, sizeof(name));
        add_radio(l, n, url, name);
    }
    free(b.p);
    return *n - had;
}
int sub_radio_search(CURL *c, const char *q, Track **l, int *n, char *err, size_t es)
{
    Buf b = { 0 };
    const char *e;
    char u[700], esc[400], name[128], codec[16], hls[4];
    int had = *n;
    net_escape(esc, sizeof(esc), q);
    snprintf(u, sizeof(u), "https://all.api.radio-browser.info/json/stations/search?name=%s&limit=200&hidebroken=true&order=clickcount&reverse=true", esc);
    if (net_get(c, u, 25, &b, err, es)) { free(b.p); return -1; }
    for (e = js_first(b.p); e; e = js_next(e)) {
        Track *t;
        long rate = js_int(js_get(e, "bitrate"));
        js_str(js_get(e, "codec"), codec, sizeof(codec));
        js_str(js_get(e, "hls"), hls, sizeof(hls));
        if (hls[0] == '1' || (strcmp(codec, "MP3") && strcmp(codec, "AAC") && strcmp(codec, "AAC+"))) continue;
        js_str(js_get(e, "url_resolved"), u, sizeof(u));
        if (!u[0]) js_str(js_get(e, "url"), u, sizeof(u));
        js_str(js_get(e, "name"), name, sizeof(name));
        if (!(t = add_radio(l, n, u, name))) continue;
        snprintf(t->suffix, sizeof(t->suffix), "%s", codec);
        if (rate > 0 && rate < 2000) snprintf(t->year, sizeof(t->year), "%ldk", rate);
        js_str(js_get(e, "countrycode"), t->artist, sizeof(t->artist));
        js_str(js_get(e, "tags"), t->album, sizeof(t->album));
    }
    free(b.p);
    return *n - had;
}
void sub_scrobble(CURL *c, const char *id, int played)
{
    Buf b = { 0 };
    const char *r;
    char x[96], err[96];
    snprintf(x, sizeof(x), "&id=%s&submission=%s", id, played ? "true" : "false");
    call(c, "scrobble", x, &b, &r, err, sizeof(err));
    free(b.p);
}

/* ---------------------------------------------------------------- Songtexte */

static void add_line(Lyrics *l, const char *s, size_t n, int ms)
{
    if (l->n % 64 == 0) {
        char **a = realloc(l->line, (size_t)(l->n + 64) * sizeof(*a));
        int *b;
        if (!a) return;
        l->line = a;
        b = realloc(l->ms, (size_t)(l->n + 64) * sizeof(*b));
        if (!b) return;
        l->ms = b;
    }
    if (!(l->line[l->n] = malloc(n + 1))) return;
    memcpy(l->line[l->n], s, n);
    l->line[l->n][n] = 0;
    l->ms[l->n++] = ms;
}
void lyrics_free(Lyrics *l)
{
    for (int i = 0; i < l->n; i++) free(l->line[i]);
    free(l->line); free(l->ms);
    memset(l, 0, sizeof(*l));
}
void lyrics_parse(Lyrics *l, const char *s)         /* schlicht oder mit [mm:ss.xx] */
{
    while (*s) {
        size_t n = strcspn(s, "\n"), k = n;
        const char *p = s;
        int m, sec, frac = 0, used = 0, ms = -1;
        if (n > 5 && sscanf(p, "[%d:%d.%d]%n", &m, &sec, &frac, &used) >= 3 && used) {
            const char *dot = strchr(p, '.');
            int digits = (int)(strchr(p, ']') - dot) - 1;
            ms = (m * 60 + sec) * 1000 + (digits == 3 ? frac : digits == 1 ? frac * 100 : frac * 10);
            p += used; k -= (size_t)used;
            while (k && *p == ' ') { p++; k--; }
            l->synced = 1;
        }
        if (k && p[k - 1] == '\r') k--;
        add_line(l, p, k, ms);
        s += n + (s[n] == '\n');
    }
}
int sub_lyrics(CURL *c, const Track *t, Lyrics *out)
{
    Buf b = { 0 };
    const char *r, *e, *best = NULL;
    char x[1100], err[96], a[200], ti[400], al[300];
    int rc = -1;

    memset(out, 0, sizeof(*out));
    snprintf(x, sizeof(x), "&id=%s", t->id);
    if (!IS_FILE(t) && !call(c, "getLyricsBySongId", x, &b, &r, err, sizeof(err))) {
        rc = 0;
        for (e = js_first(js_get(r, "lyricsList.structuredLyrics")); e; e = js_next(e)) {
            const char *s = js_get(e, "synced");
            if (!best || (s && *s == 't')) best = e;
            if (s && *s == 't') { out->synced = 1; break; }
        }
        for (e = js_first(js_get(best, "line")); e; e = js_next(e)) {
            const char *s = js_get(e, "start");
            js_str(js_get(e, "value"), x, sizeof(x));
            add_line(out, x, strlen(x), out->synced && s ? (int)js_int(s) : -1);
        }
    }
    if (!out->n && t->artist[0]) {
        char *txt;
        net_escape(a, sizeof(a), t->artist); net_escape(ti, sizeof(ti), t->title); net_escape(al, sizeof(al), t->album);
        snprintf(x, sizeof(x), "https://lrclib.net/api/get?artist_name=%s&track_name=%s&album_name=%s&duration=%d", a, ti, al, t->secs);
        rc = net_get(c, x, 20, &b, err, sizeof(err));
        if (rc == 404) rc = 0;                           /* kennt den Titel nicht */
        else if (!rc && (txt = malloc(b.n + 1))) {
            js_str(js_get(b.p, "syncedLyrics"), txt, b.n + 1);
            if (!txt[0]) js_str(js_get(b.p, "plainLyrics"), txt, b.n + 1);
            lyrics_parse(out, txt);
            free(txt);
        }
    }
    free(b.p);
    return rc ? -1 : 0;
}
