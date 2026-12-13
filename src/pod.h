/* Podcasts ohne eigenen Server: gefunden ueber das Verzeichnis von Apple, Folgen aus dem RSS-Feed (wie pod.c der
 * Amiga-App). Eine Folge ist ein Track mit url "pod:<sendung>/<folge>", ihre Sendung ein Album "pc-<sendung>".
 * Alles liegt als Text unter podcasts/: list.txt, <sendung>.txt = Folgen, <sendung>.pos = gehoerte Stellen. */
#ifndef POD_H
#define POD_H
#include "sub.h"
int  pod_init(const char *data_dir);
int  pod_albums(Album **copy, int *n);          /* 1 = hat sich geaendert, neue Kopie fuer den Aufrufer */
int  pod_tracks(const char *albumid, Track **t, int *n);
int  pod_url(const Track *t, char *out, size_t size);          /* 0 = da */
int  pod_image(const char *albumid, char *out, size_t size);   /* 0 = da */
/* Suche und Abos als Liste: Track mit id, title, artist = Macher, saved = abonniert; query "" = die Abos */
int  pod_search(CURL *c, const char *query, char *err, size_t es);       /* Arbeitsfaden */
void pod_rows(const char *query, Track **t, int *n);
int  pod_toggle(const char *id);                /* 1 = jetzt abonniert, 0 = abbestellt */
void pod_stale(const char *albumid);            /* diese Sendung (NULL = alle) bald neu lesen */
int  pod_due(void);                             /* gibt es etwas zu lesen? */
void pod_work(CURL *c);                         /* liest alles Faellige; eigener Faden */
int  pod_message(char *out, size_t size);
/* Stand: */
int  pod_resume(const Track *t);                /* Sekunden, 0 = von vorn */
void pod_note(const Track *t, int pos, int dur, int finished);
/* Folgen auf der Karte, ein eigener Faden laedt sie: */
void pod_keep(const Track *t);                  /* laden, abbrechen oder loeschen */
int  pod_file(const Track *t, char *path, size_t size);        /* 0 = liegt auf der Karte */
int  pod_saving(void);
#endif
