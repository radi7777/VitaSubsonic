#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ui.h"
#include "vis.h"

#define SB_W   150                              /* Seitenleiste, wie auf dem Amiga */
#define BAR_H  78                               /* Leiste unten */
#define MAIN_H (SCREEN_H - BAR_H)
#define PANEL_W ((SCREEN_W - SB_W) / 2)
#define RX     (SB_W + PANEL_W)                 /* rechte Haelfte mit den Reitern */
#define TABS_H 46
#define ROW    32
#define COLS   5
#define COVER  144
#define CELL_W (COVER + 12)
#define CELL_H (COVER + 66)
#define HEAD_H 38

#define WHITE  RGB(255, 255, 255)
#define TEXT   RGB(204, 204, 204)
#define DIM    RGB(160, 160, 160)
#define HEADC  RGB(127, 168, 255)
#define MARKC  RGB(80, 120, 230)

App app = { .pick_path = "", .volume = 75, .cur = -1, .lyric_cur = -1, .status = "" };

static const struct { const char *s; int view; } side[] = {      /* -1 Ueberschrift, -2 Luecke, -3 Linie */
    { "Navidrome", -1 }, { "Home", V_HOME }, { "Albums", V_ALBUMS }, { "Tracks", V_TRACKS },
    { "Favorites", V_FAVORITES }, { "Search", V_SEARCH }, { "Offline", V_OFFLINE }, { "", -2 },
    { "Radio", -1 }, { "Stations", V_RADIO }, { "", -2 },
    { "Folder", -1 }, { "Albums", V_FALBUMS }, { "Tracks", V_FTRACKS }, { "Change folder", V_FOUND }, { "", -2 },
    { "Podcasts", -1 }, { "Subscriptions", V_SUBS }, { "Add/Remove ...", V_PODADD },
    { "", -2 }, { "", -3 }, { "Settings", V_SETTINGS }
};
#define NSIDE ((int)(sizeof(side) / sizeof(side[0])))

/* ---------------------------------------------------------------- Symbole */

static int m_disc, m_play, m_pause, m_prev, m_next, m_speaker, m_soft, m_down, m_check, m_star, m_radio;

static int mask(int n, float (*in)(float, float))          /* in: Punkt 0..1 -> Deckung */
{
    static unsigned char a[64 * 64];
    for (int y = 0; y < n; y++) for (int x = 0; x < n; x++) {
        float s = 0;
        for (int k = 0; k < 16; k++) s += in((x + (k & 3) / 4.f + .125f) / n, (y + (k >> 2) / 4.f + .125f) / n);
        a[y * n + x] = (unsigned char)(s / 16 * 255);
    }
    return gfx_mask(n, n, a);
}
static float s_disc(float x, float y) { x -= .5f; y -= .5f; return x * x + y * y < .25f; }
static float s_play(float x, float y) { return fabsf(y - .5f) < (1 - x) * .5f; }
static float s_pause(float x, float y) { (void)y; return x < .36f || x > .64f; }
static float s_next(float x, float y) { return x < .68f ? fabsf(y - .5f) < (.68f - x) / .68f * .5f : x > .84f; }
static float s_prev(float x, float y) { return s_next(1 - x, y); }
static float s_speaker(float x, float y)
{
    y = fabsf(y - .5f);
    return x < .4f ? y < .2f : y < .2f + (x - .4f) * .5f && x < 1;
}
static float s_soft(float x, float y)                       /* weicher Rand fuer den Schatten */
{
    float e = fminf(fminf(x, 1 - x), fminf(y, 1 - y)) * 12;
    return e > 1 ? 1 : e * e * (3 - 2 * e);
}

static float s_down(float x, float y)                       /* Pfeil auf einen Strich */
{
    float d = fabsf(x - .5f);
    return (y < .45f && d < .1f) || (y >= .4f && y < .75f && d < (.75f - y) * .95f) || (y > .84f && y < .96f && d < .4f);
}
static float s_check(float x, float y)
{
    float a = fabsf((x - .12f) - (y - .52f)), b = fabsf((x - .4f) + (y - .8f));
    return (a < .13f && x > .08f && x < .42f) || (b < .13f && x >= .36f && x < .92f);
}
static float s_star(float x, float y)
{
    float a = atan2f(x - .5f, .53f - y), r = hypotf(x - .5f, y - .53f), k = 6.2831853f / 5;
    a = fabsf(a - k * roundf(a / k));
    return r * cosf(a) + r * sinf(a) * 1.3764f < .5f * 1.f && r < .52f;
}
static float s_radio(float x, float y)                      /* Mast mit Wellen */
{
    float dx = fabsf(x - .5f), dy = y - .38f, r = hypotf(dx, dy);
    if (r < .075f || (dx < .03f && y > .38f && y < .9f)) return 1;
    return dx > fabsf(dy) * 1.1f && (fabsf(r - .2f) < .03f || fabsf(r - .32f) < .03f || fabsf(r - .44f) < .03f);
}

void ui_init(void)
{
    m_down = mask(32, s_down); m_check = mask(32, s_check); m_star = mask(32, s_star); m_radio = mask(64, s_radio);
    m_disc = mask(64, s_disc); m_play = mask(32, s_play); m_pause = mask(32, s_pause);
    m_prev = mask(32, s_prev); m_next = mask(32, s_next); m_speaker = mask(32, s_speaker);
    m_soft = mask(64, s_soft);
}

/* ---------------------------------------------------------------- Bedienung */

enum { H_NONE, H_SIDE, H_TAB, H_EVENT, H_SEEK, H_VOL };
static struct Hit { int x, y, w, h, kind, ev, arg; } hits[128];
static int nhits;
static float sc_side, sc_list[V_PLAYER + 1], sc_tab[3];     /* Rollstaende */
static int max_side, max_list, max_tab;
static int down_, startx, starty, lastx, lasty, dragging, held;
static float speed, *rolling;
static int seek_to = -1;                        /* Finger liegt auf dem Fortschrittsbalken */
static int keys, in_side, side_at, at[V_PLAYER + 1];    /* Auswahl mit dem Steuerkreuz */
static int follow = 1;                          /* Songtext laeuft mit */

static void hit(int x, int y, int w, int h, int kind, int ev, int arg)
{
    if (nhits < 128) hits[nhits++] = (struct Hit){ x, y, w, h, kind, ev, arg };
}
static float *scroller(int x, int y, int *max)
{
    if (y >= MAIN_H) return NULL;
    if (x < SB_W) { *max = max_side; return &sc_side; }
    if (app.view != V_PLAYER) { *max = max_list; return &sc_list[app.view]; }
    if (x >= RX && app.tab != TAB_VIS) { *max = max_tab; return &sc_tab[app.tab]; }
    return NULL;
}
static void roll(float *s, float d, int max)
{
    *s += d;
    if (*s > max) *s = max;
    if (*s < 0) *s = 0;
}
static int part(const struct Hit *h, int x, int scale)
{
    int v = (x - h->x) * scale / h->w;
    return v < 0 ? 0 : v > scale ? scale : v;
}
static void slide(const struct Hit *h, int x)
{
    if (h->kind == H_VOL) ui_event(E_VOLUME, part(h, x, 100));
    else if (app.now && app.dur) seek_to = part(h, x, app.dur);
}

void ui_pointer(int x, int y, int down)
{
    static struct Hit h;
    int max = 0;
    if (down && !down_) {
        keys = 0;
        startx = lastx = x; starty = lasty = y; dragging = 0; speed = 0; held = 0;
        rolling = scroller(x, y, &max);
        for (int i = nhits - 1; i >= 0; i--)
            if (x >= hits[i].x && x < hits[i].x + hits[i].w && y >= hits[i].y && y < hits[i].y + hits[i].h) {
                h = hits[i]; held = 1; break;
            }
    }
    if (down) {
        if (held && h.kind >= H_SEEK) { slide(&h, x); }
        else if (rolling && (dragging || abs(y - starty) > 10)) {
            scroller(startx, starty, &max);
            dragging = 1;
            if (rolling == &sc_tab[1]) follow = 0;
            speed = lasty - y;
            roll(rolling, speed, max);
        }
        lastx = x; lasty = y;
    } else if (down_) {
        if (!dragging && held) {
            if (h.kind == H_SIDE) ui_event(E_VIEW, h.arg);
            if (h.kind == H_TAB) { app.tab = h.arg; follow = 1; }
            if (h.kind == H_EVENT) ui_event(h.ev, h.arg);
        }
        if (seek_to >= 0) { ui_event(E_SEEK, seek_to); seek_to = -1; }
        held = 0;
    } else if (rolling && fabsf(speed) > .3f) {              /* nachrollen */
        scroller(startx, starty, &max);
        roll(rolling, speed, max);
        speed *= .95f;
    }
    down_ = down;
}

static void keep(float *s, int y, int h, int view)          /* Zeile ins Bild rollen */
{
    if (y < *s) *s = y;
    if (y + h > *s + view) *s = y + h - view;
}
static int side_item(int i, int d)              /* naechster Eintrag, der sich waehlen laesst */
{
    for (int k = i + d; k >= 0 && k < NSIDE; k += d) if (side[k].view >= 0) return k;
    return i;
}
static void side_show(void)
{
    int y = 10;
    for (int i = 0; i < side_at; i++) y += side[i].view == -1 ? 28 : side[i].view < -1 ? 12 : 30;
    keep(&sc_side, side_at <= 1 ? 0 : y - 10, 50, MAIN_H);
}

static int boxed(int v) { return v == V_RADIO || v == V_PODADD || v == V_SEARCH; }       /* Suchfeld oben, Zeile 0 */
void ui_key(int k)
{
    int v = app.view, wall = v == V_HOME || v == V_ALBUMS || v == V_OFFLINE || v == V_FALBUMS || v == V_SUBS, next = v == V_PLAYER && app.tab == TAB_NEXT;
    int n = wall ? app.nalbums : v == V_TRACKS || v == V_FAVORITES || v == V_FTRACKS ? app.ntracks : next ? app.nqueue : v == V_SETTINGS ? S_COUNT : boxed(v) ? app.nradios + 1 : v == V_FOUND ? app.nfound + 1 : v == V_PICK ? app.npick + (app.pick_path[0] ? 2 : 0) : 0;
    int *a = &at[v], step = wall ? COLS : 1;

    if (side_at < 1) side_at = 1;
    if (v == V_PHONE && (k == K_BACK || (k == K_OK && !in_side))) { ui_event(E_VIEW, V_SETTINGS); in_side = 0; return; }
    if (k == K_BACK && v == V_PICK) { ui_event(E_PICKUP, 0); in_side = 0; return; }
    if (k == K_BACK) {
        static int back = V_ALBUMS;
        if (v != V_PLAYER) { back = v; if (app.now) ui_event(E_VIEW, V_PLAYER); }
        else ui_event(E_VIEW, back);
        in_side = 0;
        return;
    }
    if (*a >= n) *a = n ? n - 1 : 0;
    if (!keys) {                                /* erster Druck zeigt nur, wo man ist */
        keys = 1;
        if (next && app.cur >= 0) *a = app.cur;
        for (int i = 0; i < NSIDE; i++) if (side[i].view == v) side_at = i;
        if (k != K_LEFT && k != K_RIGHT && n) goto show;
    }
    if (in_side) {
        if (k == K_UP) side_at = side_item(side_at, -1);
        if (k == K_DOWN) side_at = side_item(side_at, 1);
        if (k == K_OK) ui_event(E_VIEW, side[side_at].view);
        if (k == K_RIGHT || k == K_OK) in_side = 0;
        side_show();
        return;
    }
    if (k == K_LEFT && (v == V_PLAYER ? app.tab == 0 : !wall || *a % COLS == 0 || !n)) { in_side = 1; side_show(); return; }
    if (v == V_PLAYER && (k == K_LEFT || k == K_RIGHT)) {
        app.tab += k == K_LEFT ? -1 : app.tab < 2;
        follow = 1;
        return;
    }
    if (v == V_PLAYER && app.tab == TAB_LYRICS) {
        if (k == K_UP || k == K_DOWN) { follow = 0; roll(&sc_tab[1], k == K_UP ? -66 : 66, max_tab); }
        if (k == K_OK) follow = 1;
        return;
    }
    if (!n) return;
    if (k == K_OK && boxed(v)) { if (*a) ui_event(E_RADIO, *a - 1); else ui_event(E_RSEARCH, 0); return; }
    if (k == K_OK) { ui_event(wall ? E_ALBUM : next ? E_QUEUE : v == V_FOUND ? E_FOUND : v == V_PICK ? E_PICK : v == V_SETTINGS ? E_SETTING : E_TRACK, *a); return; }
    if (k == K_UP && *a >= step) *a -= step;
    if (k == K_DOWN) *a = *a + step < n ? *a + step : wall && *a / COLS == (n - 1) / COLS ? *a : n - 1;
    if (k == K_LEFT) --*a;
    if (k == K_RIGHT && wall && *a + 1 < n) ++*a;
show:
    if (wall) keep(&sc_list[v], *a / COLS * CELL_H, CELL_H, MAIN_H - HEAD_H);
    else if (next) keep(&sc_tab[0], *a * ROW, ROW, MAIN_H - TABS_H);
    else if (boxed(v)) { if (*a) keep(&sc_list[v], (*a - 1) * ROW, ROW, MAIN_H - HEAD_H); }
    else if (v != V_SETTINGS) keep(&sc_list[v], *a * (v == V_FOUND ? 44 : ROW), v == V_FOUND ? 44 : ROW, MAIN_H - HEAD_H);
}

void ui_select(void)
{
    if (app.view == V_RADIO || app.view == V_PODADD) { if (keys && !in_side && at[app.view]) ui_event(E_RSAVE, at[app.view] - 1); }
    else if (app.view == V_PLAYER && app.tab == TAB_NEXT && keys && !in_side && at[V_PLAYER] < app.nqueue && IS_POD(&app.queue[at[V_PLAYER]])) ui_event(E_EPSAVE, at[V_PLAYER]);
    else if (app.view == V_PLAYER && app.cur >= 0 && IS_POD(&app.queue[app.cur])) ui_event(E_EPSAVE, app.cur);
    else ui_event(E_OFFLINE, 0);
}
void ui_pick_top(void) { sc_list[V_FOUND] = 0; at[V_FOUND] = 0; sc_list[V_PICK] = 0; at[V_PICK] = 0; }
void ui_radio_top(void) { sc_list[app.view] = 0; at[app.view] = 0; }
void ui_list_reset(void)
{
    sc_tab[0] = sc_tab[1] = 0; at[V_PLAYER] = 0; follow = 1;
    if (app.cur > 4) sc_tab[0] = (app.cur - 4) * ROW;
}

/* ---------------------------------------------------------------- Zeichnen */

static Color shade(Color c, float f)
{
    float mx = fmaxf(c & 255, fmaxf(c >> 8 & 255, c >> 16 & 255));
    if (mx * f > 255) f = 255 / mx;
    return RGB((int)((c & 255) * f), (int)((c >> 8 & 255) * f), (int)((c >> 16 & 255) * f));
}

static Color light(Color c)                     /* halb nach Weiss */
{
    return RGB(((c & 255) + 255) / 2, ((c >> 8 & 255) + 255) / 2, ((c >> 16 & 255) + 255) / 2);
}

/* align 0 links, 1 mittig, 2 rechts; zu lange Texte enden mit "..." */
static void text(int f, int size, int x, int y, int align, int maxw, Color c, const char *s)
{
    char b[160];
    int w = gfx_text_w(f, size, s);
    if (w > maxw) {
        size_t n = strlen(s) < sizeof(b) - 4 ? strlen(s) : sizeof(b) - 4;
        do {
            while (n > 0 && ((unsigned char)s[n - 1] & 0xC0) == 0x80) n--;
            if (n) n--;
            memcpy(b, s, n);
            strcpy(b + n, "...");
        } while (n && (w = gfx_text_w(f, size, b)) > maxw);
        s = b;
    }
    gfx_text(f, size, x - (align == 1 ? w / 2 : align == 2 ? w : 0), y, c, s);
}
static void cover(const char *id, int x, int y, int s)
{
    if (!id[0]) {                                            /* Radio */
        gfx_fill(x, y, s, s, RGBA(255, 255, 255, 22));
        gfx_quad(m_radio, x + s * .2f, y + s * .2f, s * .6f, s * .6f, RGB(220, 220, 230));
        return;
    }
    int t = ui_cover(id, s);
    if (t >= 0) gfx_quad(t, x, y, s, s, WHITE);
    else gfx_fill(x, y, s, s, RGBA(255, 255, 255, 22));
}
static int marked(int i) { return keys && !in_side && at[app.view] == i; }
static void frame(int x, int y, int w, int h)
{
    gfx_fill(x, y, w, 2, WHITE); gfx_fill(x, y + h - 2, w, 2, WHITE);
    gfx_fill(x, y, 2, h, WHITE); gfx_fill(x + w - 2, y, 2, h, WHITE);
}
static const char *mmss(int s)
{
    static char b[4][16];
    static int i;
    i = (i + 1) & 3;
    if (s >= 3600) snprintf(b[i], 16, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
    else snprintf(b[i], 16, "%d:%02d", s / 60, s % 60);
    return b[i];
}
static void scrollbar(int y, int h, float pos, int max)
{
    int len;
    if (max <= 0) return;
    len = h * h / (h + max); if (len < 30) len = 30;
    gfx_fill(SCREEN_W - 6, y, 6, h, RGBA(0, 0, 0, 90));
    gfx_fill(SCREEN_W - 6, y + (h - len) * pos / max, 6, len, ALPHA(shade(app.color, 1.25f), 255));
}

static void sidebar(void)
{
    int y = 10 - (int)sc_side, total = 10;
    gfx_fill(0, 0, SB_W, MAIN_H, RGB(0, 0, 0));
    gfx_clip(0, 0, SB_W, MAIN_H);
    for (int i = 0; i < NSIDE; i++) {
        int v = side[i].view, h = v == -1 ? 28 : v == -2 ? 12 : v == -3 ? 12 : 30;
        if (v == -1) gfx_text(F_BOLD, 15, 14, y + 19, HEADC, side[i].s);
        else if (v == -3) gfx_fill(14, y + 2, SB_W - 28, 1, HEADC);
        else if (v >= 0) {
            if (keys && in_side && i == side_at) gfx_fill(2, y, SB_W - 4, h, RGBA(255, 255, 255, 50));
            if (v == app.view) gfx_fill(4, y + 5, 3, 20, MARKC);
            gfx_text(F_REGULAR, 15, 14, y + 20, v == app.view ? WHITE : TEXT, side[i].s);
            if (y > -h && y < MAIN_H) hit(0, y, SB_W, h, H_SIDE, 0, v);
        }
        y += h; total += h;
    }
    max_side = total + 6 - MAIN_H; if (max_side < 0) max_side = 0;
    if (max_side) {                          /* Hinweis: es geht noch weiter */
        if (sc_side < max_side - 2) gfx_grad(0, MAIN_H - 26, SB_W, 26, RGBA(0, 0, 0, 0), RGB(0, 0, 0));
        if (sc_side > 2) gfx_grad(0, 0, SB_W, 26, RGB(0, 0, 0), RGBA(0, 0, 0, 0));
    }
    gfx_clip(0, 0, 0, 0);
}

static void bar(void)
{
    const Track *t = app.now;
    int y = MAIN_H, cx = SB_W + PANEL_W - 20, w = 300, secs = t ? app.dur : 0, x = cx - w / 2;
    int pos = seek_to >= 0 ? seek_to : app.pos;

    gfx_fill(0, y, SCREEN_W, BAR_H, RGB(0, 0, 0));
    if (t) {
        cover(t->albumid, 8, y + 12, 54);
        text(F_BOLD, 14, 72, y + 27, 0, 262, WHITE, t->title);
        text(F_REGULAR, 14, 72, y + 45, 0, 262, TEXT, IS_RADIO(t) ? app.radio_title : t->artist);
        text(F_REGULAR, 14, 72, y + 63, 0, 262, TEXT, IS_RADIO(t) ? "Radio" : t->album);
        hit(0, y, 340, BAR_H, H_EVENT, E_VIEW, V_PLAYER);
    }
    gfx_quad(m_prev, cx - 60, y + 18, 15, 15, TEXT);
    gfx_quad(m_disc, cx - 19, y + 6, 38, 38, WHITE);
    if (app.playing && app.buffering) text(F_BOLD, 15, cx, y + 29, 1, 38, RGB(0, 0, 0), "...");
    else if (app.playing) gfx_quad(m_pause, cx - 7, y + 17, 14, 16, RGB(0, 0, 0));
    else gfx_quad(m_play, cx - 6, y + 16, 16, 18, RGB(0, 0, 0));
    gfx_quad(m_next, cx + 45, y + 18, 15, 15, TEXT);
    hit(cx - 82, y, 56, 48, H_EVENT, E_PREV, 0);
    hit(cx - 26, y, 52, 48, H_EVENT, E_PLAY, 0);
    hit(cx + 26, y, 56, 48, H_EVENT, E_NEXT, 0);

    text(F_REGULAR, 13, x - 8, y + 64, 2, 80, TEXT, mmss(pos));
    gfx_fill(x, y + 57, w, 4, RGB(110, 110, 110));
    if (pos > secs) pos = secs;
    if (secs) gfx_fill(x, y + 57, (float)w * pos / secs, 4, WHITE);
    if (seek_to >= 0) gfx_quad(m_disc, x + (float)w * pos / (secs ? secs : 1) - 7, y + 52, 14, 14, WHITE);
    gfx_text(F_REGULAR, 13, x + w + 8, y + 64, TEXT, t && IS_RADIO(t) ? "live" : mmss(secs));
    hit(x, y + 48, w, 30, H_SEEK, 0, 0);

    gfx_quad(m_speaker, 834, y + 31, 14, 16, TEXT);
    gfx_fill(856, y + 37, 88, 4, RGB(110, 110, 110));
    gfx_fill(856, y + 37, 88 * app.volume / 100.f, 4, WHITE);
    gfx_quad(m_disc, 856 + 88 * app.volume / 100.f - 5, y + 34, 10, 10, WHITE);
    hit(856, y + 20, 88, 40, H_VOL, 0, 0);
}

static void row_list(const Track *t, int n, int cur, int x, int top, int w, int h, float *sc, int *max, int wide, int ev)
{
    char b[16];
    *max = n * ROW - h; if (*max < 0) *max = 0;
    roll(sc, 0, *max);
    gfx_clip(x, top, w, h);
    for (int i = (int)*sc / ROW; i < n && top + i * ROW - (int)*sc < top + h; i++) {
        int y = top + i * ROW - (int)*sc, on = i == cur, tw = w - 118;
        if (on) gfx_fill(x, y, w - 8, ROW, ALPHA(shade(app.color, 1.25f), 215));
        if (marked(i)) frame(x, y, w - 8, ROW);
        if (IS_POD(&t[i])) {                    /* Punkt = neu, Linie = so weit gehoert, Haken = fertig */
            char date[16], brief[16];
            int pos, st = ui_episode(&t[i], date, brief, &pos), dw;
            if (st == 1) gfx_quad(m_disc, x + 18, y + 12, 8, 8, RGB(120, 170, 255));
            if (st == 3) gfx_quad(m_check, x + 15, y + 9, 14, 14, RGB(120, 220, 140));
            dw = gfx_text_w(F_REGULAR, 13, brief);
            gfx_text(F_REGULAR, 13, x + 40, y + 21, DIM, brief);
            text(F_REGULAR, 15, x + 50 + dw, y + 21, 0, w - 156 - dw, on ? WHITE : st == 3 ? DIM : TEXT, t[i].title);
            if (t[i].secs) text(F_REGULAR, 13, x + w - 48, y + 21, 2, 70, on ? WHITE : DIM, mmss(t[i].secs));
            if (st == 2 && t[i].secs) {
                gfx_fill(x + 40, y + ROW - 4, w - 62, 2, RGBA(255, 255, 255, 40));
                gfx_fill(x + 40, y + ROW - 4, pos >= t[i].secs ? w - 62 : (int)((long long)(w - 62) * pos / t[i].secs), 2, RGB(120, 170, 255));
            }
            hit(x, y, w - 44, ROW, H_EVENT, ev, i);
            {
                int pc, sv = ui_ep_saved(&t[i], &pc);
                char p[12];
                if (sv == 2) { if (pc < 0) strcpy(p, "..."); else snprintf(p, sizeof(p), "%d%%", pc); text(F_REGULAR, 13, x + w - 26, y + 21, 1, 36, WHITE, p); }
                else gfx_quad(m_down, x + w - 33, y + 9, 14, 14, sv ? RGB(120, 220, 140) : RGBA(255, 255, 255, on ? 160 : 80));
                hit(x + w - 44, y, 44, ROW, H_EVENT, E_EPSAVE, i);
            }
            continue;
        }
        snprintf(b, sizeof(b), "%d", i + 1);
        text(F_REGULAR, 15, x + 36, y + 21, 2, 40, on ? WHITE : TEXT, b);
        if (wide) {
            text(F_REGULAR, 15, x + 48, y + 21, 0, 330, on ? WHITE : TEXT, t[i].title);
            text(F_REGULAR, 15, x + 392, y + 21, 0, 150, DIM, t[i].artist);
            text(F_REGULAR, 15, x + 556, y + 21, 0, 170, DIM, t[i].album);
        } else text(F_REGULAR, 15, x + 48, y + 21, 0, tw, on ? WHITE : TEXT, t[i].title);
        text(F_REGULAR, 15, x + w - 16, y + 21, 2, 70, on ? WHITE : TEXT, IS_RADIO(&t[i]) ? t[i].year : mmss(t[i].secs));
        hit(x, y, w, ROW, H_EVENT, ev, i);
    }
    gfx_clip(0, 0, 0, 0);
    scrollbar(top, h, *sc, *max);
}

static void button(int cx, int y, const char *s, int done, int percent, int ev, int arg)
{
    const int w = gfx_text_w(F_REGULAR, 14, s) + 52;
    gfx_fill(cx - w / 2, y, w, 32, RGBA(255, 255, 255, 26));
    if (percent > 0) gfx_fill(cx - w / 2, y, w * percent / 100, 32, RGBA(255, 255, 255, 40));
    gfx_quad(done ? m_check : m_down, cx - w / 2 + 14, y + 9, 14, 14, done ? RGB(120, 220, 140) : WHITE);
    gfx_text(F_REGULAR, 14, cx - w / 2 + 38, y + 21, WHITE, s);
    hit(cx - w / 2 - 10, y - 6, w + 20, 44, H_EVENT, ev, arg);
}
static void offline_button(int cx, int y)
{
    char b[48];
    int done = 0, total = 0, st;
    if (!app.offline_id || !app.offline_id[0]) return;
    st = ui_saved(app.offline_id, &done, &total);
    if (st == 1) strcpy(b, app.offline_ask ? "Tap again to remove" : "Saved offline");
    else if (st == 2 && total) snprintf(b, sizeof(b), "Saving %d / %d", done, total);
    else strcpy(b, st == 2 ? "Waiting ..." : "Save offline");
    button(cx, y, b, st == 1, st == 2 && total ? done * 100 / total : 0, E_OFFLINE, 0);
}

static void player(void)
{
    static const char *const name[] = { "UP NEXT", "LYRICS", "VISUALIZER" };
    const Track *t = app.cur >= 0 || !app.shown ? app.now : NULL;
    const Album *a = t ? NULL : app.shown;
    int cx = SB_W + PANEL_W / 2, cs = 224, cy = 56, tw = (SCREEN_W - RX) / 3;
    Color side_c = shade(app.color, .52f);

    gfx_grad(SB_W, 0, PANEL_W, MAIN_H, app.color, RGB(0, 0, 0));
    gfx_grad(RX, 0, SCREEN_W - RX, MAIN_H, side_c, RGB(0, 0, 0));
    if (t || a) {
        char b[96];
        const char *l[3] = { t ? t->title : a->title, t ? t->artist : a->artist, t ? t->album : "" };
        int radio = t && IS_RADIO(t);
        if (radio) { l[1] = app.radio_title; l[2] = ""; }
        gfx_quad(m_soft, cx - cs / 2 - 2, cy + 2, cs + 18, cs + 18, RGBA(0, 0, 0, 150));
        cover(t ? t->albumid : a->id, cx - cs / 2, cy, cs);
        text(F_BOLD, 17, cx, cy + cs + 32, 1, PANEL_W - 24, WHITE, l[0]);
        text(F_REGULAR, 15, cx, cy + cs + 54, 1, PANEL_W - 24, TEXT, l[1]);
        text(F_REGULAR, 15, cx, cy + cs + 74, 1, PANEL_W - 24, TEXT, l[2]);
        if (radio) snprintf(b, sizeof(b), "%s%s%s%slive", t->suffix, t->suffix[0] ? "  ·  " : "", t->year, t->year[0] ? "  ·  " : "");
        else if (t && IS_POD(t)) {
            char date[16], brief[16];
            int pos;
            ui_episode(t, date, brief, &pos);
            snprintf(b, sizeof(b), "%s%s%s", date, date[0] ? "  ·  " : "", mmss(app.dur));
        } else if (t) snprintf(b, sizeof(b), "%s%s%s  ·  %s", t->suffix, t->year[0] ? "  ·  " : "", t->year, mmss(app.dur));
        else if (!strncmp(a->id, "pc-", 3)) snprintf(b, sizeof(b), "%d episodes", app.nqueue);
        else snprintf(b, sizeof(b), "%s%s%d tracks", a->year, a->year[0] ? "  ·  " : "", app.nqueue);
        text(F_REGULAR, 15, cx, cy + cs + (t && !radio ? 100 : 80), 1, PANEL_W - 24, TEXT, b);
        if (t && IS_POD(t) && app.cur >= 0) {
            int pc, sv = ui_ep_saved(t, &pc);
            if (sv == 2 && pc >= 0) snprintf(b, sizeof(b), "Saving %d %%", pc);
            button(cx, cy + cs + 120, sv == 1 ? "Saved offline" : sv == 2 ? pc < 0 ? "Waiting ..." : b : "Save offline", sv == 1, sv == 2 ? pc : 0, E_EPSAVE, app.cur);
        } else offline_button(cx, cy + cs + 120);
    }

    if (app.tab == TAB_VIS) vis_draw(RX, TABS_H, SCREEN_W - RX, MAIN_H - TABS_H, app.color);
    if (app.tab == TAB_NEXT)
        row_list(app.queue, app.nqueue, app.cur, RX, TABS_H, SCREEN_W - RX, MAIN_H - TABS_H, &sc_tab[0], &max_tab, 0, E_QUEUE);
    if (app.tab == TAB_NEXT && !app.nqueue)
        text(F_REGULAR, 15, RX + (SCREEN_W - RX) / 2, 220, 1, 300, DIM, app.loading ? "Loading ..." : "Pick an album");
    if (app.tab == TAB_LYRICS) {
        int h = MAIN_H - TABS_H;
        max_tab = app.nlyrics * 22 + 20 - h; if (max_tab < 0) max_tab = 0;
        if (follow && app.lyric_cur >= 0) {
            float want = app.lyric_cur * 22 + 22 - h * .4f;
            roll(&sc_tab[1], (fmaxf(0, fminf(want, max_tab)) - sc_tab[1]) * .12f, max_tab);
        } else roll(&sc_tab[1], 0, max_tab);
        gfx_clip(RX, TABS_H, SCREEN_W - RX, h);
        for (int i = 0; i < app.nlyrics; i++) {
            int y = TABS_H + 22 + i * 22 - (int)sc_tab[1];
            if (y > TABS_H - 4 && y < MAIN_H + 22) text(F_REGULAR, 15, RX + 14, y, 0, SCREEN_W - RX - 34,
                app.lyric_cur < 0 ? TEXT : i == app.lyric_cur ? WHITE : RGBA(204, 204, 204, 130), app.lyrics[i]);
        }
        gfx_clip(0, 0, 0, 0);
        if (!app.nlyrics) text(F_REGULAR, 15, RX + (SCREEN_W - RX) / 2, 220, 1, 300, DIM, !app.now ? "Nothing is playing" : IS_RADIO(app.now) ? "No lyrics for radio" : IS_POD(app.now) ? "No lyrics for podcasts" : app.loading ? "Loading ..." : "No lyrics found");
        scrollbar(TABS_H, h, sc_tab[1], max_tab);
    }
    for (int i = 0; i < 3; i++) {
        int x = RX + i * tw;
        text(F_REGULAR, 15, x + tw / 2, 26, 1, tw, i == app.tab ? WHITE : TEXT, name[i]);
        if (i == app.tab) gfx_fill(x + 8, 36, tw - 16, 2, light(app.color));
        hit(x, 0, tw, TABS_H, H_TAB, 0, i);
    }
}

static void head(const char *title, int n)
{
    char b[96];
    if (!n && (app.view == V_FALBUMS || app.view == V_FTRACKS)) {
        gfx_text(F_REGULAR, 15, SB_W + 14, 25, WHITE, title);
        if (app.loading) snprintf(b, sizeof(b), "Scanning ... %d tracks", app.scanned);
        else strcpy(b, "No MP3, FLAC or M4A files found - tap here to choose another folder");
        text(F_REGULAR, 15, SB_W + PANEL_W, 220, 1, 700, app.loading ? DIM : WHITE, b);
        if (!app.loading) hit(SB_W + 40, 180, SCREEN_W - SB_W - 80, 80, H_EVENT, E_VIEW, V_FOUND);
        return;
    }
    gfx_text(F_REGULAR, 15, SB_W + 14, 25, WHITE, title);
    if (n) { snprintf(b, sizeof(b), "%d", n); text(F_REGULAR, 13, SCREEN_W - 16, 25, 2, 100, DIM, b); }
    else text(F_REGULAR, 15, SB_W + PANEL_W, 220, 1, 500, DIM,
              app.loading ? "Loading ..." : app.view == V_SUBS ? "No podcasts yet - see Add/Remove ..." : app.view == V_OFFLINE ? "No saved albums yet - open an album and tap Save offline" : app.connected == 2 ? "Connecting ..." : app.connected ? "Nothing here" : "Not connected - see Settings");
}
static void radio(void)
{
    const int h = MAIN_H - HEAD_H, x = SB_W, w = SCREEN_W - SB_W, bx = SB_W + 100, bw = 470, filled = app.radio_query && app.radio_query[0];
    const int pod = app.view == V_PODADD, lib = app.view == V_SEARCH, busy = pod ? app.loading : !lib && app.searching;
    float *sc = &sc_list[app.view];
    char b[32];

    gfx_grad(SB_W, 0, w, MAIN_H, shade(app.color, .45f), RGB(0, 0, 0));
    gfx_text(F_REGULAR, 15, SB_W + 14, 25, WHITE, lib ? "Search" : pod ? "Podcasts" : "Radio");
    gfx_fill(bx, 4, bw, 30, RGBA(0, 0, 0, 130));
    text(F_REGULAR, 15, bx + 12, 25, 0, bw - 60, filled ? WHITE : DIM, filled ? app.radio_query : lib ? "Artist, album or title ..." : pod ? "Search podcasts ..." : "Search stations ...");
    if (marked(0)) frame(bx, 4, bw, 30);
    hit(bx, 0, bw - 44, HEAD_H, H_EVENT, E_RSEARCH, 0);
    if (filled) {
        text(F_BOLD, 15, bx + bw - 20, 25, 1, 30, WHITE, "x");
        hit(bx + bw - 44, 0, 60, HEAD_H, H_EVENT, E_RCLEAR, 0);
    } else hit(bx + bw - 44, 0, 44, HEAD_H, H_EVENT, E_RSEARCH, 0);
    if (app.nradios) { snprintf(b, sizeof(b), "%d", app.nradios); text(F_REGULAR, 13, SCREEN_W - 16, 25, 2, 100, DIM, b); }

    max_list = app.nradios * ROW - h; if (max_list < 0) max_list = 0;
    roll(sc, 0, max_list);
    if (!app.nradios || (filled && busy))
        text(F_REGULAR, 15, SB_W + PANEL_W, 220, 1, 700, DIM, app.loading ? filled && !lib ? "Searching ..." : "Loading ..." : lib ? filled ? "Nothing found" : "Search all music on your server" : pod ? filled ? "No podcasts found" : "No podcasts yet - search for one and tap it" : filled ? "No stations found" : "No stations yet - search for one and tap its star");
    gfx_clip(x, HEAD_H, w, h);
    for (int i = (int)*sc / ROW; i < app.nradios && HEAD_H + i * ROW - (int)*sc < MAIN_H; i++) {
        const Track *t = &app.radios[i];
        int y = HEAD_H + i * ROW - (int)*sc, on = app.now && !strcmp(app.now->id, t->id);
        if (on) gfx_fill(x, y, w - 8, ROW, ALPHA(shade(app.color, 1.25f), 215));
        if (marked(i + 1)) frame(x, y, w - 8, ROW);
        if (lib) {                              /* Alben mit Bild, danach die Titel */
            if (t->saved) cover(t->albumid, x + 12, y + 2, 28);
            text(t->saved ? F_BOLD : F_REGULAR, 15, x + 48, y + 21, 0, 330, on || t->saved ? WHITE : TEXT, t->title);
            text(F_REGULAR, 15, x + 392, y + 21, 0, t->saved ? 240 : 150, DIM, t->artist);
            if (!t->saved) text(F_REGULAR, 15, x + 556, y + 21, 0, 170, DIM, t->album);
            text(F_REGULAR, 15, x + w - 16, y + 21, 2, 120, t->saved ? DIM : TEXT, t->saved ? t->year[0] ? t->year : "Album" : mmss(t->secs));
            if (y + ROW > HEAD_H + 8) hit(x, y, w, ROW, H_EVENT, E_RADIO, i);
            continue;
        }
        gfx_quad(m_star, x + 14, y + 7, 18, 18, t->saved ? RGB(250, 200, 70) : RGBA(255, 255, 255, 60));
        if (pod) {
            text(F_REGULAR, 15, x + 48, y + 21, 0, 440, WHITE, t->title);
            text(F_REGULAR, 15, x + 510, y + 21, 0, 280, DIM, t->artist);
        } else {
        text(F_REGULAR, 15, x + 48, y + 21, 0, 360, on ? WHITE : TEXT, t->title);
        text(F_REGULAR, 15, x + 424, y + 21, 0, 30, DIM, t->artist);
        text(F_REGULAR, 15, x + 462, y + 21, 0, 190, DIM, t->album);
        text(F_REGULAR, 15, x + 704, y + 21, 2, 50, DIM, t->suffix);
        text(F_REGULAR, 15, x + w - 16, y + 21, 2, 60, DIM, t->year);
        }
        if (y + ROW > HEAD_H + 8) {
            hit(x + 44, y, w - 44, ROW, H_EVENT, E_RADIO, i);
            hit(x, y, 44, ROW, H_EVENT, E_RSAVE, i);
        }
    }
    gfx_clip(0, 0, 0, 0);
    scrollbar(HEAD_H, h, *sc, max_list);
}
static void folder_icon(int x, int y, Color c) { gfx_fill(x, y, 8, 3, c); gfx_fill(x, y + 3, 18, 12, c); }
static void found(void)                         /* Wo ist die Musik? Antippen genuegt. */
{
    enum { H = 44 };
    const int h = MAIN_H - HEAD_H, x = SB_W, w = SCREEN_W - SB_W, n = app.nfound + 1;
    float *sc = &sc_list[V_FOUND];
    char b[200];
    gfx_grad(SB_W, 0, w, MAIN_H, shade(app.color, .45f), RGB(0, 0, 0));
    gfx_text(F_REGULAR, 15, SB_W + 14, 25, WHITE, app.nfound ? "Where is your music? Tap a folder" : app.finding ? "Looking for music ..." : "No music found on the memory card");
    if (app.finding && app.nfound) text(F_REGULAR, 13, SCREEN_W - 16, 25, 2, 200, DIM, "Searching ...");
    max_list = n * H - h; if (max_list < 0) max_list = 0;
    roll(sc, 0, max_list);
    gfx_clip(x, HEAD_H, w, h);
    for (int i = (int)*sc / H; i < n && HEAD_H + i * H - (int)*sc < MAIN_H; i++) {
        int y = HEAD_H + i * H - (int)*sc;
        if (i == app.nfound) text(F_REGULAR, 15, x + 48, y + 28, 0, 500, DIM, "Not listed? Browse all folders ...");
        else {
            const Found *f = &app.found[i];
            const char *s = f->path, *p = strrchr(s, '/');
            int in = f->sub ? 30 : 0, on = app.folder && !strcmp(app.folder, s);
            if (f->sub && p) s = p + 1;
            if (on) gfx_fill(x, y, w - 8, H, ALPHA(shade(app.color, 1.25f), 215));
            if (on) gfx_quad(m_check, x + 14 + in, y + 14, 16, 16, WHITE); else folder_icon(x + 14 + in, y + 14, RGBA(255, 255, 255, f->sub ? 90 : 150));
            text(f->sub ? F_REGULAR : F_BOLD, 15, x + 48 + in, y + 28, 0, w - 220 - in, on || !f->sub ? WHITE : TEXT, s);
            snprintf(b, sizeof(b), "%d track%s", f->files, f->files == 1 ? "" : "s");
            text(F_REGULAR, 15, x + w - 16, y + 28, 2, 140, on ? WHITE : DIM, b);
        }
        if (marked(i)) frame(x, y, w - 8, H);
        if (y + H > HEAD_H + 8) hit(x, y, w, H, H_EVENT, E_FOUND, i);
    }
    gfx_clip(0, 0, 0, 0);
    scrollbar(HEAD_H, h, *sc, max_list);
}
static void picker(void)
{
    const int h = MAIN_H - HEAD_H, x = SB_W, w = SCREEN_W - SB_W, two = app.pick_path[0] ? 2 : 0, n = app.npick + two;
    float *sc = &sc_list[V_PICK];
    char b[64];
    gfx_grad(SB_W, 0, w, MAIN_H, shade(app.color, .45f), RGB(0, 0, 0));
    text(F_REGULAR, 15, SB_W + 14, 25, 0, w - 40, WHITE, two ? app.pick_path : "Choose your music folder");
    max_list = n * ROW - h; if (max_list < 0) max_list = 0;
    roll(sc, 0, max_list);
    gfx_clip(x, HEAD_H, w, h);
    for (int i = (int)*sc / ROW; i < n && HEAD_H + i * ROW - (int)*sc < MAIN_H; i++) {
        int y = HEAD_H + i * ROW - (int)*sc;
        if (two && i == 0) {
            gfx_fill(x, y, w - 8, ROW, ALPHA(shade(app.color, 1.25f), 215));
            gfx_quad(m_check, x + 14, y + 8, 16, 16, WHITE);
            const char *p = strrchr(app.pick_path, '/');
            char u[200];
            snprintf(u, sizeof(u), "Take \"%.150s\"", p && p[1] ? p + 1 : app.pick_path);
            text(F_BOLD, 15, x + 48, y + 21, 0, 440, WHITE, u);
            if (app.pick_files) snprintf(b, sizeof(b), "%d music file%s here", app.pick_files, app.pick_files == 1 ? "" : "s");
            else strcpy(b, "with everything inside");
            text(F_REGULAR, 15, x + w - 16, y + 21, 2, 300, WHITE, b);
        } else if (two && i == 1) text(F_REGULAR, 15, x + 48, y + 21, 0, 400, TEXT, "..  (one level up)");
        else {
            folder_icon(x + 14, y + 8, RGBA(255, 255, 255, 120));
            text(F_REGULAR, 15, x + 48, y + 21, 0, w - 80, TEXT, app.pick[i - two]);
        }
        if (marked(i)) frame(x, y, w - 8, ROW);
        if (y + ROW > HEAD_H + 8) hit(x, y, w, ROW, H_EVENT, E_PICK, i);
    }
    gfx_clip(0, 0, 0, 0);
    scrollbar(HEAD_H, h, *sc, max_list);
}
static void settings(void)
{
    static const char *const name[] = { "Server", "User", "Password" };
    int x = SB_W + 14, w = 620;
    gfx_grad(SB_W, 0, SCREEN_W - SB_W, MAIN_H, shade(app.color, .45f), RGB(0, 0, 0));
    gfx_text(F_REGULAR, 15, x, 25, WHITE, "Settings");
    for (int i = 0; i < 3; i++) {
        int y = 56 + i * 62;
        char stars[17];
        const char *v = app.setting[i] ? app.setting[i] : "";
        if (i == S_PASS) { size_t n = strlen(v); if (n > 16) n = 16; memset(stars, '*', n); stars[n] = 0; v = stars; }
        gfx_text(F_REGULAR, 14, x, y + 30, TEXT, name[i]);
        gfx_fill(x + 110, y, w - 110, 46, RGBA(0, 0, 0, 120));
        text(F_REGULAR, 15, x + 124, y + 29, 0, w - 140, v[0] ? WHITE : DIM, v[0] ? v : i == S_URL ? "https://music.example.com" : "-");
        if (marked(i)) frame(x + 110, y, w - 110, 46);
        hit(x, y, w, 50, H_EVENT, E_SETTING, i);
    }
    gfx_fill(x + 110, 246, 180, 46, light(shade(app.color, 1.2f)));
    text(F_BOLD, 15, x + 200, 275, 1, 170, RGB(0, 0, 0), app.connected == 2 ? "Connecting ..." : "Connect");
    if (marked(S_CONNECT)) frame(x + 110, 246, 180, 46);
    hit(x + 110, 240, 180, 58, H_EVENT, E_SETTING, S_CONNECT);
    {
        const char *v = app.setting[S_FOLDER] ? app.setting[S_FOLDER] : "";
        gfx_text(F_REGULAR, 14, x, 349, TEXT, "Music folder");
        gfx_fill(x + 110, 320, w - 110, 46, RGBA(0, 0, 0, 120));
        text(F_REGULAR, 15, x + 124, 349, 0, w - 140, v[0] ? WHITE : DIM, v[0] ? v : "Choose folder ...");
        if (marked(S_FOLDER)) frame(x + 110, 320, w - 110, 46);
        hit(x, 316, w, 54, H_EVENT, E_SETTING, S_FOLDER);
    }
    {
        const char *v = app.setting[S_QUALITY] ? app.setting[S_QUALITY] : "";
        gfx_text(F_REGULAR, 14, x, 409, TEXT, "Offline as");
        gfx_fill(x + 110, 380, w - 110, 46, RGBA(0, 0, 0, 120));
        text(F_REGULAR, 15, x + 124, 409, 0, 300, WHITE, v);
        text(F_REGULAR, 13, x + w - 14, 409, 2, 200, DIM, "tap to change");
        if (marked(S_QUALITY)) frame(x + 110, 380, w - 110, 46);
        hit(x, 376, w, 54, H_EVENT, E_SETTING, S_QUALITY);
    }
    gfx_fill(x + w - 200, 246, 200, 46, RGBA(255, 255, 255, 40));
    text(F_REGULAR, 15, x + w - 100, 275, 1, 190, WHITE, "Type on your phone");
    if (marked(S_PHONE)) frame(x + w - 200, 246, 200, 46);
    hit(x + w - 200, 240, 200, 58, H_EVENT, E_SETTING, S_PHONE);
    if (app.connected == 1) gfx_text(F_REGULAR, 15, x + 306, 275, RGB(120, 220, 140), "Connected");
}

static void phone(void)
{
    const int x = SB_W + PANEL_W;
    gfx_grad(SB_W, 0, SCREEN_W - SB_W, MAIN_H, shade(app.color, .45f), RGB(0, 0, 0));
    gfx_text(F_REGULAR, 15, SB_W + 14, 25, WHITE, "Type on your phone");
    text(F_REGULAR, 15, x, 110, 1, 760, TEXT, "Open this address in the browser of your phone or computer (same Wi-Fi):");
    gfx_fill(x - 260, 130, 520, 56, RGBA(0, 0, 0, 130));
    text(F_BOLD, 24, x, 167, 1, 500, WHITE, app.phone_url ? app.phone_url : "");
    text(F_REGULAR, 15, x, 240, 1, 760, TEXT, "and enter this code there:");
    gfx_fill(x - 110, 260, 220, 56, RGBA(0, 0, 0, 130));
    text(F_BOLD, 24, x, 297, 1, 200, WHITE, app.phone_code ? app.phone_code : "");
    text(F_REGULAR, 14, x, 370, 1, 760, DIM, "The Vita connects by itself once you have sent it.");
    gfx_fill(x - 60, 392, 120, 40, RGBA(255, 255, 255, 40));
    text(F_REGULAR, 15, x, 418, 1, 100, WHITE, "Cancel");
    frame(x - 60, 392, 120, 40);
    hit(x - 70, 386, 140, 52, H_EVENT, E_VIEW, V_SETTINGS);
}

static void grid(const char *title)
{
    float *sc = &sc_list[app.view];
    int rows = (app.nalbums + COLS - 1) / COLS, h = MAIN_H - HEAD_H;
    max_list = rows * CELL_H + 4 - h; if (max_list < 0) max_list = 0;
    roll(sc, 0, max_list);
    gfx_grad(SB_W, 0, SCREEN_W - SB_W, MAIN_H, shade(app.color, .45f), RGB(0, 0, 0));
    gfx_clip(SB_W, HEAD_H, SCREEN_W - SB_W, h);
    for (int i = (int)*sc / CELL_H * COLS; i < app.nalbums; i++) {
        const Album *a = &app.albums[i];
        int x = SB_W + 14 + i % COLS * CELL_W, y = HEAD_H + i / COLS * CELL_H - (int)*sc;
        if (y > MAIN_H) break;
        cover(a->id, x, y, COVER);
        {
            int st = ui_saved(a->id, NULL, NULL);
            if (st) {
                gfx_quad(m_disc, x + COVER - 28, y + 4, 24, 24, RGBA(0, 0, 0, 190));
                gfx_quad(st == 1 ? m_check : m_down, x + COVER - 22, y + 10, 12, 12, st == 1 ? RGB(120, 220, 140) : WHITE);
            }
        }
        if (marked(i)) frame(x - 4, y - 4, COVER + 8, COVER + 8);
        text(F_REGULAR, 14, x, y + COVER + 17, 0, COVER, WHITE, a->title);
        text(F_REGULAR, 14, x, y + COVER + 34, 0, COVER, DIM, a->artist);
        text(F_REGULAR, 14, x, y + COVER + 51, 0, COVER, DIM, a->year);
        hit(x, y, CELL_W, CELL_H, H_EVENT, E_ALBUM, i);
    }
    gfx_clip(0, 0, 0, 0);
    head(title, app.nalbums);
    scrollbar(HEAD_H, h, *sc, max_list);
}

static void tracks(const char *title)
{
    gfx_grad(SB_W, 0, SCREEN_W - SB_W, MAIN_H, shade(app.color, .45f), RGB(0, 0, 0));
    int cur = -1;
    if (app.now) for (int i = (int)sc_list[app.view] / ROW, k = 0; k < 16 && i < app.ntracks; i++, k++)
        if (!strcmp(app.tracks[i].id, app.now->id)) cur = i;
    head(title, app.ntracks);
    row_list(app.tracks, app.ntracks, cur, SB_W, HEAD_H, SCREEN_W - SB_W, MAIN_H - HEAD_H,
             &sc_list[app.view], &max_list, 1, E_TRACK);
}

void ui_draw(void)
{
    gfx_begin(RGB(0, 0, 0));
    nhits = 0;
    switch (app.view) {
    case V_PLAYER: player(); break;
    case V_TRACKS: tracks("Tracks"); break;
    case V_FAVORITES: tracks("Favorites"); break;
    case V_HOME: grid("Home"); break;
    case V_SETTINGS: settings(); break;
    case V_PICK: picker(); break;
    case V_FOUND: found(); break;
    case V_RADIO: radio(); break;
    case V_OFFLINE: grid("Offline"); break;
    case V_SUBS: grid("Podcasts"); break;
    case V_PODADD: case V_SEARCH: radio(); break;
    case V_PHONE: phone(); break;
    case V_FALBUMS: grid("Folder"); break;
    case V_FTRACKS: tracks("Folder"); break;
    default: grid("Albums");
    }
    sidebar();
    if (app.status && app.status[0]) {
        int w = gfx_text_w(F_REGULAR, 14, app.status) + 28;
        if (w > 700) w = 700;
        gfx_fill(SCREEN_W - 16 - w, MAIN_H - 40, w, 30, RGBA(20, 20, 20, 235));
        text(F_REGULAR, 14, SCREEN_W - 2 - w, MAIN_H - 20, 0, w - 28, WHITE, app.status);
    }
    bar();
    gfx_end();
}
