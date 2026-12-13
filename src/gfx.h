/* Zeichenschicht: gfx_vita.c zeichnet mit vita2d, host/gfx_host.c in einen Puffer am Mac. */
#ifndef GFX_H
#define GFX_H
#define SCREEN_W 960
#define SCREEN_H 544
typedef unsigned int Color;
#define RGBA(r, g, b, a) (((Color)(a) << 24) | ((Color)(b) << 16) | ((Color)(g) << 8) | (Color)(r))
#define RGB(r, g, b) RGBA(r, g, b, 255)
#define ALPHA(c, a) (((c) & 0x00FFFFFFu) | ((Color)(a) << 24))
enum { F_REGULAR, F_BOLD, F_COUNT };

int  gfx_init(const char *font_dir);                 /* 0 = ok */
void gfx_begin(Color clear);
void gfx_end(void);
int  gfx_mask(int w, int h, const unsigned char *alpha);      /* Nummer oder -1 */
int  gfx_image(int w, int h, const unsigned char *rgb);       /* Nummer oder -1 */
void gfx_free(int tex);                               /* nicht zwischen begin und end */
void gfx_quad(int tex, float x, float y, float w, float h, Color tint);
void gfx_fill(float x, float y, float w, float h, Color c);
void gfx_grad(float x, float y, float w, float h, Color top, Color bottom);
void gfx_clip(int x, int y, int w, int h);           /* w = 0: ganzer Schirm */
void gfx_text(int font, int size, int x, int baseline, Color c, const char *s);
int  gfx_text_w(int font, int size, const char *s);
#endif
