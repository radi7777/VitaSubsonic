#ifndef BG_H
#define BG_H
void bg_init(void);
void bg_poll(int busy, int input);              /* in jeder Runde; busy = die Vita muss wach bleiben */
int  bg_front(void);                            /* 0 = Startbildschirm oder andere App davor: nicht zeichnen */
int  bg_quit(void);                             /* im LiveArea geschlossen: sofort beenden */
int  bg_resumed(void);                          /* einmal 1 nach der Rueckkehr */
#endif
