#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "local.h"
#include "mp4.h"
#include "plat.h"
#define DEPTH 8
#define PIC_MAX (8 << 20)

typedef struct { Track t; int disc, no, has_album; char dir[256]; } File;       /* dir: CD1/CD2 schon abgeschnitten */
typedef struct { File *f; int n, cap; volatile int *count, *stop; } Set;
static unsigned be(const unsigned char *p, int n) { unsigned v = 0; while (n--) v = v << 8 | *p++; return v; }
static unsigned le32(const unsigned char *p) { return p[0] | p[1] << 8 | p[2] << 16 | (unsigned)p[3] << 24; }
static unsigned safe7(const unsigned char *p) { return (p[0] & 127u) << 21 | (p[1] & 127u) << 14 | (p[2] & 127u) << 7 | (p[3] & 127u); }
static const char *base(const char *p) { const char *s = strrchr(p, '/'); return s ? s + 1 : strrchr(p, ':') ? strrchr(p, ':') + 1 : p; }
static const char *ext(const char *p) { const char *s = strrchr(base(p), '.'); return s ? s + 1 : ""; }
static int is_m4a(const char *x) { return !strcasecmp(x, "m4a") || !strcasecmp(x, "m4b"); }
static int is_music(const char *x) { return !strcasecmp(x, "mp3") || !strcasecmp(x, "flac") || is_m4a(x); }
static void make_id(char *out, size_t n, const char *a, const char *b)
{
    unsigned long long h = 1469598103934665603ULL;
    for (int k = 0; k < 2; k++, a = b) { for (; *a; a++) h = (h ^ (unsigned char)*a) * 1099511628211ULL; h *= 1099511628211ULL; }
    snprintf(out, n, "lo-%08x%08x", (unsigned)(h >> 32), (unsigned)h);
}

/* ---------------------------------------------------------------- Text */

static int is_utf8(const unsigned char *p, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        int k = p[i] < 0x80 ? 0 : p[i] >= 0xC2 && p[i] < 0xE0 ? 1 : p[i] >= 0xE0 && p[i] < 0xF0 ? 2 : p[i] >= 0xF0 && p[i] < 0xF5 ? 3 : -1;
        if (k < 0) return 0;
        while (k--) if (++i >= n || (p[i] & 0xC0) != 0x80) return 0;
    }
    return 1;
}
static size_t put(char *d, size_t at, size_t size, unsigned c)  /* size mit Platz fuer die Null */
{
    unsigned char b[4];
    size_t k = 0;
    if (c < 0x80) b[k++] = (unsigned char)c;
    else if (c < 0x800) { b[k++] = (unsigned char)(0xC0 | c >> 6); b[k++] = (unsigned char)(0x80 | (c & 63)); }
    else if (c < 0x10000) { b[k++] = (unsigned char)(0xE0 | c >> 12); b[k++] = (unsigned char)(0x80 | (c >> 6 & 63)); b[k++] = (unsigned char)(0x80 | (c & 63)); }
    else { b[k++] = (unsigned char)(0xF0 | c >> 18); b[k++] = (unsigned char)(0x80 | (c >> 12 & 63)); b[k++] = (unsigned char)(0x80 | (c >> 6 & 63)); b[k++] = (unsigned char)(0x80 | (c & 63)); }
    if (at + k >= size) return 0;
    memcpy(d + at, b, k);
    return k;
}
/* enc wie in ID3: 0 Latin-1, 1 UTF-16 mit Marke, 2 UTF-16BE, 3 UTF-8. Ende bei der ersten Null. */
static void to_utf8(char *d, size_t size, int enc, const unsigned char *p, size_t n)
{
    size_t at = 0, k;
    if (enc == 1 || enc == 2) {
        int little = enc == 1;
        if (n >= 2 && ((p[0] == 0xFF && p[1] == 0xFE) || (p[0] == 0xFE && p[1] == 0xFF))) { little = p[0] == 0xFF; p += 2; n -= 2; }
        for (size_t i = 0; i + 1 < n; i += 2) {
            unsigned c = little ? p[i] | p[i + 1] << 8 : p[i] << 8 | p[i + 1];
            if (!c) break;
            if (c >= 0xD800 && c < 0xDC00 && i + 3 < n) {
                unsigned lo = little ? p[i + 2] | p[i + 3] << 8 : p[i + 2] << 8 | p[i + 3];
                c = 0x10000 + ((c - 0xD800) << 10) + ((lo - 0xDC00) & 1023); i += 2;
            }
            if (!(k = put(d, at, size, c))) break;
            at += k;
        }
    } else {
        for (k = 0; k < n && p[k]; k++) ;
        n = k;
        if (is_utf8(p, n)) {                    /* auch als Latin-1 ausgegebenes UTF-8 */
            at = n < size ? n : size - 1;
            while (at && at < n && (p[at] & 0xC0) == 0x80) at--;
            memcpy(d, p, at);
        } else for (size_t i = 0; i < n; i++) { if (!(k = put(d, at, size, p[i]))) break; at += k; }
    }
    d[at] = 0;
    while (at && (unsigned char)d[at - 1] <= ' ') d[--at] = 0;
    for (k = 0; d[k] == ' '; k++) ;
    if (k) memmove(d, d + k, at - k + 1);
}

/* ---------------------------------------------------------------- Etiketten */

typedef struct {
    char title[128], artist[64], band[64], album[96], year[8], track[16], disc[16];
    char *lyrics;                               /* nur wenn verlangt */
    Buf *pic; int pic_front, want_text, want_lyrics;
    int secs, music;                            /* music: es ist wirklich Ton darin */
} Tag;

static size_t unsync(unsigned char *p, size_t n)                /* FF 00 -> FF */
{
    size_t w = 0;
    for (size_t i = 0; i < n; i++) { p[w++] = p[i]; if (p[i] == 0xFF && i + 1 < n && !p[i + 1]) i++; }
    return w;
}
static void take_pic(Tag *g, const unsigned char *p, size_t n, int type)
{
    char *q;
    if (n < 100 || (g->pic->n && (g->pic_front || type != 3))) return;
    if (!((p[0] == 0xFF && p[1] == 0xD8) || !memcmp(p, "\x89PNG", 4))) return;
    if (!(q = realloc(g->pic->p, n + 1))) return;
    g->pic->p = q; g->pic->cap = n + 1; g->pic->n = n;
    memcpy(q, p, n);
    g->pic_front = type == 3;
}
static void id3_frame(Tag *g, const char *id, unsigned char *p, size_t n)
{
    static const struct { const char *a, *b; int k; } map[] = { { "TIT2", "TT2", 0 }, { "TPE1", "TP1", 1 }, { "TPE2", "TP2", 2 },
        { "TALB", "TAL", 3 }, { "TDRC", "TYE", 4 }, { "TYER", "TYE", 4 }, { "TRCK", "TRK", 5 }, { "TPOS", "TPA", 6 } };
    char *const dst[] = { g->title, g->artist, g->band, g->album, g->year, g->track, g->disc };
    const size_t size[] = { sizeof(g->title), sizeof(g->artist), sizeof(g->band), sizeof(g->album), 5, sizeof(g->track), sizeof(g->disc) };
    if (n < 2) return;
    if (id[0] == 'T') {
        for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++)
            if ((!strcmp(id, map[i].a) || !strcmp(id, map[i].b)) && !dst[map[i].k][0]) { to_utf8(dst[map[i].k], size[map[i].k], p[0], p + 1, n - 1); break; }
        return;
    }
    if (!strcmp(id, "APIC") || !strcmp(id, "PIC")) {
        size_t i = 1, wide = p[0] == 1 || p[0] == 2;
        int type;
        if (!id[3]) i += 3; else { while (i < n && p[i]) i++; i++; }
        if (i >= n) return;
        type = p[i++];
        if (wide) { while (i + 1 < n && (p[i] || p[i + 1])) i += 2; i += 2; }       /* die Beschreibung endet mit zwei Nullen */
        else { while (i < n && p[i]) i++; i++; }
        if (i < n) take_pic(g, p + i, n - i, type);
    }
    if ((!strcmp(id, "USLT") || !strcmp(id, "ULT")) && n > 5 && !g->lyrics) {
        size_t i = 4;
        if (p[0] == 1 || p[0] == 2) { while (i + 1 < n && (p[i] || p[i + 1])) i += 2; i += 2; }
        else { while (i < n && p[i]) i++; i++; }
        if (i < n && (g->lyrics = malloc((n - i) * 2 + 4))) to_utf8(g->lyrics, (n - i) * 2 + 4, p[0], p + i, n - i);
    }
}
static int wanted(const Tag *g, const char *id)
{
    if (id[0] == 'T') return g->want_text;
    if (!strcmp(id, "APIC") || !strcmp(id, "PIC")) return g->pic != NULL;
    return g->want_lyrics && (!strcmp(id, "USLT") || !strcmp(id, "ULT"));
}
static long id3v2(FILE *f, long at, Tag *g)                      /* Rueckgabe: Laenge des Etiketts, 0 = keins */
{
    unsigned char h[10], *whole = NULL;
    long len, pos = 0, total;
    int v, hl;
    if (fseek(f, at, SEEK_SET) || fread(h, 1, 10, f) != 10 || memcmp(h, "ID3", 3)) return 0;
    v = h[3]; len = (long)safe7(h + 6); total = len + 10 + (v == 4 && h[5] & 16 ? 10 : 0);
    if (v < 2 || v > 4) return total;
    hl = v == 2 ? 6 : 10;
    if (v < 4 && h[5] & 0x80) {                  /* alles verschluesselt: ganz laden */
        if (len > PIC_MAX || !(whole = malloc((size_t)len + 1))) return total;
        len = (long)unsync(whole, fread(whole, 1, (size_t)len, f));
    }
#define RD(off, d, n) (whole ? (off) + (long)(n) <= len ? (memcpy(d, whole + (off), n), 1) : 0 \
                             : !fseek(f, at + 10 + (off), SEEK_SET) && fread(d, 1, n, f) == (size_t)(n))
    if (h[5] & 0x40 && v > 2 && RD(0, h, 4)) pos = v == 4 ? (long)safe7(h) : (long)be(h, 4) + 4;
    while (pos >= 0 && pos + hl < len && RD(pos, h, hl) && h[0] >= 'A' && h[0] <= 'Z') {
        char id[5] = { 0 };
        long n = v == 2 ? (long)be(h + 3, 3) : v == 3 ? (long)be(h + 4, 4) : (long)safe7(h + 4);
        memcpy(id, h, v == 2 ? 3 : 4);
        pos += hl;
        if (n < 0 || n > len - pos) break;
        if (n && n < PIC_MAX && wanted(g, id) && !(v == 3 && h[9] & 0xC0) && !(v == 4 && h[9] & 0x0C)) {
            unsigned char *p = malloc((size_t)n + 1);
            if (p && RD(pos, p, (size_t)n)) {
                size_t k = (size_t)n, skip = v == 4 && h[9] & 1 && n > 4 ? 4 : 0;
                if (v == 4 && h[9] & 2) { memmove(p, p + skip, k -= skip); k = unsync(p, k); skip = 0; }
                id3_frame(g, id, p + skip, k - skip);
            }
            free(p);
        }
        pos += n;
    }
#undef RD
    free(whole);
    return total;
}
static void id3v1(const unsigned char *p, Tag *g)
{
    char b[8];
    if (memcmp(p, "TAG", 3)) return;
    if (!g->title[0]) to_utf8(g->title, sizeof(g->title), 0, p + 3, 30);
    if (!g->artist[0]) to_utf8(g->artist, sizeof(g->artist), 0, p + 33, 30);
    if (!g->album[0]) to_utf8(g->album, sizeof(g->album), 0, p + 63, 30);
    to_utf8(b, sizeof(b), 0, p + 93, 4);
    if (!g->year[0]) memcpy(g->year, b, sizeof(b));
    if (!g->track[0] && !p[125] && p[126]) snprintf(g->track, sizeof(g->track), "%d", p[126]);
}
static int mp3_frame(const unsigned char *h, int *rate, int *spf, int *kbit, int *len)
{
    static const short br[5][15] = {
        { 0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448 }, { 0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384 },
        { 0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320 }, { 0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256 },
        { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160 } };
    static const int sr[3] = { 44100, 48000, 32000 };
    int ver = h[1] >> 3 & 3, lay = 4 - (h[1] >> 1 & 3), b = h[2] >> 4, s = h[2] >> 2 & 3;
    if (h[0] != 0xFF || (h[1] & 0xE0) != 0xE0 || ver == 1 || lay == 4 || !b || b == 15 || s == 3) return 0;
    *rate = sr[s] >> (ver == 3 ? 0 : ver == 2 ? 1 : 2);
    *kbit = br[ver == 3 ? lay - 1 : lay == 1 ? 3 : 4][b];
    *spf = lay == 1 ? 384 : lay == 3 && ver != 3 ? 576 : 1152;
    *len = lay == 1 ? (12000 * *kbit / *rate + (h[2] >> 1 & 1)) * 4 : *spf / 8 * 1000 * *kbit / *rate + (h[2] >> 1 & 1);
    return 1;
}
static void read_mp3(FILE *f, Tag *g)
{
    unsigned char *b = malloc(65536), v1[128];
    long at = 0, n, size;
    int got;
    while ((n = id3v2(f, at, g)) > 0) at += n;
    fseek(f, 0, SEEK_END); size = ftell(f);
    if (!g->want_text) { free(b); return; }
    if (size > 128 && !fseek(f, size - 128, SEEK_SET) && fread(v1, 1, 128, f) == 128) { id3v1(v1, g); if (!memcmp(v1, "TAG", 3)) size -= 128; }
    if (!b || fseek(f, at, SEEK_SET)) { free(b); return; }
    got = (int)fread(b, 1, 65536, f);
    for (int i = 0; i + 4 < got; i++) {
        int r, spf, k, len, r2, s2, k2, l2;
        if (!mp3_frame(b + i, &r, &spf, &k, &len)) continue;
        if (i + len + 4 < got && !mp3_frame(b + i + len, &r2, &s2, &k2, &l2)) continue;   /* Zufall */
        g->music = 1;
        g->secs = (int)((size - at - i) / (k * 125.) + .5);
        for (int j = i + 4; j < i + 60 && j + 18 < got; j++) {
            unsigned fr = 0;
            if ((!memcmp(b + j, "Xing", 4) || !memcmp(b + j, "Info", 4)) && b[j + 7] & 1) fr = be(b + j + 8, 4);
            else if (!memcmp(b + j, "VBRI", 4)) fr = be(b + j + 14, 4);
            if (fr) { g->secs = (int)((double)fr * spf / r + .5); break; }
        }
        break;
    }
    free(b);
}
static void flac_comment(Tag *g, unsigned char *p, size_t n)
{
    static const char *const key[] = { "TITLE=", "ARTIST=", "ALBUMARTIST=", "ALBUM=", "DATE=", "TRACKNUMBER=", "DISCNUMBER=", "LYRICS=", "UNSYNCEDLYRICS=" };
    char *const dst[] = { g->title, g->artist, g->band, g->album, g->year, g->track, g->disc };
    const size_t size[] = { sizeof(g->title), sizeof(g->artist), sizeof(g->band), sizeof(g->album), 5, sizeof(g->track), sizeof(g->disc) };
    size_t at;
    unsigned cnt;
    if (n < 8 || le32(p) > n - 8) return;
    at = 4 + le32(p); cnt = le32(p + at); at += 4;
    while (cnt-- && at + 4 <= n) {
        size_t l = le32(p + at);
        at += 4;
        if (l > n - at) break;
        for (int i = 0; i < 9; i++) {
            size_t k = strlen(key[i]);
            if (l <= k || strncasecmp((char *)p + at, key[i], k)) continue;
            if (i < 7) { if (g->want_text && !dst[i][0]) to_utf8(dst[i], size[i], 3, p + at + k, l - k); }
            else if (g->want_lyrics && !g->lyrics && (g->lyrics = malloc(l + 1))) to_utf8(g->lyrics, l + 1, 3, p + at + k, l - k);
            break;
        }
        at += l;
    }
}
static void read_flac(FILE *f, Tag *g)
{
    unsigned char h[4];
    long at = id3v2(f, 0, g);
    if (fseek(f, at, SEEK_SET) || fread(h, 1, 4, f) != 4 || memcmp(h, "fLaC", 4)) return;
    for (at += 4; !fseek(f, at, SEEK_SET) && fread(h, 1, 4, f) == 4; ) {
        size_t n = be(h + 1, 3);
        int type = h[0] & 127;
        unsigned char *p = NULL;
        if ((type == 0 || type == 4 || (type == 6 && g->pic)) && n && (p = malloc(n)) && fread(p, 1, n, f) == n) {
            if (type == 0 && n >= 18) {
                g->music = 1;
                unsigned r = be(p + 10, 3) >> 4;
                double total = (p[13] & 15) * 4294967296. + be(p + 14, 4);
                if (r) g->secs = (int)(total / r + .5);
            } else if (type == 4) flac_comment(g, p, n);
            else if (type == 6 && n > 32) {
                size_t i = 4, l = be(p + i, 4);
                if (l < n - 32) { i += 4 + l; l = be(p + i, 4); if (l < n - i - 24) { i += 4 + l + 16; l = be(p + i, 4); i += 4; if (l <= n - i) take_pic(g, p + i, l, (int)be(p, 4)); } }
            }
        }
        free(p);
        at += 4 + (long)n;
        if (h[0] & 128) break;
    }
}
static void read_m4a(FILE *f, Tag *g)
{
    static const char *const key[] = { "\251nam", "\251ART", "aART", "\251alb", "\251day", "trkn", "disk", "\251lyr", "covr" };
    char *const dst[] = { g->title, g->artist, g->band, g->album, g->year, g->track, g->disc };
    const size_t size[] = { sizeof(g->title), sizeof(g->artist), sizeof(g->band), sizeof(g->album), 5, sizeof(g->track), sizeof(g->disc) };
    char kind[5];
    long s, e, a, b, d, de;
    Mp4 m;
    if (g->want_text && !mp4_open(&m, f, 0)) { g->music = 1; g->secs = (int)(m.dur + .5); mp4_close(&m); }
    fseek(f, 0, SEEK_END);
    if (mp4_box(f, 0, ftell(f), "moov", NULL, &s, &e) || mp4_box(f, s, e, "udta", NULL, &s, &e) || mp4_box(f, s, e, "meta", NULL, &s, &e)) return;
    if (mp4_box(f, s + 4, e, "ilst", NULL, &a, &b) && mp4_box(f, s, e, "ilst", NULL, &a, &b)) return;
    for (int n = 0; n < 500 && !mp4_box(f, a, b, NULL, kind, &s, &e); a = e, n++) {
        unsigned char *p;
        int i;
        size_t l;
        for (i = 0; i < 9 && memcmp(kind, key[i], 4); i++) ;
        if (i == 9 || (i < 7 ? !g->want_text : i == 7 ? !g->want_lyrics || g->lyrics != NULL : !g->pic || g->pic->n)) continue;
        if (mp4_box(f, s, e, "data", NULL, &d, &de) || de - d <= 8 || de - d > PIC_MAX) continue;
        l = (size_t)(de - d - 8);
        if (!(p = malloc(l + 1))) continue;
        if (!fseek(f, d + 8, SEEK_SET) && fread(p, 1, l, f) == l) {
            if (i == 8) take_pic(g, p, l, 3);
            else if (i == 7) { if ((g->lyrics = malloc(l * 2 + 4))) to_utf8(g->lyrics, l * 2 + 4, 3, p, l); }
            else if (i == 5 || i == 6) { if (l >= 4) snprintf(dst[i], size[i], "%u", be(p + 2, 2)); }
            else if (!dst[i][0]) to_utf8(dst[i], size[i], 3, p, l);
        }
        free(p);
    }
}
static int read_tag(const char *path, Tag *g)
{
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    if (!strcasecmp(ext(path), "flac")) read_flac(f, g); else if (is_m4a(ext(path))) read_m4a(f, g); else read_mp3(f, g);
    fclose(f);
    return 0;
}

/* ---------------------------------------------------------------- Suchen */

static int is_disc(const char *s)               /* "CD1", "Disc 2", "CD" */
{
    size_t k = !strncasecmp(s, "disc", 4) || !strncasecmp(s, "disk", 4) ? 4 : !strncasecmp(s, "cd", 2) ? 2 : 0;
    return k && strspn(s + k, " -_0123456789") == strlen(s + k);
}
static void parent(char *d, size_t n, const char *p)          /* Ordner mit "/" am Ende, "" = keiner */
{
    snprintf(d, n, "%.*s", (int)(base(p) - p), p);
}
static void add_file(Set *s, const char *path, const char *dir)
{
    Tag g;
    File *f;
    char name[260], *e, *q;
    if (strlen(path) >= sizeof(f->t.url)) { plat_log("folder: Pfad zu lang: %.80s...", path); return; }
    if (s->n == s->cap) {
        File *p = realloc(s->f, (size_t)(s->cap + 64 + s->cap / 2) * sizeof(*p));
        if (!p) return;
        s->f = p; s->cap += 64 + s->cap / 2;
    }
    memset(&g, 0, sizeof(g)); g.want_text = 1;
    if (read_tag(path, &g)) return;
    if (!g.music) { plat_log("folder: kein Ton in %.120s", path); return; }
    f = &s->f[s->n++]; (*s->count)++;
    memset(f, 0, sizeof(*f));
    f->no = atoi(g.track); f->disc = atoi(g.disc);
    parent(name, sizeof(name), path);
    if (!f->disc && name[0]) {                  /* sonst sagt es der Ordner: "CD2" */
        name[strlen(name) - 1] = 0;
        if (is_disc(base(name))) f->disc = atoi(base(name) + strcspn(base(name), "0123456789"));
    }

    /* Was fehlt, sagt der Dateiname: "07 Interpret - Titel" */
    snprintf(name, sizeof(name), "%s", base(path));
    if ((e = strrchr(name, '.'))) *e = 0;
    q = name;
    {
        int d = (int)strspn(q, "0123456789");
        if (d && d < 4 && strchr(" .-_", q[d]) && q[d]) {
            int no = atoi(q);
            char *r = q + d + strspn(q + d, " .-_");
            if (*r) { q = r; if (!f->no) f->no = no; }
        }
    }
    if (!g.title[0]) {
        char *dash = strstr(q, " - ");
        if (dash && !g.artist[0]) { *dash = 0; to_utf8(g.artist, sizeof(g.artist), 0, (unsigned char *)q, strlen(q)); q = dash + 3; }
        to_utf8(g.title, sizeof(g.title), 0, (unsigned char *)q, strlen(q));
    }
    f->has_album = g.album[0] != 0;
    memcpy(f->t.title, g.title, sizeof(g.title));
    memcpy(f->t.artist, g.artist[0] ? g.artist : g.band, sizeof(g.artist));
    memcpy(f->t.album, g.album, sizeof(g.album));
    memcpy(f->t.year, g.year, sizeof(g.year));
    f->t.secs = g.secs;
    strcpy(f->t.suffix, is_m4a(ext(path)) ? "m4a" : strcasecmp(ext(path), "flac") ? "mp3" : "flac");
    strcpy(f->t.url, path);
    make_id(f->t.id, sizeof(f->t.id), path, "");
    snprintf(f->dir, sizeof(f->dir), "%s", dir);
}
void local_join(char *out, size_t size, const char *dir, const char *name)
{
    size_t n = strlen(dir);
    snprintf(out, size, "%s%s%s", dir, !n || dir[n - 1] == ':' || dir[n - 1] == '/' ? "" : "/", name);
}
void local_up(char *d)
{
    for (int i = 0; plat_drives[i]; i++) if (!strcmp(d, plat_drives[i])) { d[0] = 0; return; }
    char *b = (char *)base(d);
    *b = 0;
    if (b > d + 1 && b[-1] == '/') b[-1] = 0;
}
static int by_name(const void *a, const void *b) { return strcasecmp(a, b); }
int local_dirs(const char *dir, char (**names)[256], int *n, int *files)
{
    char (*l)[256] = NULL;
    int k = 0, cap = 0;
    DIR *d;
    struct dirent *e;
    *names = NULL; *n = *files = 0;
    if (!dir[0]) {
        for (int i = 0; plat_drives[i]; i++) if ((d = opendir(plat_drives[i]))) {
            void *p = realloc(l, (size_t)(k + 1) * 256);
            closedir(d);
            if (!p) break;
            l = p; snprintf(l[k++], 256, "%s", plat_drives[i]);
        }
        *names = l; *n = k;
        return 0;
    }
    if (!(d = opendir(dir))) { plat_log("folder: %.120s laesst sich nicht oeffnen, errno %d", dir, errno); return -1; }
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.' || strlen(e->d_name) > 255) continue;
        if (!plat_is_dir(dir, e)) { *files += is_music(ext(e->d_name)); continue; }
        if (k == cap) {
            void *p = realloc(l, (size_t)(cap + 64) * 256);
            if (!p) break;
            l = p; cap += 64;
        }
        strcpy(l[k++], e->d_name);
    }
    closedir(d);
    if (k) qsort(l, (size_t)k, 256, by_name);
    *names = l; *n = k;
    return 0;
}

static int count_all(const char *dir, int depth)
{
    char (*l)[256], p[520];
    int n, files;
    if (local_dirs(dir, &l, &n, &files)) return 0;
    for (int i = 0; i < n && depth < DEPTH; i++) { local_join(p, sizeof(p), dir, l[i]); files += count_all(p, depth + 1); }
    free(l);
    return files;
}
static void found_add(Found **f, int *n, const char *path, int files, int sub)
{
    Found *p;
    if (strlen(path) >= 160 || !(p = realloc(*f, (size_t)(*n + 1) * sizeof(*p)))) return;
    *f = p; p += (*n)++;
    snprintf(p->path, sizeof(p->path), "%s", path); p->files = files; p->sub = sub;
}
static void find_top(const char *dir, Found **f, int *n)         /* der Ordner, dann seine Unterordner mit Musik */
{
    char (*l)[256], p[520];
    int k, files, own, with = 0, at = *n, *c;
    if (local_dirs(dir, &l, &k, &files)) return;
    own = files;
    if (!(c = calloc((size_t)k + 1, sizeof(int)))) { free(l); return; }
    for (int i = 0; i < k; i++) { local_join(p, sizeof(p), dir, l[i]); c[i] = count_all(p, 1); files += c[i]; with += c[i] > 0; }
    if (files) {
        found_add(f, n, dir, files, 0);
        if (*n > at && with <= 12 && (with > 1 || (with && own)))
            for (int i = 0; i < k; i++) if (c[i]) { local_join(p, sizeof(p), dir, l[i]); found_add(f, n, p, c[i], 1); }
    }
    free(c); free(l);
}
void local_find(Found **f, int *n)
{
    static const char *const skip[] = { "app", "appmeta", "appkit", "addcont", "addcont_mai", "bgdl", "cache", "calendar", "license", "mms", "mtp",
        "nonpdrm", "package", "patch", "picture", "psm", "pspemu", "SceIoTrash", "ShaRKF00D", "System Volume Information", "tai", "temp", "theme",
        "user", "video", "VitaShell", "VPK", "ABM", "eex", "mai", "savedata", "shaders", NULL };
    *f = NULL; *n = 0;
    for (int d = 0; plat_drives[d]; d++) {
        char (*l)[256], (*l2)[256], p[520], q[800];
        int k, k2, files, j;
        if (!strcmp(plat_drives[d], "music0:")) { find_top("music0:", f, n); continue; }
        if (!strcmp(plat_drives[d], "ur0:") || local_dirs(plat_drives[d], &l, &k, &files)) continue;
        for (int i = 0; i < k; i++) {
            for (j = 0; skip[j] && strcasecmp(skip[j], l[i]); j++) ;
            if (skip[j]) continue;
            local_join(p, sizeof(p), plat_drives[d], l[i]);
            if (strcasecmp(l[i], "data")) { find_top(p, f, n); continue; }
            if (local_dirs(p, &l2, &k2, &files)) continue;      /* data: jede App hat hier ihren Ordner */
            for (j = 0; j < k2; j++) if (strcmp(l2[j], "VitaSubsonic")) { local_join(q, sizeof(q), p, l2[j]); find_top(q, f, n); }
            free(l2);
        }
        free(l);
    }
}

typedef struct { char (*name)[256]; unsigned char *isdir; int n, cap; } Names;
static int walk(Set *s, const char *dir, const char *album_dir, int depth)
{
    DIR *d = opendir(dir);
    struct dirent *e;
    Names l = { 0 };
    if (!d) { plat_log("folder: %.120s laesst sich nicht oeffnen, errno %d", dir, errno); return -1; }
    while ((e = readdir(d))) {                  /* erst sammeln: nie viele Ordner zugleich offen halten */
        int sub = plat_is_dir(dir, e);
        const char *x = ext(e->d_name);
        if (sub && !strcmp(e->d_name, "VitaSubsonic")) continue;      /* die Offline-Alben stehen schon unter Offline */
        if (e->d_name[0] == '.' || strlen(e->d_name) > 255) continue;     /* auch "._Titel.mp3" vom Mac */
        if (!sub && !is_music(x)) continue;
        if (l.n == l.cap) {
            void *p = realloc(l.name, (size_t)(l.cap + 64) * 2 * 256), *q;
            if (!p) break;
            l.name = p;
            if (!(q = realloc(l.isdir, (size_t)(l.cap + 64) * 2))) break;
            l.isdir = q; l.cap = (l.cap + 64) * 2;
        }
        strcpy(l.name[l.n], e->d_name); l.isdir[l.n++] = (unsigned char)sub;
    }
    closedir(d);
    for (int i = 0; i < l.n && !*s->stop; i++) {
        char p[520];
        local_join(p, sizeof(p), dir, l.name[i]);
        if (!l.isdir[i]) add_file(s, p, album_dir);
        else if (depth < DEPTH) walk(s, p, is_disc(l.name[i]) ? album_dir : p, depth + 1);
    }
    free(l.name); free(l.isdir);
    return 0;
}

static int by_dir(const void *a, const void *b)
{
    const File *x = a, *y = b;
    int r = strcmp(x->dir, y->dir);
    return r ? r : (r = strcasecmp(x->t.album, y->t.album)) ? r : strcmp(x->t.url, y->t.url);
}
static int by_album(const void *a, const void *b)
{
    const File *x = a, *y = b;
    int r = strcasecmp(x->t.album, y->t.album);
    if (!r) r = strcmp(x->t.albumid, y->t.albumid);
    if (!r) r = x->disc - y->disc;
    if (!r) r = x->no - y->no;
    return r ? r : strcasecmp(x->t.url, y->t.url);
}
int local_scan(const char *dir, Album **a, int *na, Track **t, int *nt, volatile int *count, volatile int *stop)
{
    Set s = { 0 };
    *a = NULL; *t = NULL; *na = *nt = 0;
    s.count = count; s.stop = stop;
    if (walk(&s, dir, dir, 0)) return -1;
    if (!s.n) return 0;
    qsort(s.f, (size_t)s.n, sizeof(File), by_dir);
    for (int i = 0, j; i < s.n; i = j) {        /* je Ordner */
        const char *name = base(s.f[i].dir);
        int albums = 0, mix;
        for (j = i; j < s.n && !strcmp(s.f[j].dir, s.f[i].dir); j++) {
            if (!s.f[j].has_album) snprintf(s.f[j].t.album, sizeof(s.f[j].t.album), "%s", name[0] ? name : "Music");
            albums += j == i || strcasecmp(s.f[j].t.album, s.f[j - 1].t.album);
        }
        mix = j - i >= 4 && albums * 2 > j - i;                  /* eigene Mischung: fast jeder Titel von einem anderen Album */
        for (int k = i; k < j; k++) {
            File *f = &s.f[k];
            char low[96];
            if (mix) snprintf(f->t.album, sizeof(f->t.album), "%s", name[0] ? name : "Music");
            if (mix) {                          /* Titelnummern der einzelnen Alben taugen hier nicht: Dateiname */
                const char *b = base(f->t.url);
                f->disc = 0; f->no = b[0] >= '0' && b[0] <= '9' ? atoi(b) : 0;
            }
            snprintf(low, sizeof(low), "%s", f->t.album);
            for (char *c = low; *c; c++) if (*c >= 'A' && *c <= 'Z') *c += 32;
            make_id(f->t.albumid, sizeof(f->t.albumid), f->dir, low);
        }
    }
    qsort(s.f, (size_t)s.n, sizeof(File), by_album);
    *t = malloc((size_t)s.n * sizeof(Track)); *a = calloc((size_t)s.n, sizeof(Album));
    if (!*t || !*a) { free(*t); free(*a); *t = NULL; *a = NULL; free(s.f); return 0; }
    for (int i = 0; i < s.n; i++) {
        const Track *f = &s.f[i].t;
        Album *b = *na ? &(*a)[*na - 1] : NULL;
        (*t)[i] = *f;
        if (!b || strcmp(b->id, f->albumid)) {
            b = &(*a)[(*na)++];
            memcpy(b->id, f->albumid, sizeof(b->id)); memcpy(b->title, f->album, sizeof(b->title));
            memcpy(b->artist, f->artist, sizeof(b->artist)); memcpy(b->year, f->year, sizeof(b->year));
        } else {
            if (!b->artist[0]) memcpy(b->artist, f->artist, sizeof(b->artist));
            else if (f->artist[0] && strcasecmp(b->artist, f->artist)) strcpy(b->artist, "Various Artists");
            if (strcmp(b->year, f->year)) b->year[0] = 0;
        }
    }
    for (int i = 0, k = 0; i < *na; i++) {      /* dasselbe Album in zwei Ordnern: der Ordner unterscheidet sie */
        Album *b = &(*a)[i];
        int twin = (i && !strcasecmp(b->title, b[-1].title)) || (i + 1 < *na && !strcasecmp(b->title, b[1].title));
        while (strcmp(s.f[k].t.albumid, b->id)) k++;
        if (twin) {
            const char *d = s.f[k].dir + strlen(dir);
            while (*d == '/') d++;
            snprintf(b->artist, sizeof(b->artist), "%.60s", *d ? d : base(s.f[k].dir));
        }
    }
    *nt = s.n;
    free(s.f);
    return 0;
}

/* ---------------------------------------------------------------- Cover und Texte */

static struct Where { char id[48], path[256]; } *where;
static int nwhere;
static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;

void local_set(const Track *t, int n)
{
    struct Where *w = malloc((size_t)(n + 1) * sizeof(*w));
    if (!w) return;
    for (int i = 0; i < n; i++) { memcpy(w[i].id, t[i].albumid, sizeof(w[i].id)); memcpy(w[i].path, t[i].url, sizeof(w[i].path)); }
    pthread_mutex_lock(&m);
    free(where); where = w; nwhere = n;
    pthread_mutex_unlock(&m);
}
static int read_file(const char *path, Buf *b, long max)
{
    FILE *f = fopen(path, "rb");
    long n;
    char *q;
    b->n = 0;
    if (!f) return -1;
    fseek(f, 0, SEEK_END); n = ftell(f); rewind(f);
    if (n > 0 && n <= max && (q = realloc(b->p, (size_t)n + 1))) { b->p = q; b->cap = (size_t)n + 1; b->n = fread(q, 1, (size_t)n, f); q[b->n] = 0; }
    fclose(f);
    return b->n ? 0 : -1;
}
int local_cover(const char *id, Buf *b)
{
    static const char *const name[] = { "folder.jpg", "cover.jpg", "front.jpg", "folder.png", "cover.png", "front.png", "folder.jpeg", "cover.jpeg" };
    char p[4][256], q[300];
    int n = 0, all = 0, seen = 0;
    b->n = 0;
    pthread_mutex_lock(&m);
    for (int i = 0; i < nwhere; i++) all += !strcmp(where[i].id, id);
    for (int i = 0; i < nwhere && n < 4; i++)                  /* vier quer durchs Album, so ist jede CD dabei */
        if (!strcmp(where[i].id, id) && seen++ >= n * all / 4) memcpy(p[n++], where[i].path, sizeof(p[0]));
    pthread_mutex_unlock(&m);
    if (!n) return -1;
    for (int k = 0; k < n; k++) {               /* Ordner des Titels, bei "CD1" auch der darueber */
        char d[2][260];
        parent(d[0], sizeof(d[0]), p[k]);
        memcpy(d[1], d[0], sizeof(d[1]));
        if (d[1][0]) d[1][strlen(d[1]) - 1] = 0;
        if (is_disc(base(d[1]))) *(char *)base(d[1]) = 0; else d[1][0] = 0;
        if (k) { char e[260]; parent(e, sizeof(e), p[k - 1]); if (!strcmp(e, d[0])) continue; }
        for (int j = 0; j < 2 && d[j][0]; j++) for (size_t i = 0; i < sizeof(name) / sizeof(name[0]); i++) {
            snprintf(q, sizeof(q), "%s%s", d[j], name[i]);
            if (!read_file(q, b, PIC_MAX)) return 0;
        }
    }
    for (int i = 0; i < n; i++) {
        Tag g;
        memset(&g, 0, sizeof(g)); g.pic = b;
        read_tag(p[i], &g);
        if (b->n) return 0;
    }
    return -1;
}
int local_lyrics(const Track *t, Lyrics *l)
{
    char p[260];
    Buf b = { 0 };
    Tag g;
    memset(l, 0, sizeof(*l));
    snprintf(p, sizeof(p), "%.*slrc", (int)(ext(t->url) - t->url), t->url);
    if (!read_file(p, &b, 1 << 20)) {
        char *u = malloc(b.n * 2 + 1);
        if (u) { to_utf8(u, b.n * 2 + 1, (unsigned char)b.p[0] >= 0xFE ? 1 : 0, (unsigned char *)b.p, b.n); lyrics_parse(l, strncmp(u, "\xEF\xBB\xBF", 3) ? u : u + 3); free(u); }
    }
    free(b.p);
    if (l->n) return 0;
    memset(&g, 0, sizeof(g)); g.want_lyrics = 1;
    read_tag(t->url, &g);
    if (g.lyrics) { for (char *c = g.lyrics; *c; c++) if (*c == '\r' && c[1] != '\n') *c = '\n'; lyrics_parse(l, g.lyrics); free(g.lyrics); }
    return l->n ? 0 : -1;
}
