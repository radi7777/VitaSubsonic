/* Cover: einmal holen, als JPEG ablegen, in der gezeigten Groesse als Textur bereithalten. */
#ifndef COVER_H
#define COVER_H
#include "gfx.h"
int  cover_init(const char *dir);
void cover_frame(void);                         /* einmal je Bild, vor ui_draw */
int  cover_color(const char *albumid, Color *c);/* Verlaufsfarbe; 0 = noch unbekannt */
void cover_fetch(void *curl, const char *albumid);   /* nur auf die Karte; aus einem Arbeitsfaden */
void cover_retry(void);                         /* nach neuer Anmeldung */
#define COVER_MAIN 224
#endif
