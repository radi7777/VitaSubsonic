#include <stdlib.h>
#include <string.h>
#include "mp4.h"
#define MAXN 2000000

static unsigned be(const unsigned char *p, int n) { unsigned v = 0; while (n--) v = v << 8 | *p++; return v; }
static int get(FILE *f, long at, void *d, size_t n) { return fseek(f, at, SEEK_SET) || fread(d, 1, n, f) != n; }

int mp4_box(FILE *f, long at, long end, const char *want, char kind[5], long *s, long *e)
{
    unsigned char h[16];
    for (int i = 0; i < 4096 && at >= 0 && at <= end - 8 && !get(f, at, h, 8); i++) {
        unsigned n = be(h, 4);
        long head = 8;
        if (n == 1) { if (get(f, at + 8, h + 8, 8) || be(h + 8, 4)) return -1; n = be(h + 12, 4); head = 16; }
        else if (!n) n = (unsigned)(end - at);
        if (n < (unsigned)head || n > (unsigned long)(end - at)) return -1;
        if (!want || !memcmp(h + 4, want, 4)) {
            if (kind) { memcpy(kind, h + 4, 4); kind[4] = 0; }
            *s = at + head; *e = at + (long)n;
            return 0;
        }
        at += (long)n;
    }
    return -1;
}
static unsigned *list(FILE *f, long s, long e, long at, unsigned per, unsigned *n)       /* Zahl, dann je per Werte zu 32 Bit */
{
    unsigned char h[4], *b;
    unsigned *v;
    if (e - s < at + 4 || get(f, s + at, h, 4)) return NULL;
    *n = be(h, 4);
    if (!*n || *n > MAXN || *n * per > (unsigned long)(e - s - at - 4) / 4) return NULL;
    v = malloc((size_t)*n * per * 4);
    if (!v) return NULL;
    b = (unsigned char *)v;
    if (get(f, s + at + 4, b, (size_t)*n * per * 4)) { free(v); return NULL; }
    for (size_t i = 0; i < (size_t)*n * per; i++) v[i] = be(b + i * 4, 4);
    return v;
}
typedef struct { const unsigned char *p; int at, end; } Bits;
static unsigned bits(Bits *b, int n) { unsigned v = 0; while (n--) { v = v << 1 | (b->at < b->end ? b->p[b->at >> 3] >> (7 - (b->at & 7)) & 1 : 0); b->at++; } return v; }
static int rate_of(Bits *b)
{
    static const int r[] = { 96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350 };
    unsigned i = bits(b, 4);
    return i == 15 ? (int)bits(b, 24) : i < 13 ? r[i] : 0;
}
static int codec(Mp4 *m, FILE *f, long s, long e)               /* stsd: nur AAC-LC und HE-AAC, hoechstens stereo */
{
    unsigned char b[2048];
    size_t n = (size_t)(e - s) < sizeof(b) ? (size_t)(e - s) : sizeof(b), i;
    Bits a;
    unsigned type;
    if (e - s < 44 || get(f, s, b, n) || memcmp(b + 12, "mp4a", 4)) return -1;
    for (i = 44; i + 12 < n && memcmp(b + i, "esds", 4); i++) ;
    if (i + 12 >= n) return -1;
    for (i += 8; i + 2 < n; ) {                 /* ES 3, darin Decoder 4, darin die Angaben 5 */
        int tag = b[i++], len = 0;
        for (int k = 0; k < 4 && i < n; k++) { len = len << 7 | (b[i] & 127); if (!(b[i++] & 128)) break; }
        if (tag == 3) { if (i + 3 > n) return -1; int fl = b[i + 2]; i += 3 + (fl & 128 ? 2 : 0) + (fl & 32 ? 2 : 0); if (fl & 64 && i < n) i += 1u + b[i]; }
        else if (tag == 4) { if (i >= n || (b[i] != 0x40 && b[i] != 0x67)) return -1; i += 13; }
        else if (tag == 5) {
            if (len < 2 || i + (size_t)len > n) return -1;
            a = (Bits){ b + i, 0, len * 8 };
            if ((type = bits(&a, 5)) == 31) type = 32 + bits(&a, 6);
            m->rate = rate_of(&a); m->ch = (int)bits(&a, 4);
            if (type == 5 || type == 29) { rate_of(&a); type = bits(&a, 5); }
            if (!m->ch) m->ch = (int)be(b + 32, 2);
            return type == 2 && m->rate && (m->ch == 1 || m->ch == 2) ? 0 : -1;
        } else i += (size_t)len;
    }
    return -1;
}
static int track(Mp4 *m, FILE *f, long s, long e, int table)
{
    unsigned char h[32];
    long md, mde, a, b, st, ste;
    unsigned n, nc, ns, *sc = NULL, *ch = NULL, fixed, k = 0;
    long size;

    if (mp4_box(f, s, e, "mdia", NULL, &md, &mde) || mp4_box(f, md, mde, "hdlr", NULL, &a, &b) || b - a < 12 || get(f, a, h, 12) || memcmp(h + 8, "soun", 4)) return -1;
    if (mp4_box(f, md, mde, "mdhd", NULL, &a, &b) || b - a < 24 || get(f, a, h, 24)) return -1;
    m->scale = (int)be(h + (h[0] ? 20 : 12), 4);
    if (m->scale <= 0) return -1;
    if (h[0]) { if (b - a < 32 || get(f, a, h, 32)) return -1; m->dur = (be(h + 24, 4) * 4294967296. + be(h + 28, 4)) / m->scale; }
    else m->dur = (double)be(h + 16, 4) / m->scale;
    if (mp4_box(f, md, mde, "minf", NULL, &a, &b) || mp4_box(f, a, b, "stbl", NULL, &st, &ste)) return -1;
    if (mp4_box(f, st, ste, "stsd", NULL, &a, &b) || codec(m, f, a, b)) return -1;
    if (mp4_box(f, st, ste, "stts", NULL, &a, &b) || b - a < 16 || get(f, a, h, 16)) return -1;
    m->step = (int)be(h + 12, 4);
    if (m->step <= 0 || m->step > 1 << 20) return -1;
    if (!mp4_box(f, s, e, "edts", NULL, &a, &b) && !mp4_box(f, a, b, "elst", NULL, &a, &b) && b - a >= 20 && !get(f, a, h, 20) && !h[0]) {
        const unsigned lead = be(h + 12, 4);    /* so viel Stille stellt der Kodierer voran */
        if (lead < 10000) { m->lead = (int)lead; if (m->dur > (double)lead / m->scale) m->dur -= (double)lead / m->scale; }
    }
    if (mp4_box(f, st, ste, "stsz", NULL, &a, &b) || b - a < 12 || get(f, a, h, 12)) return -1;
    fixed = be(h + 4, 4); n = be(h + 8, 4);
    if (!n || n > MAXN) return -1;
    m->n = (int)n;
    if (!table) return 0;

    fseek(f, 0, SEEK_END); size = ftell(f);
    if (fixed) { if (!(m->size = malloc((size_t)n * 4))) return -1; for (unsigned i = 0; i < n; i++) m->size[i] = fixed; }
    else if (!(m->size = list(f, a, b, 8, 1, &n))) return -1;
    if (!(m->off = malloc((size_t)n * 4))) return -1;
    if (mp4_box(f, st, ste, "stsc", NULL, &a, &b) || !(sc = list(f, a, b, 4, 3, &ns))) return -1;
    if (!mp4_box(f, st, ste, "stco", NULL, &a, &b)) ch = list(f, a, b, 4, 1, &nc);
    else if (!mp4_box(f, st, ste, "co64", NULL, &a, &b) && (ch = list(f, a, b, 4, 2, &nc))) for (unsigned i = 0; i < nc; i++) ch[i] = ch[i * 2] ? 0xFFFFFFFFu : ch[i * 2 + 1];
    for (unsigned c = 0, r = 0; ch && c < nc && k < n; c++) {
        unsigned at = ch[c];
        while (r + 1 < ns && c + 1 >= sc[(r + 1) * 3]) r++;
        for (unsigned i = 0; i < sc[r * 3 + 1] && k < n; i++, k++) {
            if (at >= (unsigned long)size || m->size[k] > (unsigned long)size - at) { c = nc; break; }        /* abgeschnittene Datei */
            m->off[k] = at; at += m->size[k];
        }
    }
    free(sc); free(ch);
    m->n = (int)k;
    return k ? 0 : -1;
}
int mp4_open(Mp4 *m, FILE *f, int table)
{
    long size, s, e, a, b;
    memset(m, 0, sizeof(*m));
    if (fseek(f, 0, SEEK_END)) return -1;
    size = ftell(f);
    if (mp4_box(f, 0, size, "moov", NULL, &s, &e)) return -1;
    for (; !mp4_box(f, s, e, "trak", NULL, &a, &b); s = b) {
        if (!track(m, f, a, b, table)) return 0;
        mp4_close(m);
    }
    return -1;
}
void mp4_close(Mp4 *m) { free(m->off); free(m->size); memset(m, 0, sizeof(*m)); }
