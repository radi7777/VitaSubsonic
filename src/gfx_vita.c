#include <math.h>
#include <stdio.h>
#include <string.h>
#include <vita2d.h>
#include "gfx.h"
#define MAX_TEX 256
#define MAX_SIZE 24
static vita2d_texture *tex[MAX_TEX];
static char font_path[F_COUNT][128];
/* vita2d merkt sich Zeichen nur in der zuerst benutzten Groesse: ein Font je Schnitt und Groesse */
static vita2d_font *fonts[F_COUNT][MAX_SIZE];

/* Der Visualizer besteht aus hunderten 1 Punkt breiten Streifen; sie gehen gesammelt hinaus. */
#define MAX_V 20000
static vita2d_color_vertex *batch;
static int nv;

static void flush(void)
{
    if (nv) vita2d_draw_array(SCE_GXM_PRIMITIVE_TRIANGLES, batch, nv);
    nv = 0; batch = NULL;
}
static vita2d_font *font_for(int f, int size)
{
    if (size >= MAX_SIZE) size = MAX_SIZE - 1;
    if (!fonts[f][size]) fonts[f][size] = vita2d_load_font_file(font_path[f]);
    return fonts[f][size];
}
int gfx_init(const char *dir)
{
    static const char *const n[F_COUNT] = { "Regular", "Bold" };
    vita2d_init_advanced(2 * 1024 * 1024);
    vita2d_set_vblank_wait(1);
    for (int i = 0; i < F_COUNT; i++) {
        snprintf(font_path[i], sizeof(font_path[i]), "%s/JetBrainsMono-%s.ttf", dir, n[i]);
        if (!font_for(i, 15)) return -1;
    }
    return 0;
}
void gfx_begin(Color c)
{
    vita2d_start_drawing();
    vita2d_set_clear_color(c);
    vita2d_clear_screen();
}
void gfx_end(void)
{
    flush();
    vita2d_end_drawing();
    vita2d_common_dialog_update();
    vita2d_swap_buffers();
}
static int slot(vita2d_texture *t)
{
    if (!t) return -1;
    vita2d_texture_set_filters(t, SCE_GXM_TEXTURE_FILTER_LINEAR, SCE_GXM_TEXTURE_FILTER_LINEAR);
    for (int i = 0; i < MAX_TEX; i++) if (!tex[i]) { tex[i] = t; return i; }
    vita2d_free_texture(t);
    return -1;
}
int gfx_mask(int w, int h, const unsigned char *a)
{
    vita2d_texture *t = vita2d_create_empty_texture_format(w, h, SCE_GXM_TEXTURE_FORMAT_U8_R111);
    if (t) for (int y = 0; y < h; y++)
        memcpy((char *)vita2d_texture_get_datap(t) + y * vita2d_texture_get_stride(t), a + y * w, w);
    return slot(t);
}
int gfx_image(int w, int h, const unsigned char *p)
{
    vita2d_texture *t = vita2d_create_empty_texture(w, h);
    if (t) for (int y = 0; y < h; y++) {
        Color *d = (Color *)((char *)vita2d_texture_get_datap(t) + y * vita2d_texture_get_stride(t));
        for (int x = 0; x < w; x++, p += 3) d[x] = RGB(p[0], p[1], p[2]);
    }
    return slot(t);
}
void gfx_free(int id)
{
    if (id < 0 || !tex[id]) return;
    vita2d_wait_rendering_done();                /* das letzte Bild benutzt sie vielleicht noch */
    vita2d_free_texture(tex[id]);
    tex[id] = NULL;
}
void gfx_quad(int id, float x, float y, float w, float h, Color c)
{
    if (id < 0 || !tex[id]) return;
    flush();
    vita2d_draw_texture_tint_scale(tex[id], x, y, w / vita2d_texture_get_width(tex[id]), h / vita2d_texture_get_height(tex[id]), c);
}
void gfx_fill(float x, float y, float w, float h, Color c)
{
    flush();
    if (w > 0 && h > 0) vita2d_draw_rectangle(x, y, w, h, c);
}

static Color mix(Color a, Color b, float f)
{
    Color r = 0;
    for (int i = 0; i < 32; i += 8) {
        float p = a >> i & 255, q = b >> i & 255;
        r |= (Color)(p + (q - p) * f + .5f) << i;
    }
    return r;
}
static Color fade(Color c, float f) { return ALPHA(c, (int)((c >> 24) * f)); }
static void quad(float x, float y0, float y1, float w, Color t, Color b)
{
    vita2d_color_vertex v[4] = { { x, y0, .5f, t }, { x + w, y0, .5f, t }, { x, y1, .5f, b }, { x + w, y1, .5f, b } };
    if (!batch) batch = vita2d_pool_memalign(MAX_V * sizeof(*batch), sizeof(*batch));
    if (!batch || nv + 6 > MAX_V || y1 <= y0) return;
    batch[nv++] = v[0]; batch[nv++] = v[1]; batch[nv++] = v[2];
    batch[nv++] = v[1]; batch[nv++] = v[3]; batch[nv++] = v[2];
}
void gfx_grad(float x, float y, float w, float h, Color t, Color b)
{
    if (h <= 0) return;
    if (w > 2) {                                 /* Flaeche */
        vita2d_color_vertex *v;
        flush();
        v = vita2d_pool_memalign(4 * sizeof(*v), sizeof(*v));
        if (!v) return;
        v[0] = (vita2d_color_vertex){ x, y, .5f, t };     v[1] = (vita2d_color_vertex){ x + w, y, .5f, t };
        v[2] = (vita2d_color_vertex){ x, y + h, .5f, b }; v[3] = (vita2d_color_vertex){ x + w, y + h, .5f, b };
        vita2d_draw_array(SCE_GXM_PRIMITIVE_TRIANGLE_STRIP, v, 4);
        return;
    }
    {                                            /* Streifen mit weichen Enden */
        float a = ceilf(y), e = floorf(y + h);
        if (e < a) { quad(x, e, a, w, fade(t, h), fade(t, h)); return; }
        if (a > y) quad(x, a - 1, a, w, fade(t, a - y), fade(t, a - y));
        quad(x, a, e, w, mix(t, b, (a - y) / h), mix(t, b, (e - y) / h));
        if (e < y + h) quad(x, e, e + 1, w, fade(b, y + h - e), fade(b, y + h - e));
    }
}
void gfx_clip(int x, int y, int w, int h)
{
    flush();
    if (!w) { vita2d_disable_clipping(); return; }
    vita2d_enable_clipping();
    vita2d_set_clip_rectangle(x, y, x + w, y + h);
}
void gfx_text(int f, int size, int x, int y, Color c, const char *s)
{
    vita2d_font *fn = font_for(f, size);
    flush();
    if (fn) vita2d_font_draw_text(fn, x, y, c, size, s);
}
int gfx_text_w(int f, int size, const char *s)
{
    vita2d_font *fn = font_for(f, size);
    return fn ? vita2d_font_text_width(fn, size, s) : 0;
}
