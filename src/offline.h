/* Alben auf der Speicherkarte: ein Faden laedt sie, alle Dateiarbeit an ihnen macht nur er. */
#ifndef OFFLINE_H
#define OFFLINE_H
#include "sub.h"
void offline_quality(int kbit);                 /* 0 = wie auf dem Server, sonst MP3 mit hoechstens so viel; gilt fuer neue Titel */
int  offline_init(const char *data_dir);
void offline_add(const char *albumid);
void offline_remove(const char *albumid);
int  offline_busy(void);                        /* es wird gerade geladen */
int  offline_albums(Album **copy, int *n);      /* 1 = hat sich geaendert, neue Kopie fuer den Aufrufer */
int  offline_tracks(const char *albumid, Track **t, int *n);          /* 0 = liegt auf der Karte */
int  offline_file(const Track *t, char *path, size_t size);           /* 0 = da; die Endung sagt das Format */
int  offline_lyrics(const Track *t, Lyrics *l);                       /* 0 = da */
int  offline_message(char *out, size_t size);   /* 1 = neue Meldung fuer den Anwender */
#endif
