/* Vorschau: erfundene Alben, kuenstliche Musik. Schreibt Bilder nach argv[1]. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/ui.h"
#include "../src/vis.h"
extern unsigned char fb[SCREEN_H][SCREEN_W][3];
static Album al[40];
static Track q[22], tr[200];
void ui_event(int e, int a)
{
    if (e == E_VIEW) app.view = a;
    if (e == E_ALBUM) app.view = V_PLAYER;
    if (e == E_PLAY) app.playing ^= 1;
    if (e == E_QUEUE) { app.cur = a; app.now = &q[a]; app.dur = q[a].secs; }
    if (e == E_SEEK) app.pos = a;
    if (e == E_VOLUME) app.volume = a;
}
static void shot(const char *dir, const char *n)
{
    char p[256]; snprintf(p, 256, "%s/%s.ppm", dir, n);
    ui_draw();
    FILE *f = fopen(p, "wb"); fprintf(f, "P6\n%d %d\n255\n", SCREEN_W, SCREEN_H); fwrite(fb, 1, sizeof(fb), f); fclose(f);
}
static int art(int k);
int ui_episode(const Track *t, char d[16], char b[16], int *p) { (void)t; d[0] = b[0] = 0; *p = 0; return 0; }
int ui_ep_saved(const Track *t, int *p) { (void)t; *p = -1; return 0; }
int ui_saved(const char *id, int *d, int *t) { int k = atoi(id); if (d) *d = 3; if (t) *t = 12; return k == 1 ? 1 : k == 3 ? 2 : 0; }
int ui_cover(const char *id, int size) { static int t[40]; int k = atoi(id) % 40; (void)size; if (!t[k]) t[k] = art(k); return t[k]; }
static int art(int k)
{
    static unsigned char p[150 * 150 * 3];
    float h = k * 2.4f;
    for (int y = 0; y < 150; y++) for (int x = 0; x < 150; x++) {
        float u = (x - 75) / 75.f, v = (y - 75) / 75.f, r = sqrtf(u * u + v * v), s;
        s = k % 4 == 0 ? sinf(r * 12 - h) : k % 4 == 1 ? sinf(u * 5 + sinf(v * 4 + h)) : k % 4 == 2 ? (fabsf(u) + fabsf(v) < .8f ? 1 : -.6f) : sinf((u + v) * 9 + h);
        for (int c = 0; c < 3; c++) p[(y * 150 + x) * 3 + c] = fminf(255, fmaxf(0, 128 + 60 * sinf(h + c * 2.1f) + 55 * s * cosf(h * .7f + c) - 30 * r));
    }
    return gfx_image(150, 150, p);
}
static void tap(int x, int y) { ui_pointer(x, y, 1); ui_pointer(x, y, 0); ui_draw(); }
static int bad;
static void check(const char *n, int ok) { printf("%s %s\n", ok ? "ok  " : "FEHL", n); bad += !ok; }
int main(int c, char **v)
{
    static const char *a1[] = { "Night", "Silver", "Paper", "Neon", "Northern", "Slow", "Golden", "Hidden" },
                      *a2[] = { "Signals", "Harbour", "Machines", "Gardens", "Letters", "Motion", "Skyline" },
                      *ar[] = { "Lina Berg", "The Copper Lanes", "Maro", "Station Eleven", "Various Artists" };
    static char *lyr[] = { "Lights go down across the bay", "Every window fades to grey", "I can hear the engines hum",
        "Waiting for the night to come", "", "Carry me on silver wires", "Over roofs and over fires", "Till the morning finds us here",
        "With the static in my ear", "", "One more song before we go", "Turn it up, the lights are low" };
    static short pcm[VIS_HIST];
    (void)c;
    if (gfx_init("fonts")) return 1;
    ui_init();
    for (int i = 0; i < 40; i++) {
        snprintf(al[i].title, 96, "%s %s", a1[i % 8], a2[i * 3 % 7]); strcpy(al[i].artist, ar[i % 5]);
        snprintf(al[i].year, 8, "%d", 1984 + i); snprintf(al[i].id, 48, "%d", i);
    }
    for (int i = 0; i < 22; i++) {
        snprintf(q[i].title, 128, i == 11 ? "%s %s (extended version) (instrumental)" : "%s %s", a1[(i + 3) % 8], a2[i % 7]);
        strcpy(q[i].artist, "Lina Berg"); strcpy(q[i].album, "Night Signals (Deluxe Edition)"); strcpy(q[i].suffix, "mp3");
        strcpy(q[i].year, "2018"); q[i].secs = 200 + i * 37 % 120; strcpy(q[i].albumid, "0"); snprintf(q[i].id, 48, "%d", i);
    }
    for (int i = 0; i < 200; i++) { tr[i] = q[i % 22]; strcpy(tr[i].artist, ar[i % 5]); strcpy(tr[i].album, al[i % 40].title); }
    app.albums = al; app.nalbums = 40; app.queue = q; app.nqueue = 22; app.tracks = tr; app.ntracks = 200;
    app.lyrics = lyr; app.nlyrics = 12; app.color = RGB(92, 42, 146); app.playing = 1; app.pos = 50; app.now = q; app.cur = 0; app.dur = q[0].secs; app.connected = 1;

    for (int f = 0; f < 60; f++) {
        for (int i = 0; i < VIS_HIST; i++) {
            double t = (f * 735 + i) / 44100., s = 0, b = fmod(t, .5);
            static const double n[] = { 55, 82.4, 110, 220, 277.2, 329.6, 440, 554.4, 880, 1318, 1760, 2637, 3520, 5274 };
            for (int k = 0; k < 14; k++) s += sin(6.2832 * n[k] * t) * 2600 / (1 + k * .35) * (k < 2 ? exp(-b * 5) : 1);
            s += (rand() % 2000 - 1000) * exp(-fmod(t, .25) * 18) + rand() % 60 - 30;
            pcm[i] = s;
        }
        vis_feed(pcm);
    }
    app.view = V_PLAYER; app.tab = TAB_VIS; shot(v[1], "visualizer");
    tap(620, 20); check("Reiter UP NEXT", app.tab == TAB_NEXT); shot(v[1], "upnext");
    tap(700, 46 + 32 * 2 + 10); check("Titel gewaehlt", app.cur == 2); app.cur = 0;
    ui_pointer(700, 400, 1); for (int i = 0; i < 20; i++) ui_pointer(700, 400 - i * 12, 1);
    ui_pointer(700, 160, 0); ui_draw(); tap(700, 60); check("gerollt", app.cur > 3); app.cur = 0;
    tap(760, 20); check("Reiter LYRICS", app.tab == TAB_LYRICS); shot(v[1], "lyrics");
    tap(60, 90); check("Albums", app.view == V_ALBUMS); shot(v[1], "albums");
    tap(60, 120); check("Tracks", app.view == V_TRACKS); shot(v[1], "tracks");
    tap(535, 466 + 25); check("Pause", !app.playing);
    tap(535, 466 + 60); check("Spulen", app.pos > 90 && app.pos < 160); 
    ui_pointer(900, 500, 1); ui_pointer(944, 500, 1); ui_pointer(944, 500, 0); check("Lautstaerke", app.volume == 100);
    tap(100, 500); check("Leiste oeffnet Player", app.view == V_PLAYER);
    app.view = V_ALBUMS; ui_draw();
    ui_key(K_DOWN); ui_key(K_DOWN); ui_key(K_RIGHT); ui_draw(); shot(v[1], "keys");
    ui_key(K_OK); check("Kreuz oeffnet Album", app.view == V_PLAYER);
    app.tab = TAB_NEXT; app.cur = 0; ui_key(K_DOWN); ui_key(K_OK); check("Kreuz waehlt Titel", app.cur == 1);
    ui_key(K_RIGHT); check("Kreuz wechselt Reiter", app.tab == TAB_LYRICS);
    ui_key(K_LEFT); ui_key(K_LEFT); for (int i = 0; i < 40; i++) ui_key(K_DOWN);
    ui_draw(); ui_key(K_OK); check("Kreuz in der Seitenleiste", app.view == V_SETTINGS);
    app.setting[0] = "https://music.example.com"; app.setting[1] = "lina"; app.setting[2] = "geheim"; app.status = "Connected"; shot(v[1], "settings");
    {
        static Track r[9];
        static const char *n[] = { "FM4 | ORF", "Radio Paradise", "SomaFM Groove Salad", "Deutschlandfunk Nova", "Ein Sender mit einem ziemlich langen Namen fuer die Zeile", "BBC 6", "KEXP", "NTS 1", "Radio Eins" };
        for (int i = 0; i < 9; i++) { strcpy(r[i].title, n[i]); snprintf(r[i].id, 48, "r%d", i); strcpy(r[i].url, "http://x"); strcpy(r[i].artist, "DE"); strcpy(r[i].album, "indie,rock,alternative"); strcpy(r[i].suffix, i & 1 ? "AAC+" : "MP3"); strcpy(r[i].year, "128k"); r[i].saved = i < 3; }
        app.radios = r; app.nradios = 9; app.radio_query = ""; app.radio_title = "Lina Berg - Night Signals"; app.status = "";
        app.view = V_RADIO; app.now = &r[1]; shot(v[1], "radio");
        app.queue = r; app.nqueue = 9; app.cur = 1; app.tab = TAB_NEXT; app.view = V_PLAYER; shot(v[1], "radioplayer");
        app.now = q; app.queue = q; app.nqueue = 22; app.cur = 0; app.offline_id = "3"; shot(v[1], "saving");
    }
    printf("%d Fehler\n", bad);
    return bad != 0;
}
