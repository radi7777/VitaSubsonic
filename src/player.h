/* Abspieler: laedt, dekodiert und gibt aus, alles in eigenen Faeden. MP3 und FLAC kommen
 * im Original, alles andere laesst er sich vom Server in MP3 wandeln. */
#ifndef PLAYER_H
#define PLAYER_H
#include "ui.h"
typedef struct {
    int tag;                                  /* Nummer aus player_play / player_next */
    int active, paused, buffering, ended;
    double pos, dur;
    char title[160];                          /* Radio: was der Sender gerade spielt */
    char error[96];                           /* leer = alles gut */
} PlayerState;
int  player_init(void);
void player_play(const Track *t, int tag, double from, int paused);
void player_next(const Track *t, int tag);    /* folgt lueckenlos; NULL = danach Schluss */
void player_pause(int on);
void player_seek(double sec);
void player_stop(void);
void player_state(PlayerState *s);
void player_pcm(short *mono, int n);          /* die letzten n Werte fuer den Visualizer */
#endif
