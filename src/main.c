#include <string.h>
#include <psp2/appmgr.h>
#include <psp2/apputil.h>
#include <psp2/common_dialog.h>
#include <psp2/ctrl.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/dirent.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/net/net.h>
#include <psp2/net/netctl.h>
#include <psp2/power.h>
#include <psp2/rtc.h>
#include <psp2/sysmodule.h>
#include <psp2/touch.h>
#include "bg.h"
#include "core.h"
#include "gfx.h"
#include "net.h"
#include "offline.h"
#include "plat.h"
#include "pod.h"
#include "ui.h"
#define DATA "ux0:data/VitaSubsonic"
#define IDLE_AFTER 4.                            /* Sekunden; danach nur noch wenige Bilder */

unsigned int sceUserMainThreadStackSize = 1024 * 1024;
int _newlib_heap_size_user = 128 * 1024 * 1024;

static void net_start(void)
{
    static char mem[1024 * 1024];
    SceNetInitParam p = { mem, sizeof(mem), 0 };
    sceSysmoduleLoadModule(SCE_SYSMODULE_NET);
    if (sceNetShowNetstat() == (int)SCE_NET_ERROR_ENOTINIT) sceNetInit(&p);
    sceNetCtlInit();
    net_init("app0:cacert.pem");
}
/* ux0:music gehoert der Musik-App der Vita; ohne diese Anmeldung sperrt das System den Ordner (so macht es auch
 * VitaShell). Bleibt er trotzdem zu, kommt music0: als eigenes Laufwerk in die Ordnerwahl. */
static void music_mount(void)
{
    int r = sceAppUtilMusicMount(), a = sceIoDopen("ux0:music"), b = sceIoDopen("music0:");
    plat_log("musikordner: anmelden %08x, ux0:music %08x, music0: %08x", (unsigned)r, (unsigned)a, (unsigned)b);
    if (a < 0 && b >= 0) for (int i = 0; ; i++) if (!plat_drives[i]) { plat_drives[i] = "music0:"; break; }
    if (a >= 0) sceIoDclose(a);
    if (b >= 0) sceIoDclose(b);
}
static void dialog_init(void)                    /* fuer die Bildschirmtastatur */
{
    SceAppUtilInitParam ip;
    SceAppUtilBootParam bp;
    SceCommonDialogConfigParam c;
    memset(&ip, 0, sizeof(ip)); memset(&bp, 0, sizeof(bp));
    sceAppUtilInit(&ip, &bp);
    sceCommonDialogConfigParamInit(&c);
    sceAppUtilSystemParamGetInt(SCE_SYSTEM_PARAM_ID_LANG, (int *)&c.language);
    sceAppUtilSystemParamGetInt(SCE_SYSTEM_PARAM_ID_ENTER_BUTTON, (int *)&c.enterButtonAssign);
    sceCommonDialogSetConfigParam(&c);
}

/* Bildschirm aus, Musik weiter. Einschalttaste und PS-Taste: siehe bg_vita.c. L/R sollten im
 * Dunkeln den Titel wechseln, kommen auf der Vita aber nicht an (Sperrbildschirm). */
static int dark;

static void check_clock(void)                    /* stand die App still? */
{
    static SceRtcTick last;
    SceRtcTick t;
    if (sceRtcGetCurrentTick(&t) < 0) return;
    if (last.tick && t.tick - last.tick > 3000000ULL)
        plat_log("stand still: %d s", (int)((t.tick - last.tick) / 1000000));
    last = t;
}

static int buttons(double now)                   /* 1 = etwas gedrueckt */
{
    static const struct { unsigned b; int k; } map[] = {
        { SCE_CTRL_LEFT, K_LEFT }, { SCE_CTRL_RIGHT, K_RIGHT }, { SCE_CTRL_UP, K_UP },
        { SCE_CTRL_DOWN, K_DOWN }, { SCE_CTRL_CROSS, K_OK }, { SCE_CTRL_CIRCLE, K_BACK }
    };
    const unsigned dir = SCE_CTRL_UP | SCE_CTRL_DOWN | SCE_CTRL_LEFT | SCE_CTRL_RIGHT;
    static unsigned old;
    static double repeat;
    SceCtrlData c;
    unsigned b, hit;

    if (sceCtrlPeekBufferPositive(0, &c, 1) < 0) return 0;
    b = c.buttons;
    if (c.lx < 50) b |= SCE_CTRL_LEFT;
    if (c.lx > 205) b |= SCE_CTRL_RIGHT;
    if (c.ly < 50) b |= SCE_CTRL_UP;
    if (c.ly > 205) b |= SCE_CTRL_DOWN;
    hit = b & ~old;
    if (hit & dir) repeat = now + .4;
    else if ((b & dir) && now > repeat) { hit |= b & dir; repeat = now + .09; }
    old = b;
    if (core_typing()) return 1;                 /* gehoert der Bildschirmtastatur */
    if (dark && (hit & ~(SCE_CTRL_LTRIGGER | SCE_CTRL_RTRIGGER))) {
        dark = 0;
        scePowerRequestDisplayOn();
        return 1;
    }
    if (hit & SCE_CTRL_START) {
        dark = 1;
        scePowerRequestDisplayOff();
        return 0;
    }
    for (unsigned i = 0; i < sizeof(map) / sizeof(map[0]); i++) if (hit & map[i].b) ui_key(map[i].k);
    if (hit & SCE_CTRL_LTRIGGER) ui_event(E_PREV, 0);
    if (hit & SCE_CTRL_RTRIGGER) ui_event(E_NEXT, 0);
    if (hit & SCE_CTRL_SQUARE) ui_event(E_PLAY, 0);
    if (hit & SCE_CTRL_SELECT) ui_select();
    if (hit & SCE_CTRL_TRIANGLE) ui_event(E_VIEW, V_PLAYER);
    return b != 0;
}
static int touch(void)
{
    static int x, y;
    SceTouchData t;
    int down;
    if (sceTouchPeek(SCE_TOUCH_PORT_FRONT, &t, 1) < 0) return 0;
    down = t.reportNum > 0 && !core_typing();
    if (down && dark) { dark = 0; scePowerRequestDisplayOn(); }
    if (down) { x = t.report[0].x / 2; y = t.report[0].y / 2; }
    ui_pointer(x, y, down);
    return down;
}

int main(void)
{
    double last_input = 0, last_draw = 0;

    sceIoMkdir("ux0:data", 0777);
    sceIoMkdir(DATA, 0777);
    sceIoMkdir(DATA "/covers", 0777);
    sceIoRemove(DATA "/log.txt");
    plat_log("start");
    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG);
    sceTouchSetSamplingState(SCE_TOUCH_PORT_FRONT, SCE_TOUCH_SAMPLING_STATE_START);
    if (gfx_init("app0:fonts")) sceKernelExitProcess(1);
    plat_log("grafik ok");
    dialog_init();
    music_mount();
    ui_init();
    bg_init();
    net_start();
    plat_log("netz ok, %d zertifikate", net_certs());
    if (core_init(DATA)) sceKernelExitProcess(2);
    plat_log("kern ok");

    for (;;) {                                   /* beendet wird im LiveArea */
        double now = plat_now();
        int moving = app.view == V_PLAYER && (app.tab == TAB_VIS || (app.tab == TAB_LYRICS && app.lyric_cur >= 0));
        bg_poll(app.playing || offline_busy() || pod_saving(), now - last_input < 1);
        if (bg_quit()) { core_save(); plat_log("geschlossen"); sceKernelExitProcess(0); }
        check_clock();
        if (!bg_front()) {                       /* spielt weiter, aber Bild und Tasten gehoeren anderen */
            core_tick();
            sceKernelDelayThread(50000);
            continue;
        }
        if (bg_resumed()) { dark = 0; last_input = now; }
        if (buttons(now) | touch() | core_typing()) last_input = now;
        core_tick();
        if (now - last_input > IDLE_AFTER && !(moving && app.playing) && now - last_draw < .2) {
            sceKernelDelayThread(16000);
            continue;
        }
        if (!last_draw) plat_log("erstes bild");
        last_draw = now;
        ui_draw();
    }
}
