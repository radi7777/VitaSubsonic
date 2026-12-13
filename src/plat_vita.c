#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <psp2/audioout.h>
#include <psp2/ime_dialog.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/io/dirent.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/rng.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/net/netctl.h>
#include "plat.h"

/* ---------------------------------------------------------------- Bildschirmtastatur */

static SceWChar16 w_title[64], w_init[520], w_buf[520];

static void to16(SceWChar16 *d, int max, const char *s)
{
    int n = 0;
    while (*s && n < max - 1) {
        unsigned c = (unsigned char)*s++;
        int more = c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        if (more) c &= more == 2 ? 0x0F : 0x1F;
        while (more-- && *s) c = c << 6 | ((unsigned char)*s++ & 0x3F);
        d[n++] = (SceWChar16)c;
    }
    d[n] = 0;
}

static void to8(char *d, int max, const SceWChar16 *s)
{
    int n = 0;
    for (; *s && n < max - 4; s++) {
        unsigned c = *s;
        if (c >= 0xD800 && c < 0xE000) continue;      /* Emojis kann die Schrift nicht */
        if (c < 0x80) d[n++] = (char)c;
        else if (c < 0x800) { d[n++] = (char)(0xC0 | c >> 6); d[n++] = (char)(0x80 | (c & 63)); }
        else {
            d[n++] = (char)(0xE0 | c >> 12);
            d[n++] = (char)(0x80 | (c >> 6 & 63));
            d[n++] = (char)(0x80 | (c & 63));
        }
    }
    d[n] = 0;
}

int plat_input_open(const char *title, const char *initial, int max, int type)
{
    SceImeDialogParam p;

    to16(w_title, 64, title);
    to16(w_init, 520, initial);
    memset(w_buf, 0, sizeof(w_buf));
    sceImeDialogParamInit(&p);
    p.type = type == TI_URL ? SCE_IME_TYPE_URL : SCE_IME_TYPE_DEFAULT;
    p.option = SCE_IME_OPTION_NO_AUTO_CAPITALIZATION | SCE_IME_OPTION_NO_ASSISTANCE;
    p.dialogMode = SCE_IME_DIALOG_DIALOG_MODE_WITH_CANCEL;
    p.textBoxMode = type == TI_PASSWORD ? SCE_IME_DIALOG_TEXTBOX_MODE_PASSWORD
                                        : SCE_IME_DIALOG_TEXTBOX_MODE_WITH_CLEAR;
    p.title = w_title;
    p.maxTextLength = max > 510 ? 510 : max;
    p.initialText = w_init;
    p.inputTextBuffer = w_buf;
    return sceImeDialogInit(&p) < 0 ? -1 : 0;
}

int plat_input_poll(char *out, int size)
{
    SceImeDialogResult r;
    SceCommonDialogStatus s = sceImeDialogGetStatus();

    if (s == SCE_COMMON_DIALOG_STATUS_RUNNING) return 0;
    if (s != SCE_COMMON_DIALOG_STATUS_FINISHED) return -1;
    memset(&r, 0, sizeof(r));
    sceImeDialogGetResult(&r);
    sceImeDialogTerm();
    if (r.button != SCE_IME_DIALOG_BUTTON_ENTER) return -1;
    to8(out, size, w_buf);
    return 1;
}

/* ---------------------------------------------------------------- Ton */

static volatile int port = -1, volume = 75;

static void set_volume(void)
{
    int p = volume * volume * SCE_AUDIO_VOLUME_0DB / 10000, v[2] = { p, p };
    if (port >= 0) sceAudioOutSetVolume(port, SCE_AUDIO_VOLUME_FLAG_L_CH | SCE_AUDIO_VOLUME_FLAG_R_CH, v);
}
void plat_audio_volume(int p) { volume = p; set_volume(); }
void plat_audio_thread(void) { sceKernelChangeThreadPriority(sceKernelGetThreadId(), 0x40); }
void plat_audio_out(int rate, const short *s)
{
    static short buf[2][AUDIO_N * 2];            /* die Ausgabe liest noch, wenn der Aufruf zurueckkommt */
    static int w, cur_rate;
    if (rate != cur_rate && port >= 0) {
        sceAudioOutOutput(port, NULL);           /* zu Ende spielen */
        sceAudioOutReleasePort(port);
        port = -1;
    }
    if (port < 0) {                              /* BGM laeuft auch bei dunklem Bildschirm */
        port = sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_BGM, AUDIO_N, rate, SCE_AUDIO_OUT_MODE_STEREO);
        cur_rate = rate;
        set_volume();
    }
    memcpy(buf[w ^= 1], s, sizeof(buf[0]));
    if (port < 0 || sceAudioOutOutput(port, buf[w]) < 0) sceKernelDelayThread(1000000u * AUDIO_N / (unsigned)rate);
}

/* ---------------------------------------------------------------- Sonstiges */

unsigned plat_random(void)
{
    unsigned v = 0;
    sceKernelGetRandomNumber(&v, sizeof(v));
    return v;
}
double plat_now(void) { return sceKernelGetProcessTimeWide() / 1e6; }
void plat_sleep_ms(int ms) { sceKernelDelayThread((unsigned)ms * 1000); }
void plat_log(const char *fmt, ...)
{
    char b[400];
    va_list a;
    SceUID f;
    int n = snprintf(b, sizeof(b), "%8.3f [%x] ", plat_now(), (unsigned)sceKernelGetThreadId());
    va_start(a, fmt);
    n += vsnprintf(b + n, sizeof(b) - (size_t)n - 1, fmt, a);
    va_end(a);
    if (n > (int)sizeof(b) - 2) n = sizeof(b) - 2;
    b[n++] = '\n';
    f = sceIoOpen("ux0:data/VitaSubsonic/log.txt", SCE_O_WRONLY | SCE_O_CREAT | SCE_O_APPEND, 0666);
    if (f >= 0) { sceIoWrite(f, b, (SceSize)n); sceIoClose(f); }
}

/* Wer beendet die App? Die Adressen gelten relativ zu main (arm-vita-eabi-addr2line). */
int main(void);
void __real_abort(void);
int  __real_sceKernelExitProcess(int r);
void __wrap_abort(void)
{
    plat_log("abort von %p, main %p", __builtin_return_address(0), (void *)main);
    __real_abort();
    for (;;) ;
}
int __wrap_sceKernelExitProcess(int r)
{
    plat_log("ende %d von %p, main %p", r, __builtin_return_address(0), (void *)main);
    return __real_sceKernelExitProcess(r);
}
void plat_ip(char *out, int size)
{
    SceNetCtlInfo i;
    memset(&i, 0, sizeof(i));
    out[0] = 0;
    if (sceNetCtlInetGetInfo(SCE_NETCTL_INFO_GET_IP_ADDRESS, &i) >= 0) snprintf(out, (size_t)size, "%s", i.ip_address);
}
int plat_mkdir(const char *p) { return sceIoMkdir(p, 0777); }
const char *plat_drives[] = { "ux0:", "uma0:", "imc0:", "xmc0:", "ur0:", NULL, NULL };      /* ein Platz frei fuer music0: */
int plat_is_dir(const char *d, const struct dirent *e) { (void)d; return SCE_S_ISDIR(e->d_stat.st_mode); }
int plat_rmdir(const char *p) { return sceIoRmdir(p); }
int plat_rename(const char *from, const char *to)
{
    sceIoRemove(to);                             /* sceIoRename ersetzt nicht */
    return sceIoRename(from, to);
}
