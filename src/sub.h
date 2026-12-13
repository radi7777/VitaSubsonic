/* Subsonic-/Navidrome-Schnittstelle. Alles hier laeuft in Arbeitsfaeden, nie in der Oberflaeche. */
#ifndef SUB_H
#define SUB_H
#include "net.h"
#include "ui.h"
typedef struct { char url[160], user[64], pass[96]; } Config;
typedef struct { char **line; int *ms; int n, synced; } Lyrics;   /* ms: Zeitmarke oder -1 */
void sub_setup(const Config *c);
void sub_url(char *out, size_t size, const char *method, const char *extra);
int  sub_ping(CURL *c, char *err, size_t es);
/* haengen an *list an; Rueckgabe: Zahl der neuen Eintraege oder -1 */
int  sub_albums(CURL *c, const char *type, int offset, int size, Album **list, int *n, char *err, size_t es);
int  sub_songs(CURL *c, int offset, int size, Track **list, int *n, char *err, size_t es);
int  sub_starred(CURL *c, Track **list, int *n, char *err, size_t es);
int  sub_album_songs(CURL *c, const char *id, Track **list, int *n, char *err, size_t es);
/* 0 = ok, 1 = der Server lehnt ab, -1 = Netz */
int  sub_album_text(CURL *c, const char *id, Buf *b, char *err, size_t es);
int  sub_album_parse(const char *json, Album *a, Track **t, int *n);
int  sub_radios(CURL *c, Track **list, int *n, char *err, size_t es);
int  sub_radio_search(CURL *c, const char *query, Track **list, int *n, char *err, size_t es);
void lyrics_parse(Lyrics *l, const char *text);
int  sub_lyrics(CURL *c, const Track *t, Lyrics *out);      /* Server, sonst lrclib.net; n = 0: keine */
void lyrics_free(Lyrics *l);
void sub_scrobble(CURL *c, const char *id, int played);
#endif
