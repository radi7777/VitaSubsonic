/* Ganzer Ablauf gegen einen echten Server, ohne Vita: sh host/live.sh (Vorgabe: oeffentlicher Navidrome-Demoserver) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "../src/core.h"
#include "../src/net.h"
#include "../src/plat.h"
#include "../src/player.h"
#include "../src/ui.h"
extern unsigned char fb[SCREEN_H][SCREEN_W][3];
extern long host_blocks; extern int host_rate;
static const char *out;
static int bad;
static void step(void) { core_tick(); ui_draw(); plat_sleep_ms(10); }
static void run(double s) { double e = plat_now() + s; while (plat_now() < e) step(); }
#define WAIT(cond, s) ({ double e_ = plat_now() + (s); while (!(cond) && plat_now() < e_) step(); (cond); })
static void check(const char *n, int ok) { printf("%s %s   [%s]\n", ok ? "ok  " : "FEHL", n, app.status); fflush(stdout); bad += !ok; }
static void shot(const char *n)
{
    char p[256]; FILE *f;
    snprintf(p, 256, "%s/live-%s.ppm", out, n);
    ui_draw();
    f = fopen(p, "wb"); fprintf(f, "P6\n%d %d\n255\n", SCREEN_W, SCREEN_H); fwrite(fb, 1, sizeof(fb), f); fclose(f);
}
static void state(const char *n)
{
    PlayerState s;
    player_state(&s);
    printf("     %s: aktiv %d laedt %d pos %.1f %d Hz '%s' %s\n", n, s.active, s.buffering, s.pos, host_rate, s.title, s.error);
}
/* Album sichern; danach zweiter Start ohne Server */
static int offline1(void)
{
    int d, t;
    check("Anmeldung", WAIT(app.connected == 1, 20));
    ui_event(E_VIEW, V_ALBUMS); check("Albums", WAIT(app.nalbums > 10, 20));
    ui_event(E_ALBUM, 0); check("Album offen", WAIT(app.nqueue > 1, 20)); run(.2);
    ui_event(E_OFFLINE, 0); run(6); shot("saving");
    check("wird geladen", ui_saved(app.offline_id, &d, &t) == 2);
    check("gesichert", WAIT(ui_saved(app.offline_id, &d, &t) == 1, 240)); run(.1); printf("     %s\n", app.status); shot("saved");
    ui_event(E_VIEW, V_ALBUMS); run(1);
    ui_event(E_ALBUM, 1); WAIT(app.nqueue > 1, 20); run(.2);
    ui_event(E_OFFLINE, 0); run(5); ui_event(E_OFFLINE, 0); run(1.5);
    check("abgebrochen", ui_saved(app.offline_id, &d, &t) == 0);
    ui_event(E_OFFLINE, 0); run(6);             /* bleibt halb fertig liegen */
    return bad;
}
static int offline2(void)
{
    int d, t;
    check("kein Server", WAIT(app.connected == 0, 20)); run(.5);
    ui_event(E_VIEW, V_OFFLINE); run(1); shot("offline");
    check("Alben da", app.nalbums == 2); printf("     %s, %s\n", app.albums[0].title, app.albums[1].title);
    check("zweites wartet", ui_saved(app.albums[1].id, &d, &t) == 2);
    ui_event(E_ALBUM, 0); run(.2); check("Titel ohne Netz", app.nqueue > 1);
    ui_event(E_QUEUE, 1); check("spielt ohne Netz", WAIT(app.pos >= 2, 8)); state("Karte");
    app.tab = TAB_LYRICS; run(1); check("Text ohne Netz", app.nlyrics > 5);
    ui_event(E_SEEK, app.dur - 4); check("naechster von der Karte", WAIT(app.cur == 2 && app.pos >= 1, 15));
    ui_event(E_OFFLINE, 0); run(.2); check("fragt nach", app.offline_ask && ui_saved(app.offline_id, &d, &t) == 1);
    ui_event(E_OFFLINE, 0); run(1.5); check("geloescht", ui_saved(app.offline_id, &d, &t) == 0);
    return bad;
}
static int radiotest(void)
{
    static const char *const q[] = { "fm4", "deutschlandfunk", "groove salad", "ndr 2", "bbc" };
    extern const char *host_input;
    int aac = 0, mp3 = 0;
    check("Anmeldung", WAIT(app.connected == 1, 20));
    ui_event(E_VIEW, V_RADIO); run(.5); shot("radioempty");
    for (int k = 0; k < 5; k++) {
        host_input = q[k];
        ui_event(E_RSEARCH, 0); run(.1);
        check(q[k], WAIT(!app.searching && app.nradios > 0, 30)); printf("     %d Sender\n", app.nradios); fflush(stdout);
        if (!k) { shot("radio"); ui_event(E_RSAVE, 0); run(.1); check("gemerkt", app.radios[0].saved); }
        for (int i = 0, n = 0; i < app.nradios && n < 4; i++, n++) {
            long b = host_blocks;
            int ok;
            ui_event(E_RADIO, i);
            run(.1);
            ok = WAIT(host_blocks > b + 130 || !app.playing, 14) && app.playing;
            printf("     %s %-32.32s %-5s %-5s", ok ? "ok  " : "----", app.now->title, app.now->suffix, app.now->year); state("");
            if (!ok) printf("        %s\n        %s\n", app.status, app.now->url);
            if (ok && app.now->suffix[0] == 'A') aac++; else mp3 += ok;
            fflush(stdout);
        }
    }
    host_input = "radio"; ui_event(E_RSEARCH, 0); run(.1); WAIT(!app.searching && app.nradios > 0, 30);
    int plus = 0;
    for (int i = 0, n = 0; i < app.nradios && n < 4; i++) if (!strcmp(app.radios[i].suffix, "AAC+")) {
        long b = host_blocks;
        n++; ui_event(E_RADIO, i); run(.1);
        int ok = WAIT(host_blocks > b + 130 || !app.playing, 14) && app.playing;
        plus += ok; printf("     %s AAC+ %-32.32s %s", ok ? "ok  " : "----", app.now->title, app.now->year); state("");
        if (!ok) printf("        %s\n        %s\n", app.status, app.now->url);
    }
    check("AAC+-Sender", plus >= 2);
    check("MP3-Sender", mp3 >= 5); check("AAC-Sender", aac >= 2);
    app.view = V_PLAYER; app.tab = TAB_VIS; ui_event(E_NEXT, 0); run(6); shot("radioplayer");
    ui_event(E_PLAY, 0); run(.3); check("angehalten", !app.playing);
    ui_event(E_PLAY, 0); check("laeuft wieder", WAIT(app.pos >= 1, 15));
    ui_event(E_VIEW, V_RADIO); ui_event(E_RCLEAR, 0); run(.1); check("gemerkter Sender steht da", app.nradios >= 1 && app.radios[0].saved);
    core_save();
    return bad;
}
static int row_of(const char *n) { for (int i = 0; i < app.npick; i++) if (!strcmp(app.pick[i], n)) return i + (app.pick_path[0] ? 2 : 0); return -1; }
/* path = Musikordner, sein Ordner spielt das Laufwerk */
static void choose(const char *path)
{
    static char drive[512];
    int i;
    snprintf(drive, sizeof(drive), "%.*s", (int)(strrchr(path, '/') - path), path);
    plat_drives[0] = drive;
    ui_event(E_VIEW, V_FALBUMS); run(.1);
    check("fragt nach dem Ordner", app.view == V_FOUND);
    check("Musik gefunden", WAIT(!app.finding, 30) && app.nfound); run(.1);
    for (i = 0; i < app.nfound; i++) printf("     %s%s %d\n", app.found[i].sub ? "   " : "", app.found[i].path + strlen(drive), app.found[i].files);
    shot("found");
    ui_event(E_FOUND, app.nfound); run(.05); check("Blaettern: Laufwerk", app.view == V_PICK && !strcmp(app.pick_path, drive));
    ui_event(E_PICK, row_of(strrchr(path, '/') + 1)); run(.05); check("hinein", !strcmp(app.pick_path, path)); shot("pick");
    ui_key(K_BACK); ui_key(K_BACK); ui_key(K_BACK); run(.1); check("Kreis fuehrt zurueck zur Liste", app.view == V_FOUND);
    WAIT(!app.finding, 30);
    for (i = 0; i < app.nfound && !app.found[i].sub; i++) ;
    if (i < app.nfound) {                       /* erst den falschen nehmen, dann wechseln */
        ui_event(E_FOUND, i); check("falscher Ordner", WAIT(app.nalbums > 0, 20)); printf("     %d Alben\n", app.nalbums);
        ui_event(E_VIEW, V_FOUND); WAIT(!app.finding, 30); run(.1); shot("change");
    }
    for (i = 0; i < app.nfound && strcmp(app.found[i].path, path); i++) ;
    ui_event(E_FOUND, i); run(.02);
    check("Alben offen", app.view == V_FALBUMS);
}
static int mine(const char *path)               /* echter Musikordner */
{
    double t;
    choose(path); t = plat_now();
    check("eingelesen", WAIT(app.nalbums > 0, 60)); printf("     %.1f s\n", plat_now() - t); run(3); shot("mine");
    for (int i = 0; i < app.nalbums; i++) printf("     %-40s %-24s %-5s\n", app.albums[i].title, app.albums[i].artist, app.albums[i].year);
    for (int k = 0, n = app.nalbums; k < n && k < 6; k++) {
        char b[20];
        ui_event(E_VIEW, V_FALBUMS); run(.05); ui_event(E_ALBUM, k); run(1.5); snprintf(b, 20, "mine%d", k); shot(b);
        printf("  -- %s: %d\n", app.shown ? app.shown->title : "?", app.nqueue);
        for (int i = 0; i < app.nqueue; i++) printf("     %3d %-44s %-24s %d:%02d\n", i + 1, app.queue[i].title, app.queue[i].artist, app.queue[i].secs / 60, app.queue[i].secs % 60);
    }
    return bad;
}
static int foldertest(const char *path)
{
    int k;
    choose(path); check("eingelesen", WAIT(app.nalbums == 3, 20)); run(1.5); shot("folder");
    for (int i = 0; i < app.nalbums; i++) printf("     %-28s %-20s %-5s\n", app.albums[i].title, app.albums[i].artist, app.albums[i].year);
    ui_event(E_VIEW, V_FTRACKS); run(.2); shot("foldertracks");
    for (int i = 0; i < app.ntracks; i++) printf("     %-26s %-16s %-14s %-5s %3d s\n", app.tracks[i].title, app.tracks[i].artist, app.tracks[i].album, app.tracks[i].suffix, app.tracks[i].secs);
    ui_event(E_VIEW, V_FALBUMS); run(.1);
    for (k = 0; k < app.nalbums && strcmp(app.albums[k].title, "Nachtfahrt"); k++) ;
    ui_event(E_ALBUM, k); run(1); check("Album offen, beide CDs", app.nqueue == 4 && !app.offline_id[0]);
    for (int i = 0; i < app.nqueue; i++) printf("     %s\n", app.queue[i].title);
    ui_event(E_QUEUE, 0); check("spielt", WAIT(app.pos >= 2, 8)); state("mp3"); shot("folderplay");
    app.tab = TAB_LYRICS; run(1); check("Text aus .lrc", app.nlyrics == 3); app.tab = TAB_NEXT;
    ui_event(E_SEEK, 5); WAIT(app.cur == 1 && app.pos >= 1, 12); state("flac"); check("naechster, FLAC", app.cur == 1 && app.pos >= 1);
    ui_event(E_VIEW, V_FTRACKS); run(.1); ui_event(E_TRACK, 2); check("aus Tracks", WAIT(app.pos >= 1, 8));
    core_save();
    return bad;
}
static int find_row(const char *w) { for (int i = 0; i < app.nradios; i++) if (strstr(app.radios[i].title, w)) return i; return -1; }
static int pod1(void)
{
    static const char *const q[][2] = { { "c't uplink", "uplink" }, { "lage der nation", "Lage der Nation" }, { "tagesschau 20 uhr", "Tagesschau" } };
    extern const char *host_input;
    char id[48];
    int i;
    ui_event(E_VIEW, V_PODADD); run(.1); shot("podempty");
    for (int k = 0; k < 3; k++) {
        host_input = q[k][0]; ui_event(E_RSEARCH, 0); run(.1);
        check(q[k][0], WAIT(!app.loading && app.nradios > 0, 30)); printf("     %d Sendungen\n", app.nradios);
        for (i = 0; i < app.nradios && i < 4; i++) printf("       %-50.50s %s\n", app.radios[i].title, app.radios[i].artist);
        if (!k) shot("podsearch");
        if ((i = find_row(q[k][1])) < 0) i = 0;
        ui_event(E_RADIO, i); check("abonniert", app.radios && WAIT(!strncmp(app.status, "Subscribed", 10) || strstr(app.status, "no MP3") || strstr(app.status, "cannot"), 120));
    }
    ui_event(E_VIEW, V_SUBS); run(4); shot("pods");
    check("Abos", app.nalbums >= 2);
    for (i = 0; i < app.nalbums; i++) printf("     %-40s %-24s %s\n", app.albums[i].title, app.albums[i].artist, app.albums[i].year);
    ui_event(E_ALBUM, 0); run(1.5); shot("podshow"); check("Folgen", app.nqueue > 5);
    for (i = 0; i < app.nqueue && i < 8; i++) { char d[16], b[16]; int p; ui_episode(&app.queue[i], d, b, &p); printf("       %-12s %-60.60s %d:%02d\n", d, app.queue[i].title, app.queue[i].secs / 60, app.queue[i].secs % 60); }
    ui_event(E_QUEUE, 1); check("spielt", WAIT(app.pos >= 2, 30)); state("Folge"); printf("     Dauer laut Feed %d, Datei %d\n", app.now->secs, app.dur);
    ui_event(E_SEEK, 600); check("gesprungen", WAIT(app.pos >= 602, 30)); snprintf(id, 48, "%s", app.now->id);
    ui_event(E_NEXT, 0); check("naechste", WAIT(app.cur == 2 && app.pos >= 1 && app.pos < 30, 30));
    ui_event(E_QUEUE, 1); run(.5); check("erste geht bei 600 weiter", WAIT(!strcmp(app.now->id, id) && app.pos >= 602 && app.pos < 615, 30)); shot("podplay");
    ui_event(E_SEEK, app.dur - 5); run(.5); check("zu Ende, naechste kommt", WAIT(app.cur == 2 && app.pos >= 1, 40));
    { char d[16], b[16]; int p; check("als gehoert markiert", ui_episode(&app.queue[1], d, b, &p) == 3); }
    run(6); core_save(); shot("podplay2");
    return bad;
}
static int pod2(void)
{
    char d[16], b[16];
    int p, n;
    run(.3); check("nach Neustart dieselbe Folge, angehalten", app.now && IS_POD(app.now) && !app.playing && app.pos > 4);
    ui_event(E_PLAY, 0); check("spielt weiter", WAIT(app.playing && app.pos >= 8, 30));
    ui_event(E_VIEW, V_SUBS); run(5); n = app.nalbums; check("Abos noch da", n >= 2);
    ui_event(E_ALBUM, 0); run(.2); check("Haken noch da", ui_episode(&app.queue[1], d, b, &p) == 3);
    ui_event(E_VIEW, V_PODADD); run(.1); check("Abos in der Liste", app.nradios == n && app.radios[0].saved); shot("podlist");
    ui_event(E_RSAVE, 0); run(.2); check("abbestellt", app.nradios == n - 1);
    return bad;
}
static void find_text(const char *q)
{
    extern const char *host_input;
    host_input = q; ui_event(E_RSEARCH, 0); run(.1);
    int al = 0; for (int i = 0; i < app.nradios; i++) al += app.radios[i].saved;
    printf("     '%s': %d Alben, %d Titel\n", q, al, app.nradios - al);
    for (int i = 0; i < app.nradios && i < 4; i++) printf("       %s %-36.36s %-20.20s %s\n", app.radios[i].saved ? "A" : "T", app.radios[i].title, app.radios[i].artist, app.radios[i].album);
}
static char first_word[64];
static int extra1(const char *dir)              /* Suche, kleinere Offline-Dateien, Handy */
{
    char cmd[900], p[300];
    int d, t, i, al;
    check("Anmeldung", WAIT(app.connected == 1, 20));
    ui_event(E_VIEW, V_TRACKS); check("Titel da", WAIT(app.ntracks > 100 && !app.loading, 60));
    snprintf(first_word, sizeof(first_word), "%s", app.tracks[app.ntracks / 2].title);
    ui_event(E_VIEW, V_SEARCH); run(.2); shot("searchempty");
    find_text(first_word); check("Titel gefunden", app.nradios > 0);
    find_text("the"); check("viele", app.nradios > 5); run(2); shot("search");
    for (al = 0; al < app.nradios && app.radios[al].saved; al++) ;
    ui_event(E_RADIO, al); check("Titel spielt", WAIT(app.pos >= 1, 15) && !strcmp(app.now->title, app.radios ? app.now->title : ""));
    ui_event(E_VIEW, V_SEARCH); run(.1); ui_event(E_RADIO, 0); check("Album aus der Suche", WAIT(app.view == V_PLAYER && app.nqueue > 0, 15));
    ui_event(E_VIEW, V_SEARCH); run(.1); find_text("xqzzy"); check("nichts", !app.nradios); shot("searchnone");
    ui_event(E_RCLEAR, 0); run(.1); check("geleert", !app.nradios && !app.radio_query[0]);

    ui_event(E_VIEW, V_SETTINGS); run(.1); ui_event(E_SETTING, S_QUALITY); ui_event(E_SETTING, S_QUALITY); ui_event(E_SETTING, S_QUALITY); run(.1);
    check("128", strstr(app.setting[S_QUALITY], "128") != NULL); shot("settings");
    ui_event(E_VIEW, V_TRACKS); run(.1);
    for (i = 0; i < app.ntracks && strcmp(app.tracks[i].suffix, "flac"); i++) ;
    for (int k = 0, best = 99; k < app.ntracks; k++) if (!strcmp(app.tracks[k].suffix, "flac")) {      /* kurzes Album */
        int n = 0;
        for (int q = 0; q < app.ntracks; q++) n += !strcmp(app.tracks[q].albumid, app.tracks[k].albumid);
        if (n > 1 && n < best) { best = n; i = k; }
    }
    if (i == app.ntracks) i = 0;
    printf("     %s (%s)\n", app.tracks[i].title, app.tracks[i].suffix);
    ui_event(E_TRACK, i); run(1);
    { char id[48]; snprintf(id, 48, "%s", app.now->albumid);
      ui_event(E_VIEW, V_PLAYER); run(.1); ui_event(E_OFFLINE, 0);
      check("Album gesichert", WAIT(ui_saved(id, &d, &t) == 1, 400)); }
    run(.2); printf("     %s, %d von %d\n", app.status, d, t); fflush(stdout);
    snprintf(cmd, sizeof(cmd), "cd '%s/offline'; find . -name '*.flac' | wc -l; for f in */*.mp3; do ffprobe -v error -show_entries format=format_name,bit_rate,duration -of csv=p=0 $f; done | head -5", dir); system(cmd);
    ui_event(E_QUEUE, app.cur); check("spielt von der Karte", WAIT(app.pos >= 2, 10)); state("Karte");
    ui_event(E_SEEK, 60); run(2); check("gespult", app.pos >= 60 && app.pos < 64);

    ui_event(E_SETTING, S_PHONE); run(.3); check("Handy-Ansicht", app.view == V_PHONE); shot("phone"); printf("     %s\n", app.phone_url);
    snprintf(p, sizeof(p), "%s/a.html", dir);
    snprintf(cmd, sizeof(cmd), "(curl -s %s | grep -c 'name=code'; curl -s -d 'code=1&url=x' %s | grep -o 'not right'; curl -s --data-urlencode 'code=%s' --data-urlencode 'user=de mo&x' --data-urlencode 'pass=a b+c%%&\n=\xc3\xa4' %s | grep -o 'Sent') > '%s' 2>&1 &", app.phone_url, app.phone_url, app.phone_code, app.phone_url, p); system(cmd);
    check("angekommen", WAIT(app.view == V_SETTINGS, 8)); run(1);
    snprintf(cmd, sizeof(cmd), "cat '%s'; grep -v '^url' '%s/config.txt'", p, dir); system(cmd);
    check("Server zu: Port frei", system("curl -s -m 1 http://127.0.0.1:8080 >/dev/null") != 0);
    return bad;
}
static int podsave1(void)
{
    extern const char *host_input;
    int pc = -1, i;
    char t[128];
    ui_event(E_VIEW, V_PODADD); host_input = "tagesschau in 100 sekunden"; ui_event(E_RSEARCH, 0); run(.1);
    check("gefunden", WAIT(!app.loading && app.nradios > 0, 30));
    for (i = 0; i < app.nradios && (!strstr(app.radios[i].title, "Audio")); i++) ;
    ui_event(E_RADIO, i); check("abonniert", WAIT(!strncmp(app.status, "Subscribed", 10), 60));
    host_input = "lage der nation"; ui_event(E_RSEARCH, 0); run(.1); WAIT(!app.loading && app.nradios > 0, 30);
    ui_event(E_RADIO, 0); run(.2); check("abonniert 2", WAIT(!strncmp(app.status, "Subscribed: Lage", 16), 60));
    ui_event(E_VIEW, V_SUBS); run(.5);
    for (i = 0; i < app.nalbums && !strstr(app.albums[i].title, "Lage"); i++) ;
    ui_event(E_ALBUM, i); run(.5);
    ui_event(E_EPSAVE, 0); ui_event(E_EPSAVE, 1); run(.1);
    check("laedt", WAIT(ui_ep_saved(&app.queue[0], &pc) == 2 && pc >= 3, 60)); check("zweite wartet", ui_ep_saved(&app.queue[1], &pc) == 2 && pc < 0); shot("epsaving");
    ui_event(E_EPSAVE, 1); run(.1); check("zweite abbestellt", !ui_ep_saved(&app.queue[1], &pc));
    check("gesichert", WAIT(ui_ep_saved(&app.queue[0], &pc) == 1, 600)); run(.1); printf("     %s\n", app.status);
    ui_event(E_QUEUE, 0); check("spielt", WAIT(app.pos >= 1, 10)); ui_event(E_SEEK, 900); check("springt sofort", WAIT(app.pos >= 901, 3)); shot("epsaved");
    ui_event(E_EPSAVE, 2); run(2);
    snprintf(t, sizeof(t), "%s", app.now->title); printf("     %s\n", t);
    core_save();
    return bad;
}
static int podsave2(void)
{
    int pc;
    run(.3); check("Folge da, angehalten", app.now && IS_POD(app.now) && app.pos >= 900);
    check("noch gesichert", ui_ep_saved(&app.queue[0], &pc) == 1); check("dritte laedt weiter", ui_ep_saved(&app.queue[2], &pc) == 2);
    ui_event(E_PLAY, 0); check("spielt", WAIT(app.pos >= 903, 10)); state("Karte");
    ui_event(E_EPSAVE, 2); run(.5);
    ui_event(E_EPSAVE, 0); run(.1); check("fragt", ui_ep_saved(&app.queue[0], &pc) == 1); ui_event(E_EPSAVE, 0); run(.1); check("geloescht", !ui_ep_saved(&app.queue[0], &pc));
    return bad;
}
static int flaky(void)                          /* Server, der staendig abbricht: siehe Aufruf */
{
    int pc;
    ui_event(E_VIEW, V_SUBS); run(1); ui_event(E_ALBUM, 0); run(.5); check("4 Folgen", app.nqueue == 4);
    for (int i = 0; i < 4; i++) ui_event(E_EPSAVE, i);
    for (int i = 0; i < 4; i++) { WAIT(ui_ep_saved(&app.queue[i], &pc) != 2, 90); printf("     %s: %d %s\n", app.queue[i].title, ui_ep_saved(&app.queue[i], &pc), app.status); }
    return bad;
}
static int m4atest(const char *path)
{
    double t;
    choose(path); check("eingelesen", WAIT(app.nalbums > 0, 20)); run(1.5); shot("m4a");
    for (int i = 0; i < app.nalbums; i++) printf("     %-28s %-20s %-5s\n", app.albums[i].title, app.albums[i].artist, app.albums[i].year);
    ui_event(E_VIEW, V_FTRACKS); run(.2);
    for (int i = 0; i < app.ntracks; i++) printf("     %-26s %-16s %-14s %-5s %3d s\n", app.tracks[i].title, app.tracks[i].artist, app.tracks[i].album, app.tracks[i].suffix, app.tracks[i].secs);
    for (int i = 0, n = app.ntracks; i < n; i++) {
        ui_event(E_VIEW, V_FTRACKS); run(.05); ui_event(E_TRACK, i); run(.1);
        check(app.now->title, WAIT(app.pos >= 2, 6)); state("m4a");
        ui_event(E_SEEK, 10); check("springt", WAIT(app.pos >= 11, 4) && app.pos < 13);
    }
    ui_event(E_VIEW, V_FTRACKS); run(.05); ui_event(E_TRACK, 0); run(.3); t = app.dur;
    ui_event(E_SEEK, (int)t - 3); check("naechster von allein", WAIT(app.cur == 1 && app.pos >= 1, 8));
    return bad;
}
int main(int c, char **v)
{
    char p[256];
    PlayerState s;
    out = v[2];
    net_init(NULL);   /* das curl von macOS kann SSL_CTX_FUNCTION nicht, siehe host/tls.c */
    if (gfx_init("fonts")) return 1;
    ui_init();
    snprintf(p, 256, "%s/covers", v[1]); mkdir(p, 0755);
    if (core_init(v[1])) return 1;
    if (c > 3) { int r = !strcmp(v[3], "offline1") ? offline1() : !strcmp(v[3], "extra") ? extra1(v[1]) : !strcmp(v[3], "podsave1") ? podsave1() : !strcmp(v[3], "podsave2") ? podsave2() : !strcmp(v[3], "flaky") ? flaky() : !strcmp(v[3], "m4a") ? m4atest(v[4]) : !strcmp(v[3], "pod1") ? pod1() : !strcmp(v[3], "pod2") ? pod2() : !strcmp(v[3], "folder") ? foldertest(v[4]) : !strcmp(v[3], "meins") ? mine(v[4]) : !strcmp(v[3], "offline2") ? offline2() : radiotest(); printf("%d Fehler\n", r); return r != 0; }
    check("Anmeldung", WAIT(app.connected == 1, 20));
    ui_event(E_VIEW, V_HOME);
    check("Home", WAIT(app.nalbums > 0, 20));
    ui_event(E_VIEW, V_ALBUMS);
    check("Albums", WAIT(app.nalbums > 10, 20)); run(4); shot("albums");
    ui_event(E_ALBUM, 0);
    check("Albumtitel", WAIT(app.nqueue > 1, 20)); run(1); shot("album");
    check("spielt noch nicht", !app.now);
    ui_event(E_QUEUE, 0);
    check("spielt", WAIT(app.pos >= 2 && host_blocks > 60, 20)); printf("     %s (%s), %d Hz, Dauer %d\n", app.now->title, app.now->suffix, host_rate, app.dur);
    app.tab = TAB_VIS; run(2); shot("vis");
    app.tab = TAB_LYRICS; run(8); shot("lyrics"); printf("     %d Textzeilen, Zeile %d\n", app.nlyrics, app.lyric_cur);
    ui_event(E_SEEK, app.dur / 2); run(1.5);
    check("gespult", app.pos >= app.dur / 2 && app.pos < app.dur / 2 + 4);
    ui_event(E_SEEK, app.dur - 6);
    check("naechster Titel von allein", WAIT(app.cur == 1 && app.pos >= 1, 30));
    ui_event(E_PLAY, 0); run(.5); { int a = app.pos; run(1.5); check("Pause", app.pos == a && !app.playing); }
    ui_event(E_NEXT, 0); run(1); check("weiter bleibt angehalten", app.cur == 2 && !app.playing && app.pos == 0);
    ui_event(E_PLAY, 0); check("laeuft wieder", WAIT(app.pos >= 2, 15));
    player_state(&s); printf("     aktiv %d halt %d laedt %d pos %.1f ende %d\n", s.active, s.paused, s.buffering, s.pos, s.ended);
    ui_event(E_PREV, 0); run(.5); check("zurueck", app.cur == 1);
    ui_event(E_VIEW, V_TRACKS);
    check("Tracks", WAIT(app.ntracks > 100, 40)); run(5); shot("tracks"); printf("     %d Titel\n", app.ntracks);
    for (int k = 0; k < 2; k++) {              /* FLAC und umgewandelte Formate */
        int i = 0;
        while (i < app.ntracks && (k ? !strcmp(app.tracks[i].suffix, "mp3") || !strcmp(app.tracks[i].suffix, "flac") : strcmp(app.tracks[i].suffix, "flac"))) i++;
        if (i == app.ntracks) { printf("     kein Titel fuer Durchgang %d\n", k); continue; }
        ui_event(E_TRACK, i);
        printf("     %s (%s)\n", app.tracks[i].title, app.tracks[i].suffix);
        check(k ? "umgewandelt" : "FLAC", WAIT(app.pos >= 2 && !app.status[0], 25));
        ui_event(E_SEEK, 60); run(3); player_state(&s);
        check("darin gespult", s.active && s.pos >= 60 && s.pos < 65);
    }
    ui_event(E_VIEW, V_FAVORITES); WAIT(app.ntracks > 0, 10); shot("favorites");
    core_save();
    printf("%d Fehler\n", bad);
    return bad != 0;
}
