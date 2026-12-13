/* Weiterspielen hinter der PS-Taste und bei gedrueckter Einschalttaste.
 *
 * Moeglich macht es ATTRIBUTE 0x88008 im Paket (CMakeLists.txt): 0x8 = die App laeuft im Hintergrund
 * weiter, 0x80000 = kein Standby durch das System. Weg nach Mixtape (github.com/dadcapgamer/Mixtape, MIT),
 * ABSvita und ElevenMPV-A. Weil die Vita nun nicht mehr von allein schlafen geht, macht das der Faden
 * unten. Das Schliessen im LiveArea kommt als Ereignis und muss beantwortet werden. */
#include <string.h>
#include <psp2/appmgr.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/power.h>
#include "bg.h"
#include "plat.h"
#define STANDBY_AFTER (10 * 60)

typedef struct { int event; SceUID app; char param[56]; } Event;     /* steht nicht im SDK */
int sceAppMgrReceiveEventNum(int *num);
int sceAppMgrReceiveEvent(Event *e);

static volatile int front = 1, quit, resumed, awake;
static volatile unsigned last_active;

static unsigned seconds(void) { return (unsigned)(sceKernelGetProcessTimeWide() / 1000000); }

static int power_thread(SceSize n, void *a)
{
    (void)n; (void)a;
    for (;;) {
        if (awake) sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DISABLE_AUTO_SUSPEND);
        else if (seconds() - last_active > STANDBY_AFTER) {
            plat_log("nichts zu tun: standby");
            last_active = seconds();
            scePowerRequestSuspend();
        }
        sceKernelDelayThread(1000000);
    }
    return 0;
}
void bg_init(void)
{
    SceUID t = sceKernelCreateThread("power", power_thread, 0x10000100, 0x4000, 0, 0, NULL);
    last_active = seconds();
    if (t >= 0) sceKernelStartThread(t, 0, NULL);
    plat_log("bgm %08x", (unsigned)sceAppMgrAcquireBgmPort());
}
static void on_event(int e)
{
    plat_log("ereignis %08x", (unsigned)e);
    if (e == 0x20000001) quit = 1;                             /* im LiveArea geschlossen */
    else if (e == 0x10000002) front = 0;
    else if (e == 0x10000001 || e == 0x10000003) front = resumed = 1;
}
void bg_poll(int busy, int input)
{
    static double next;
    SceAppMgrAppState st;
    int n = 0;

    awake = busy;
    if (busy || input) last_active = seconds();
    if (plat_now() < next) return;
    next = plat_now() + .05;
    if (!sceAppMgrReceiveEventNum(&n))
        while (n-- > 0) {
            Event e;
            if (sceAppMgrReceiveEvent(&e) < 0) break;
            on_event(e.event);
        }
    memset(&st, 0, sizeof(st));
    if (_sceAppMgrGetAppState(&st, sizeof(st), 0x03570011) < 0) return;
    while (st.systemEventNum-- > 0) {
        SceAppMgrSystemEvent e;
        if (sceAppMgrReceiveSystemEvent(&e) < 0) break;
        on_event(e.systemEvent);
    }
}
int bg_front(void) { return front; }
int bg_quit(void) { return quit; }
int bg_resumed(void) { int r = resumed; resumed = 0; return r; }
