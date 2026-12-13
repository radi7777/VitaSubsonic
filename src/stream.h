/* Laedt eine Datei in einen Ringpuffer. Springen geht ueber HTTP-Range, und reisst die
 * Verbindung ab, geht es an derselben Stelle weiter. */
#ifndef STREAM_H
#define STREAM_H
#include <pthread.h>
#define STREAM_CAP (12 << 20)                /* gut 5 Minuten MP3 mit 320 kbit/s */
typedef struct {
    pthread_mutex_t m; pthread_cond_t c;
    unsigned char *buf;
    long long base, end, rpos, size;         /* im Puffer liegt base..end; size 0 = unbekannt */
    int gen, active, eof, error, resumable, waiting;
    volatile int interrupt;                  /* stream_read soll nicht weiter warten */
    int live;                                /* Radio: endlos, ohne Springen */
    char url[1024], msg[96], ctype[40], title[160];   /* title: laufender Titel des Senders */
} Stream;
int  stream_init(Stream *s);                 /* einmal, startet den Ladefaden */
enum { ST_ONCE, ST_RANGE, ST_LIVE };
void stream_open(Stream *s, const char *url, int mode);   /* alles ohne "://" hinter 2 Zeichen ist eine Datei */
void stream_close(Stream *s);
int  stream_read(Stream *s, void *dst, int n);   /* wartet; weniger als n: Ende, Fehler oder interrupt */
void stream_seek(Stream *s, long long pos);
void stream_interrupt(Stream *s, int on);
int  stream_loaded(Stream *s);               /* alles da, die Leitung ist frei */
#endif
