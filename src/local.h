/* Eigene MP3, FLAC und M4A (AAC) von der Speicherkarte (Rubrik Folder). Gelesen wird nur, geschrieben nie. */
#ifndef LOCAL_H
#define LOCAL_H
#include "sub.h"
/* Durchsucht dir samt Unterordnern; laeuft in einem Arbeitsfaden. Tracks nach Alben geordnet, url = Pfad.
 * 0 = ok, -1 = Ordner nicht lesbar. *count zaehlt waehrenddessen die Dateien. */
int  local_scan(const char *dir, Album **a, int *na, Track **t, int *nt, volatile int *count, volatile int *stop);
/* Wo liegt Musik? Alle Laufwerke ohne die Systemordner, je Fund mit Titelzahl. */
void local_find(Found **f, int *n);
/* Unterordner von dir ("" = Laufwerke), nach Namen; *files = Musikdateien direkt darin. 0 = lesbar */
int  local_dirs(const char *dir, char (**names)[256], int *n, int *files);
void local_join(char *out, size_t size, const char *dir, const char *name);
void local_up(char *dir);                       /* eine Ebene hoeher, zuletzt "" */
void local_set(const Track *t, int n);          /* woher local_cover die Bilder nimmt; legt sich eine Kopie an */
int  local_cover(const char *albumid, Buf *b);  /* 0 = da: folder.jpg und Verwandte, sonst das Bild im Titel */
int  local_lyrics(const Track *t, Lyrics *l);   /* 0 = da: .lrc neben der Datei, sonst im Etikett */
#endif
