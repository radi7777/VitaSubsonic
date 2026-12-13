/* M4A lesen: wo liegen die AAC-Stuecke? Das Dekodieren macht player.c mit Helix. Kein Apple Lossless, kein Kopierschutz. */
#ifndef MP4_H
#define MP4_H
#include <stdio.h>
typedef struct {
    int n, rate, ch;                            /* Zahl der Stuecke; Rate des AAC-Kerns (HE-AAC: die halbe) */
    int scale, step, lead;                      /* Zeiteinheiten je Sekunde, je Stueck, Vorlauf am Anfang */
    double dur;
    unsigned *off, *size;
} Mp4;
int  mp4_open(Mp4 *m, FILE *f, int table);      /* 0 = spielbar; ohne table bleiben off und size leer */
void mp4_close(Mp4 *m);
/* naechster Kasten dieser Art in at..end, NULL = irgendeiner (kind sagt, welcher); s..e = Inhalt. 0 = gefunden */
int  mp4_box(FILE *f, long at, long end, const char *want, char kind[5], long *s, long *e);
#endif
