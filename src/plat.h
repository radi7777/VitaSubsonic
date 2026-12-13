/* Was nur die Vita kann: plat_vita.c, fuer den Test am Mac host/plat_host.c. */
#ifndef PLAT_H
#define PLAT_H
#define AUDIO_N 1024                                     /* Abtastwerte je Block */
enum { TI_TEXT, TI_URL, TI_PASSWORD };
int      plat_input_open(const char *title, const char *initial, int max, int type);
int      plat_input_poll(char *out, int size);           /* 0 laeuft noch, 1 fertig, -1 abgebrochen */
unsigned plat_random(void);
double   plat_now(void);                                 /* Sekunden, springt nie zurueck */
void     plat_sleep_ms(int ms);
void     plat_audio_thread(void);                        /* ruft der Tonfaden einmal fuer sich auf */
void     plat_audio_out(int rate, const short *stereo);  /* AUDIO_N Paare, wartet bis Platz ist */
void     plat_audio_volume(int percent);
void     plat_log(const char *fmt, ...);                 /* ux0:data/VitaSubsonic/log.txt; nie Zugangsdaten hineinschreiben */
void     plat_ip(char *out, int size);                   /* eigene Adresse im WLAN oder "" */
int      plat_mkdir(const char *path);
extern const char *plat_drives[];         /* wo Musik liegen kann, NULL am Ende */
struct dirent;
int      plat_is_dir(const char *dir, const struct dirent *e);
int      plat_rmdir(const char *path);
int      plat_rename(const char *from, const char *to);  /* ersetzt das Ziel */
#endif
