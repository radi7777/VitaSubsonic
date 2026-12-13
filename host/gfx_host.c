/* Zeichnet in den Speicher - nur fuer Vorschau und Test am Mac. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include "../src/gfx.h"
unsigned char fb[SCREEN_H][SCREEN_W][3];
static struct { int w, h, n; unsigned char *p; } tex[512];
static int ntex, cx0, cy0, cx1 = SCREEN_W, cy1 = SCREEN_H;
static FT_Library ft;
static FT_Face face[F_COUNT];

static void px(int x, int y, float r, float g, float b, float a)
{
    if (x < cx0 || y < cy0 || x >= cx1 || y >= cy1 || a <= 0) return;
    fb[y][x][0] += (r - fb[y][x][0]) * a; fb[y][x][1] += (g - fb[y][x][1]) * a; fb[y][x][2] += (b - fb[y][x][2]) * a;
}
int gfx_init(const char *dir)
{
    static const char *n[] = { "Regular", "Bold" };
    char p[256];
    FT_Init_FreeType(&ft);
    for (int i = 0; i < F_COUNT; i++) {
        snprintf(p, sizeof(p), "%s/JetBrainsMono-%s.ttf", dir, n[i]);
        if (FT_New_Face(ft, p, 0, &face[i])) return -1;
    }
    return 0;
}
void gfx_begin(Color c) { gfx_clip(0, 0, 0, 0); gfx_fill(0, 0, SCREEN_W, SCREEN_H, c); }
void gfx_end(void) {}
static int add(int w, int h, int n, const unsigned char *p)
{
    int k = 0;
    while (k < 512 && tex[k].p) k++;
    if (k == 512) return -1;
    if (k >= ntex) ntex = k + 1;
    tex[k].w = w; tex[k].h = h; tex[k].n = n;
    tex[k].p = malloc(w * h * n); memcpy(tex[k].p, p, w * h * n);
    return k;
}
void gfx_free(int id) { if (id >= 0) { free(tex[id].p); tex[id].p = NULL; } }
int gfx_mask(int w, int h, const unsigned char *a) { return add(w, h, 1, a); }
int gfx_image(int w, int h, const unsigned char *p) { return add(w, h, 3, p); }
void gfx_quad(int id, float x, float y, float w, float h, Color c)
{
    if (id < 0) return;
    for (int j = floorf(y); j < y + h; j++) for (int i = floorf(x); i < x + w; i++) {
        float u = (i + .5f - x) * tex[id].w / w - .5f, v = (j + .5f - y) * tex[id].h / h - .5f, s[3] = { 0 };
        int n = tex[id].n, u0 = floorf(u), v0 = floorf(v);
        if (i + .5f < x || j + .5f < y || i + .5f > x + w || j + .5f > y + h) continue;
        for (int k = 0; k < 4; k++) {
            int a = u0 + (k & 1), b = v0 + (k >> 1);
            float f = ((k & 1) ? u - u0 : 1 - u + u0) * ((k >> 1) ? v - v0 : 1 - v + v0);
            a = a < 0 ? 0 : a >= tex[id].w ? tex[id].w - 1 : a; b = b < 0 ? 0 : b >= tex[id].h ? tex[id].h - 1 : b;
            for (int q = 0; q < n; q++) s[q] += f * tex[id].p[(b * tex[id].w + a) * n + q];
        }
        if (n == 1) px(i, j, c & 255, c >> 8 & 255, c >> 16 & 255, s[0] / 255 * (c >> 24) / 255);
        else px(i, j, s[0] * (c & 255) / 255, s[1] * (c >> 8 & 255) / 255, s[2] * (c >> 16 & 255) / 255, (c >> 24) / 255.f);
    }
}
void gfx_grad(float x, float y, float w, float h, Color t, Color b)
{
    if (h <= 0) return;
    for (int j = floorf(y); j < y + h; j++) {
        float f = (j + .5f - y) / h, cov = fminf(j + 1, y + h) - fmaxf(j, y), v[4];
        f = f < 0 ? 0 : f > 1 ? 1 : f;
        for (int k = 0; k < 4; k++) { float p = t >> (8 * k) & 255, q = b >> (8 * k) & 255; v[k] = p + (q - p) * f; }
        for (int i = (int)(x + .5f); i < x + w - .4f; i++) px(i, j, v[0], v[1], v[2], v[3] / 255 * cov);
    }
}
void gfx_fill(float x, float y, float w, float h, Color c) { gfx_grad(x, y, w, h, c, c); }
void gfx_clip(int x, int y, int w, int h)
{
    cx0 = w ? x : 0; cy0 = w ? y : 0; cx1 = w ? x + w : SCREEN_W; cy1 = w ? y + h : SCREEN_H;
}
static int run(int f, int size, int x, int y, Color c, const char *s, int draw)
{
    int x0 = x;
    FT_Set_Pixel_Sizes(face[f], 0, size);
    while (*s) {
        unsigned char b = *s++;
        unsigned cp = b; int n = b >= 0xE0 ? 2 : b >= 0xC0 ? 1 : 0;
        if (n) cp = b & (n == 2 ? 0x0F : 0x1F);
        while (n-- && *s) cp = cp << 6 | (*s++ & 0x3F);
        FT_Load_Char(face[f], cp, FT_LOAD_RENDER);
        FT_GlyphSlot g = face[f]->glyph;
        if (draw) for (unsigned j = 0; j < g->bitmap.rows; j++) for (unsigned i = 0; i < g->bitmap.width; i++)
            px(x + g->bitmap_left + i, y - g->bitmap_top + j, c & 255, c >> 8 & 255, c >> 16 & 255,
               g->bitmap.buffer[j * g->bitmap.pitch + i] / 255.f * (c >> 24) / 255);
        x += g->advance.x >> 6;
    }
    return x - x0;
}
void gfx_text(int f, int size, int x, int y, Color c, const char *s) { run(f, size, x, y, c, s, 1); }
int gfx_text_w(int f, int size, const char *s) { return run(f, size, 0, 0, 0, s, 0); }
