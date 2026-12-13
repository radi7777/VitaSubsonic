/* Oberflaeche im Aufbau von AmiSubsonic. Sie zeigt, was in `app` steht, und meldet
 * Bedienung ueber ui_event() - von Netz und Ton weiss sie nichts. */
#ifndef UI_H
#define UI_H
#include <string.h>
#include "gfx.h"
enum { V_HOME, V_ALBUMS, V_TRACKS, V_FAVORITES, V_SEARCH, V_RADIO, V_OFFLINE, V_FALBUMS, V_FTRACKS, V_SUBS, V_PODADD, V_SETTINGS, V_PHONE, V_FOUND, V_PICK, V_PLAYER };
enum { TAB_NEXT, TAB_LYRICS, TAB_VIS };
enum { S_URL, S_USER, S_PASS, S_CONNECT, S_PHONE, S_FOLDER, S_QUALITY, S_COUNT };
typedef struct { char id[48], title[96], artist[64], year[8]; } Album;
typedef struct { char id[48], albumid[48], title[128], artist[64], album[96], suffix[8], year[8]; int secs;
    char url[256]; int saved; } Track;          /* url: Radiosender oder eigene Datei; saved: vom Anwender gemerkt */
typedef struct Found { char path[256]; int files, sub; } Found;      /* sub: Unterordner des Eintrags darueber */
#define IS_RADIO(t) (!strncmp((t)->url, "http", 4))
#define IS_POD(t)   (!strncmp((t)->url, "pod:", 4))
#define IS_FILE(t)  ((t)->url[0] && !IS_RADIO(t) && !IS_POD(t))
typedef struct {
    int view, tab;
    const Album *albums; int nalbums;           /* Liste der Ansicht Home / Albums */
    const Track *tracks; int ntracks;           /* Liste der Ansicht Tracks / Favorites */
    const Track *queue; int nqueue, cur;        /* UP NEXT: das gezeigte Album; cur = laufender Titel darin oder -1 */
    const Album *shown;                         /* Angaben dazu, wenn es nicht laeuft */
    const Track *now;                           /* laufender Titel (Leiste unten) oder NULL */
    char *const *lyrics; const int *lyric_ms; int nlyrics, lyric_cur;   /* lyric_cur -1: ohne Zeitmarken */
    Color color;                                /* Hauptfarbe des Covers */
    int playing, buffering, pos, dur, volume;   /* Sekunden, 0..100 */
    const Track *radios; int nradios;           /* gemerkte Sender oder Suchergebnis; V_SEARCH: saved = es ist ein Album */
    const char *radio_title;                    /* was der Sender gerade spielt */
    int searching;
    const char *radio_query;                    /* "" = eigene Sender */
    const char *offline_id; int offline_ask;    /* Album, das der Knopf laedt, oder ""; ask: wirklich loeschen? */
    const struct Found *found; int nfound, finding;   /* Ordner mit Musik, finding: wird noch gesucht */
    const char *folder;
    const char *pick_path;                      /* Ordnerwahl: "" = Laufwerke */
    const char (*pick)[256]; int npick, pick_files;   /* Unterordner; so viele Musikdateien liegen direkt hier */
    int scanned;                                /* eigene Dateien: so viele schon gelesen */
    int loading;
    const char *status;                         /* Meldung ueber der Leiste oder "" */
    const char *setting[S_COUNT];
    const char *phone_url, *phone_code;         /* Ansicht V_PHONE; url "" = kein WLAN */
    int connected;                              /* 0 nein, 1 ja, 2 wird geprueft */
} App;
extern App app;
enum { E_VIEW, E_ALBUM, E_TRACK, E_QUEUE, E_PREV, E_PLAY, E_NEXT, E_SEEK, E_VOLUME, E_SETTING,
       E_OFFLINE, E_RADIO, E_RSEARCH, E_RCLEAR, E_RSAVE, E_PICK, E_PICKUP, E_FOUND, E_EPSAVE };
void ui_event(int ev, int arg);                 /* kommt aus core.c / host/test.c */
int  ui_saved(const char *albumid, int *done, int *total);  /* 0 nein, 1 auf der Karte, 2 wird geladen; aus offline.c */
/* 0 keine Folge, 1 neu, 2 angefangen (pos), 3 gehoert; date "12 Oct 2026", brief kuerzer; aus pod.c */
int  ui_episode(const Track *t, char date[16], char brief[16], int *pos);
int  ui_ep_saved(const Track *t, int *percent); /* Folge: 0 nein, 1 auf der Karte, 2 wird geladen (percent -1 = wartet); aus pod.c */
int  ui_cover(const char *albumid, int size);   /* Textur in genau dieser Groesse oder -1, aus cover.c */
void ui_init(void);
void ui_draw(void);
void ui_pointer(int x, int y, int down);        /* jedes Bild */
enum { K_UP, K_DOWN, K_LEFT, K_RIGHT, K_OK, K_BACK };
void ui_key(int k);
void ui_select(void);                           /* Select: Album laden bzw. Sender merken */
void ui_radio_top(void);
void ui_pick_top(void);
void ui_list_reset(void);                       /* neue Liste in UP NEXT / LYRICS: nach oben */
#endif
