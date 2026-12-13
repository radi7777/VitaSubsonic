#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cover.h"
#include "local.h"
#include "pod.h"
#include "plat.h"
#include "sub.h"
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_ONLY_BMP
#define STBI_NO_STDIO
#define STBI_MAX_DIMENSIONS 4096
#include "../vendor/stb_image.h"
#define MAXC 160

enum { FREE, WAIT, WORK, READY, UP, FAILED };
static struct C { char id[48]; int size, state, tex, has_color; unsigned used; double when; Color color; unsigned char *rgb; } ent[MAXC];
static unsigned frame = 1;
static char dir[128];
static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake = PTHREAD_COND_INITIALIZER;

static unsigned char *shrink(const unsigned char *s, int sw, int sh, int n)     /* Flaechenmittel, quadratisch beschnitten */
{
    unsigned char *d = malloc((size_t)(n * n * 3));
    int q = sw < sh ? sw : sh, ox = (sw - q) / 2, oy = (sh - q) / 2;
    float f = (float)q / n;
    if (!d) return NULL;
    for (int y = 0; y < n; y++) for (int x = 0; x < n; x++) {
        float a[3] = { 0 }, w = 0, x0 = x * f, x1 = x0 + (f > 1 ? f : 1), y0 = y * f, y1 = y0 + (f > 1 ? f : 1);
        for (int j = (int)y0; j < y1 && j < q; j++) {
            float wy = (j + 1 < y1 ? j + 1 : y1) - (j > y0 ? j : y0);
            for (int i = (int)x0; i < x1 && i < q; i++) {
                float k = wy * ((i + 1 < x1 ? i + 1 : x1) - (i > x0 ? i : x0));
                const unsigned char *p = s + ((oy + j) * sw + ox + i) * 3;
                a[0] += p[0] * k; a[1] += p[1] * k; a[2] += p[2] * k; w += k;
            }
        }
        for (int c = 0; c < 3; c++) d[(y * n + x) * 3 + c] = (unsigned char)(w > 0 ? a[c] / w + .5f : 0);
    }
    return d;
}

/* Haeufigste bunte Farbe, auf eine feste Helligkeit gebracht - wie cover.c der Amiga-App. */
static Color main_color(const unsigned char *p, int n)
{
    static struct { int n, r, g, b; } h[4096];
    int best = 0;
    for (int pass = 0; pass < 2 && !h[best].n; pass++) {
        memset(h, 0, sizeof(h));
        for (int i = 0; i < n * n; i += 7) {
            int r = p[i * 3], g = p[i * 3 + 1], b = p[i * 3 + 2], l = (r * 77 + g * 150 + b * 29) >> 8, k;
            int mx = r > g ? r : g, mn = r < g ? r : g;
            if (b > mx) mx = b;
            if (b < mn) mn = b;
            if (!pass ? mx - mn < 40 || l < 24 || l > 232 : l < 8 || l > 248) continue;
            k = r >> 4 << 8 | g >> 4 << 4 | b >> 4;
            h[k].n++; h[k].r += r; h[k].g += g; h[k].b += b;
        }
        for (int i = 0; i < 4096; i++) if (h[i].n > h[best].n) best = i;
    }
    if (!h[best].n) { best = 0; return RGB(68, 68, 68); }
    {
        float r = (float)h[best].r / h[best].n, g = (float)h[best].g / h[best].n, b = (float)h[best].b / h[best].n;
        float f = 68 / ((r * 77 + g * 150 + b * 29) / 256);
        h[best].n = 0;                          /* naechster Aufruf faengt leer an */
#define CL(v) ((int)((v) * f > 255 ? 255 : (v) * f))
        return RGB(CL(r), CL(g), CL(b));
    }
}

static int load_file(const char *path, Buf *b)
{
    FILE *f = fopen(path, "rb");
    long n;
    if (!f) return -1;
    fseek(f, 0, SEEK_END); n = ftell(f); rewind(f);
    b->n = 0;
    if (n > 0 && n < (8 << 20) && (b->p = realloc(b->p, (size_t)n + 1))) { b->cap = (size_t)n + 1; b->n = fread(b->p, 1, (size_t)n, f); }
    fclose(f);
    return b->n ? 0 : -1;
}
static void save_file(const char *path, const Buf *b)
{
    char tmp[260];
    FILE *f;
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    if (!(f = fopen(tmp, "wb"))) return;
    if (fwrite(b->p, 1, b->n, f) == b->n && !fclose(f)) plat_rename(tmp, path);
    else remove(tmp);
}

/* Eigene Bilder sind oft riesig, das Lesen dauert auf der Vita dann lange: verkleinert ablegen. */
static void save_bmp(const char *path, const unsigned char *img, int w, int h)
{
    enum { N = 300 };
    unsigned char *s = shrink(img, w, h, N), *d = calloc(1, 54 + N * N * 3);
    if (s && d) {
        const unsigned len = 54 + N * N * 3;
        Buf b = { .p = (char *)d, .n = len };
        memcpy(d, "BM", 2);
        for (int i = 0; i < 4; i++) d[2 + i] = (unsigned char)(len >> i * 8);
        d[10] = 54; d[14] = 40; d[18] = N & 255; d[19] = N >> 8; d[22] = N & 255; d[23] = N >> 8; d[26] = 1; d[28] = 24;
        for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) for (int c = 0; c < 3; c++)
            d[54 + ((N - 1 - y) * N + x) * 3 + 2 - c] = s[(y * N + x) * 3 + c];
        save_file(path, &b);
    }
    free(s); free(d);
}

static void cover_path(char *path, size_t size, const char *id)
{
    char safe[64];
    unsigned hash = 5381;
    int n;
    for (n = 0; id[n]; n++) safe[n] = (id[n] >= '0' && id[n] <= '9') || (id[n] >= 'a' && id[n] <= 'z') || (id[n] >= 'A' && id[n] <= 'Z') || id[n] == '-' ? id[n] : '_';
    safe[n] = 0;
    /* FAT/exFAT unterscheidet Gross und Klein nicht, die Kennungen schon */
    for (n = 0; id[n]; n++) hash = hash * 33 ^ (unsigned char)id[n];
    snprintf(path, size, "%s/%s-%08x.jpg", dir, safe, hash);
}
static int download(CURL *c, const char *id, Buf *b)
{
    char url[1024], x[96], err[96];
    if (!strncmp(id, "lo-", 3)) return local_cover(id, b);
    if (!strncmp(id, "pc-", 3)) { if (pod_image(id, url, sizeof(url)) || net_get(c, url, 60, b, err, sizeof(err))) b->n = 0; return b->n ? 0 : -1; }
    snprintf(x, sizeof(x), "&id=al-%s&size=300", id);
    sub_url(url, sizeof(url), "getCoverArt", x);
    if (net_get(c, url, 30, b, err, sizeof(err)) || b->p[0] == '{') b->n = 0;
    return b->n ? 0 : -1;
}
void cover_fetch(void *c, const char *id)
{
    char path[240];
    Buf b = { 0 };
    FILE *f;
    cover_path(path, sizeof(path), id);
    if ((f = fopen(path, "rb"))) { fclose(f); return; }
    if (!download(c, id, &b)) save_file(path, &b);
    free(b.p);
}

static void *worker(void *arg)
{
    CURL *c = curl_easy_init();
    Buf b = { 0 };
    (void)arg;
    for (;;) {
        char id[48], path[240];
        unsigned char *img = NULL, *small = NULL;
        Color col = 0;
        int size, w, h, n, cached;
        struct C *e = NULL;

        pthread_mutex_lock(&m);
        for (;;) {                              /* zuletzt gezeigte zuerst */
            for (int i = 0; i < MAXC; i++)
                if (ent[i].state == WAIT && (!e || ent[i].used > e->used)) e = &ent[i];
            if (e) break;
            pthread_cond_wait(&wake, &m);
        }
        e->state = WORK;
        memcpy(id, e->id, sizeof(id)); size = e->size;
        pthread_mutex_unlock(&m);

        cover_path(path, sizeof(path), id);
        cached = !load_file(path, &b);
        if (!cached) download(c, id, &b);
        if (b.n) img = stbi_load_from_memory((unsigned char *)b.p, (int)b.n, &w, &h, &n, 3);
        if (img) {
            if (!cached && (!strncmp(id, "lo-", 3) || !strncmp(id, "pc-", 3)) && w > 400 && h > 400) save_bmp(path, img, w, h);
            else if (!cached) save_file(path, &b);
            small = shrink(img, w, h, size);
            if (small && size == COVER_MAIN) col = main_color(small, size);
            stbi_image_free(img);
        } else if (cached) remove(path);

        pthread_mutex_lock(&m);
        e->rgb = small; e->color = col; e->has_color = small && size == COVER_MAIN;
        e->state = small ? READY : FAILED;
        e->when = plat_now();
        pthread_mutex_unlock(&m);
    }
    return NULL;
}

int cover_init(const char *d)
{
    pthread_t t;
    pthread_attr_t a;
    snprintf(dir, sizeof(dir), "%s", d);
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 512 * 1024);
    return pthread_create(&t, &a, worker, NULL);
}

static struct C *find(const char *id, int size)
{
    for (int i = 0; i < MAXC; i++) if (ent[i].state != FREE && ent[i].size == size && !strcmp(ent[i].id, id)) return &ent[i];
    return NULL;
}
int ui_cover(const char *id, int size)
{
    struct C *e;
    int tex = -1;
    if (!id[0]) return -1;
    pthread_mutex_lock(&m);
    e = find(id, size);
    if (!e) {                                   /* leeren Platz nehmen; fehlt einer, raeumt cover_frame auf */
        for (int i = 0; i < MAXC && !e; i++) if (ent[i].state == FREE) e = &ent[i];
        if (e) {
            memset(e, 0, sizeof(*e));
            snprintf(e->id, sizeof(e->id), "%s", id);
            e->size = size; e->state = WAIT; e->tex = -1;
            pthread_cond_signal(&wake);
        }
    } else if (e->state == FAILED && plat_now() - e->when > 60) { e->state = WAIT; pthread_cond_signal(&wake); }
    if (e) { e->used = frame; if (e->state == UP) tex = e->tex; }
    pthread_mutex_unlock(&m);
    return tex;
}
int cover_color(const char *id, Color *c)
{
    struct C *e;
    int r = 0;
    ui_cover(id, COVER_MAIN);
    pthread_mutex_lock(&m);
    e = find(id, COVER_MAIN);
    if (e && e->has_color) { *c = e->color; r = 1; }
    pthread_mutex_unlock(&m);
    return r;
}
void cover_frame(void)
{
    int up = 0, nfree = 0;
    pthread_mutex_lock(&m);
    for (int i = 0; i < MAXC; i++) {
        if (ent[i].state == FREE) nfree++;
        if (ent[i].state == READY && up < 3) {
            ent[i].tex = gfx_image(ent[i].size, ent[i].size, ent[i].rgb);
            free(ent[i].rgb); ent[i].rgb = NULL;
            ent[i].state = ent[i].tex < 0 ? FAILED : UP;
            up++;
        }
    }
    while (nfree < 24) {                        /* am laengsten nicht gezeigte weg */
        struct C *o = NULL;
        for (int i = 0; i < MAXC; i++)
            if (ent[i].state != FREE && ent[i].state != WORK && ent[i].used < frame && (!o || ent[i].used < o->used)) o = &ent[i];
        if (!o) break;
        if (o->state == UP) gfx_free(o->tex);
        free(o->rgb); o->rgb = NULL;
        o->state = FREE; nfree++;
    }
    frame++;
    pthread_mutex_unlock(&m);
}
void cover_retry(void)
{
    pthread_mutex_lock(&m);
    for (int i = 0; i < MAXC; i++) if (ent[i].state == FAILED) ent[i].state = WAIT;
    pthread_cond_signal(&wake);
    pthread_mutex_unlock(&m);
}
