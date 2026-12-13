/* Visualizer: dieselbe Rechnung wie in AmiSubsonic (visual.c), hier mit Fliesskomma. */
#ifndef VIS_H
#define VIS_H
#include "gfx.h"
#define VIS_HIST 4096                        /* so viele Abtastwerte (mono) braucht ein Bild */
void vis_feed(const short *mono);            /* VIS_HIST Werte, juengster zuletzt; NULL = Stille */
void vis_draw(int x, int y, int w, int h, Color cover);
#endif
