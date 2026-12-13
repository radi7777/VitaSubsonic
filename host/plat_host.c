/* Mac-Gegenstueck zu plat_vita.c: Ton geht in eine WAV-Datei (TONDATEI), mit SCHNELL=1 ohne zu warten. */
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include "../src/plat.h"
static FILE *wav;
long host_blocks; int host_rate;
const char *host_input;                       /* Antwort der "Bildschirmtastatur" */
int plat_input_open(const char *t, const char *i, int m, int y) { (void)t; (void)i; (void)m; (void)y; return 0; }
int plat_input_poll(char *o, int n) { if (!host_input) return -1; snprintf(o, (size_t)n, "%s", host_input); return 1; }
unsigned plat_random(void) { return arc4random(); }
double plat_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
void plat_sleep_ms(int ms) { usleep((useconds_t)ms * 1000); }
void plat_audio_thread(void) { if (getenv("TONDATEI")) wav = fopen(getenv("TONDATEI"), "wb"); }
void plat_audio_out(int rate, const short *s)
{
    host_rate = rate; host_blocks++;
    if (wav) { fwrite(s, 4, AUDIO_N, wav); fflush(wav); }   /* rohe 16-Bit-Werte, stereo */
    if (!getenv("SCHNELL")) usleep((useconds_t)(1e6 * AUDIO_N / rate));
}
void plat_audio_volume(int p) { (void)p; }
void plat_log(const char *f, ...) { (void)f; }
void plat_ip(char *o, int n) { snprintf(o, (size_t)n, "127.0.0.1"); }
int plat_mkdir(const char *p) { return mkdir(p, 0755); }
const char *plat_drives[] = { "/", NULL };
int plat_is_dir(const char *d, const struct dirent *e) { (void)d; return e->d_type == DT_DIR; }
int plat_rmdir(const char *p) { return rmdir(p); }
int plat_rename(const char *a, const char *b) { return rename(a, b); }
