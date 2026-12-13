/* Zugangsdaten am Handy eintippen: kleine Seite im WLAN, nur solange die Ansicht offen ist, mit Code vom Bildschirm. */
#ifndef WEBSETUP_H
#define WEBSETUP_H
#include "sub.h"
#define WEB_PORT 8080
int         web_start(void);                    /* 0 = laeuft */
void        web_stop(void);
const char *web_code(void);
int         web_poll(Config *c);                /* 1 = etwas angekommen; leere Felder bleiben, wie sie waren */
#endif
