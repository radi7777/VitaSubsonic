#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core.h"
#include "cover.h"
#include "local.h"
#include "offline.h"
#include "plat.h"
#include "player.h"
#include "pod.h"
#include "search.h"
#include "sub.h"
#include "vis.h"
#include "websetup.h"
#define PAGE 500
#define RESTART_AFTER 4                         /* Sekunden: danach springt "zurueck" an den Titelanfang */

typedef struct { void *p; int n; } List;        /* Album oder Track */
enum { L_HOME, L_ALBUMS, L_TRACKS, L_FAVS, L_RADIO, L_COUNT };
static const char *const list_file[L_COUNT] = { "home", "albums", "tracks", "favorites", "radio" };
static const size_t list_item[L_COUNT] = { sizeof(Album), sizeof(Album), sizeof(Track), sizeof(Track), sizeof(Track) };
static const int list_view[L_COUNT] = { V_HOME, V_ALBUMS, V_TRACKS, V_FAVORITES, V_RADIO };

static char dir[128], status[160];
static double status_until;
static Config conf;
static List list[L_COUNT], shown, queue;        /* shown: UP NEXT, queue: was gespielt wird */
static int loading[L_COUNT], shown_is_queue, qpos = -1, errors, session;
static Album shown_album;
static Track now;
static int now_ok, want_play, lyrics_for_set, scrobbled, announced, now_done;             /* now_done: Folge ist zu Ende, nicht mehr als angefangen merken */
static char lyrics_for[48], opening[48];
static Lyrics lyr;
static double last_save;
static int typing = -1;
static List saved_albums, stations, found, radios;      /* Offline; gemerkte Sender, Suchergebnis, was gezeigt wird */
static List fsongs, falbums, ftracks;           /* eigene Dateien: nach Alben geordnet, Alben, nach Titel */
static char folder[160], pick[160];             /* gewaehlter Musikordner; wo die Auswahl gerade steht */
static char scanning_dir[160];
static char (*pick_dirs)[256];
static int npick, pick_files;
static int scanning, finding;
static volatile int scanned, scan_stop;
static List spots;                              /* Ordner, in denen Musik liegt */
static List pods, prows;                        /* abonnierte Sendungen, Liste unter Add/Remove */
static char pquery[80];
static int psearching, podding;
static double pods_when = -10000;
static List results;                            /* Suche in der Musik vom Server */
static char lquery[80];
static int nalbumhits, quality;
static char ask_ep[48], phone_url[64];
static char query[80];
static double ask_until;
static char radio_title[160];
#define FRESH 600                               /* Sekunden: aelter holt sich eine Liste beim Oeffnen von selbst neu */
static double list_when[L_COUNT], folder_when = -FRESH - 1;
#define VIOLET RGB(92, 42, 146)
static double guard_until;                      /* so lange liegt starting.txt: Start noch nicht ueberstanden */
static void guard_path(char *p, size_t n) { snprintf(p, n, "%s/starting.txt", dir); }

/* ---------------------------------------------------------------- Auftraege */

enum { J_PING, J_LIST, J_ALBUM, J_LYRICS, J_SCROBBLE, J_SEARCH, J_FOLDER, J_FIND, J_PSEARCH, J_PODS };
#define RESUME (-1.)                            /* play_at: Folgen da weiter, wo man war; Musik von vorn */
typedef struct Job {
    struct Job *next;
    int type, which, session, rc, final, keep;
    char id[160], err[128];
    Track t;
    List l, l2;
    Lyrics ly;
} Job;
static Job *todo, *finished;
static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake = PTHREAD_COND_INITIALIZER;

static void append(Job **q, Job *j) { while (*q) q = &(*q)->next; j->next = NULL; *q = j; }
static Job *job_new(int type)
{
    Job *j = calloc(1, sizeof(*j));
    if (j) { j->type = type; j->session = session; }
    return j;
}
static void submit(Job *j)
{
    pthread_mutex_lock(&m);
    append(&todo, j);
    pthread_cond_signal(&wake);
    pthread_mutex_unlock(&m);
}
static void done(Job *j)
{
    pthread_mutex_lock(&m);
    append(&finished, j);
    pthread_mutex_unlock(&m);
}

static int by_title(const void *a, const void *b)
{
    const Track *x = a, *y = b;
    int r = strcasecmp(x->title, y->title);
    return r ? r : strcmp(x->id, y->id);
}
static void list_path(char *p, size_t n, const char *name, const char *ext) { snprintf(p, n, "%s/%s.%s", dir, name, ext); }

/* Listen liegen als Kopie auf der Karte, damit sie beim Start sofort dastehen. */
#define MAGIC 0x31565356u
static void list_save(const char *name, const List *l, size_t item, const int extra[2])
{
    char p[200], t[200];
    unsigned h[5] = { MAGIC, (unsigned)item, (unsigned)l->n, (unsigned)extra[0], (unsigned)extra[1] };
    FILE *f;
    int ok;
    list_path(p, sizeof(p), name, "bin"); list_path(t, sizeof(t), name, "tmp");
    if (!(f = fopen(t, "wb"))) return;
    ok = fwrite(h, sizeof(h), 1, f) == 1 && (!l->n || fwrite(l->p, item, (size_t)l->n, f) == (size_t)l->n);
    if (fclose(f) || !ok) remove(t); else plat_rename(t, p);
}
static int list_load(const char *name, List *l, size_t item, int extra[2])
{
    char p[200];
    unsigned h[5];
    FILE *f;
    list_path(p, sizeof(p), name, "bin");
    if (!(f = fopen(p, "rb"))) return -1;
    memset(l, 0, sizeof(*l));
    if (fread(h, sizeof(h), 1, f) == 1 && h[0] == MAGIC && h[1] == item && h[2] && h[2] < 200000 && (l->p = malloc(h[2] * item))) {
        if (fread(l->p, item, h[2], f) == h[2]) { l->n = (int)h[2]; extra[0] = (int)h[3]; extra[1] = (int)h[4]; }
        else { free(l->p); l->p = NULL; }
    }
    fclose(f);
    return l->n ? 0 : -1;
}

static void load_list(CURL *c, Job *j)
{
    static const int none[2];
    int n = 0, off = 0;
    char *const e = j->err;
    const size_t es = sizeof(j->err), item = list_item[j->which];

    for (;; off += PAGE) {
        if (j->which == L_HOME) n = sub_albums(c, "frequent", 0, 10, (Album **)&j->l.p, &j->l.n, e, es);
        else if (j->which == L_ALBUMS) n = sub_albums(c, "alphabeticalByName", off, PAGE, (Album **)&j->l.p, &j->l.n, e, es);
        else if (j->which == L_TRACKS) n = sub_songs(c, off, PAGE, (Track **)&j->l.p, &j->l.n, e, es);
        else if (j->which == L_RADIO) n = sub_radios(c, (Track **)&j->l.p, &j->l.n, e, es);
        else n = sub_starred(c, (Track **)&j->l.p, &j->l.n, e, es);
        if (n < 0) { j->rc = -1; break; }
        if (j->which == L_HOME || j->which == L_FAVS || j->which == L_RADIO || n < PAGE) break;
        if (!j->keep) {                         /* Zwischenstand zeigen */
            Job *part = malloc(sizeof(*part));
            if (part) {
                *part = *j;
                part->l.p = malloc((size_t)j->l.n * item);
                if (part->l.p) {
                    memcpy(part->l.p, j->l.p, (size_t)j->l.n * item);
                    if (j->which == L_TRACKS) qsort(part->l.p, (size_t)j->l.n, item, by_title);
                    done(part);
                } else free(part);
            }
        }
    }
    if (!j->rc) {
        if (j->which == L_TRACKS && j->l.n) qsort(j->l.p, (size_t)j->l.n, item, by_title);
        if (j->session == session) list_save(list_file[j->which], &j->l, item, none);
    }
    j->final = 1;
}

static void *worker(void *arg)
{
    CURL *c = curl_easy_init();
    (void)arg;
    for (;;) {
        Job *j;
        pthread_mutex_lock(&m);
        while (!todo) pthread_cond_wait(&wake, &m);
        j = todo; todo = j->next;
        for (Job **q = &todo, *k; (k = *q); q = &k->next)        /* ein Album oeffnen geht vor Listen */
            if (j->type == J_LIST && k->type != J_LIST) { *q = k->next; j->next = todo; todo = j; j = k; break; }
        pthread_mutex_unlock(&m);
        switch (j->type) {
        case J_PING: j->rc = sub_ping(c, j->err, sizeof(j->err)); break;
        case J_LIST: load_list(c, j); break;
        case J_ALBUM: j->rc = sub_album_songs(c, j->id, (Track **)&j->l.p, &j->l.n, j->err, sizeof(j->err)) < 0; break;
        case J_LYRICS: j->rc = IS_FILE(&j->t) ? local_lyrics(&j->t, &j->ly) && sub_lyrics(c, &j->t, &j->ly) : offline_lyrics(&j->t, &j->ly) ? sub_lyrics(c, &j->t, &j->ly) : 0; break;
        case J_SEARCH: j->rc = sub_radio_search(c, j->id, (Track **)&j->l.p, &j->l.n, j->err, sizeof(j->err)) < 0; break;
        case J_PSEARCH: j->rc = pod_search(c, j->id, j->err, sizeof(j->err)); break;
        case J_SCROBBLE: sub_scrobble(c, j->id, j->which); break;
        }
        done(j);
    }
    return NULL;
}

/* ---------------------------------------------------------------- Einstellungen */

static void say(const char *s)
{
    snprintf(status, sizeof(status), "%s", s);
    status_until = plat_now() + 5;
}
static void conf_load(void)
{
    char p[200], l[300];
    FILE *f;
    snprintf(p, sizeof(p), "%s/config.txt", dir);
    if (!(f = fopen(p, "r"))) {                 /* beim Ersetzen unterbrochen */
        snprintf(p, sizeof(p), "%s/config.tmp", dir);
        if (!(f = fopen(p, "r"))) return;
    }
    while (fgets(l, sizeof(l), f)) {
        char *v = strchr(l, '=');
        if (!v) continue;
        *v++ = 0;
        v[strcspn(v, "\r\n")] = 0;
        if (!strcmp(l, "url")) snprintf(conf.url, sizeof(conf.url), "%s", v);
        if (!strcmp(l, "user")) snprintf(conf.user, sizeof(conf.user), "%s", v);
        if (!strcmp(l, "password")) snprintf(conf.pass, sizeof(conf.pass), "%s", v);
        if (!strcmp(l, "folder") && v[0]) snprintf(folder, sizeof(folder), "%s", v);
        if (!strcmp(l, "quality")) quality = atoi(v) < 64 || atoi(v) > 320 ? 0 : atoi(v);
        if (!strcmp(l, "volume")) app.volume = atoi(v) < 0 ? 0 : atoi(v) > 100 ? 100 : atoi(v);
    }
    fclose(f);
}
static void conf_save(void)
{
    char p[200], t[200];
    FILE *f;
    snprintf(p, sizeof(p), "%s/config.txt", dir); snprintf(t, sizeof(t), "%s/config.tmp", dir);
    if (!(f = fopen(t, "w"))) return;
    fprintf(f, "url=%s\nuser=%s\npassword=%s\nfolder=%s\nquality=%d\nvolume=%d\n", conf.url, conf.user, conf.pass, folder, quality, app.volume);
    if (!fclose(f)) plat_rename(t, p);
}

static void request(int which)
{
    Job *j;
    if (loading[which] || !conf.url[0] || !(j = job_new(J_LIST))) return;
    j->which = which; j->keep = list[which].n > 0;
    loading[which] = 1; list_when[which] = plat_now();
    submit(j);
}
static void connect_server(void)
{
    Job *j;
    if (!conf.url[0] || !conf.user[0]) { say("Please enter server and user"); return; }
    sub_setup(&conf);
    cover_retry();
    app.connected = 2;
    if ((j = job_new(J_PING))) submit(j);
}

static void library_search(void)
{
    Track *t;
    const int n = search_lists(lquery, list[L_ALBUMS].p, list[L_ALBUMS].n, list[L_TRACKS].p, list[L_TRACKS].n, &t, &nalbumhits);
    free(results.p);
    results.p = t; results.n = n;
}

/* ---------------------------------------------------------------- Radio */

static int station_at(const char *url)
{
    const Track *t = stations.p;
    for (int i = 0; i < stations.n; i++) if (!strcmp(t[i].url, url)) return i;
    return -1;
}
static void radios_update(void)                 /* gemerkte zuerst, dann die vom Server; oder das Suchergebnis */
{
    const List *a = query[0] ? &found : &stations, *b = query[0] ? NULL : &list[L_RADIO];
    Track *t = malloc((size_t)(a->n + (b ? b->n : 0) + 1) * sizeof(*t));
    int n = 0;
    if (!t) return;
    for (int i = 0; i < a->n; i++) { t[n] = ((Track *)a->p)[i]; t[n].saved = station_at(t[n].url) >= 0; n++; }
    for (int i = 0; b && i < b->n; i++) if (station_at(((Track *)b->p)[i].url) < 0) { t[n] = ((Track *)b->p)[i]; t[n++].saved = 0; }
    free(radios.p);
    radios.p = t; radios.n = n;
}
static void station_toggle(int i)
{
    static const int none[2];
    Track t, *p;
    int k;
    if (i < 0 || i >= radios.n) return;
    t = ((Track *)radios.p)[i];
    k = station_at(t.url);
    p = stations.p;
    if (k >= 0) { memmove(p + k, p + k + 1, (size_t)(stations.n - k - 1) * sizeof(*p)); stations.n--; }
    else {
        if (!(p = realloc(p, (size_t)(stations.n + 1) * sizeof(*p)))) return;
        stations.p = p; t.saved = 1; p[stations.n++] = t;
    }
    list_save("stations", &stations, sizeof(Track), none);
    say(k >= 0 ? "Station removed" : "Station saved");
    radios_update();
}
static void search(void)
{
    Job *j;
    free(found.p); found = (List){ 0 };
    radios_update();
    if (!query[0] || !(j = job_new(J_SEARCH))) return;
    snprintf(j->id, sizeof(j->id), "%s", query);
    app.searching = 1;
    submit(j);
}

/* ---------------------------------------------------------------- eigene Dateien */

static void folder_update(void)
{
    local_set(fsongs.p, fsongs.n);
    free(ftracks.p); ftracks = (List){ 0 };
    if (fsongs.n && (ftracks.p = malloc((size_t)fsongs.n * sizeof(Track)))) {
        memcpy(ftracks.p, fsongs.p, (size_t)fsongs.n * sizeof(Track));
        ftracks.n = fsongs.n;
        qsort(ftracks.p, (size_t)ftracks.n, sizeof(Track), by_title);
    }
}
static void *folder_thread(void *a)             /* eigener Faden: viele Dateien dauern, der Server soll nicht warten */
{
    Job *j = a;
    j->rc = local_scan(j->id, (Album **)&j->l.p, &j->l.n, (Track **)&j->l2.p, &j->l2.n, &scanned, &scan_stop);
    done(j);
    return NULL;
}
static int own_thread(void *(*f)(void *), Job *j)
{
    pthread_t t;
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 512 * 1024);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    if (!pthread_create(&t, &a, f, j)) return 0;
    free(j);
    return -1;
}
static void *find_thread(void *a)
{
    Job *j = a;
    local_find((Found **)&j->l.p, &j->l.n);
    done(j);
    return NULL;
}
static void folder_choose(void)                 /* Liste der Fundorte zeigen und neu suchen */
{
    Job *j;
    app.view = V_FOUND;
    ui_pick_top();
    if (!finding && (j = job_new(J_FIND)) && !own_thread(find_thread, j)) finding = 1;
}
static void folder_scan(void)
{
    Job *j;
    if (scanning) scan_stop = strcmp(scanning_dir, folder) != 0;         /* falscher Ordner: abbrechen, finish faengt neu an */
    if (scanning || !(j = job_new(J_FOLDER))) return;
    snprintf(j->id, sizeof(j->id), "%s", folder);
    memcpy(scanning_dir, folder, sizeof(scanning_dir));
    scanned = scan_stop = 0; folder_when = plat_now();
    if (!own_thread(folder_thread, j)) scanning = 1;
}

static int pick_show(const char *path)          /* Ordnerwahl an dieser Stelle */
{
    char (*l)[256], p[160];
    int n, files;
    if (strlen(path) >= sizeof(p)) { say("Path is too long"); return -1; }
    snprintf(p, sizeof(p), "%s", path);
    if (local_dirs(p, &l, &n, &files)) { say("This folder cannot be opened"); return -1; }
    free(pick_dirs);
    pick_dirs = l; npick = n; pick_files = files;
    memcpy(pick, p, sizeof(pick));
    app.view = V_PICK;
    ui_pick_top();
    return 0;
}
static void pick_open(void)
{
    if (pick_show(plat_drives[0])) pick_show("");
}
static void pick_use(void)                      /* pick ist es */
{
    if (strcmp(folder, pick)) {                 /* die alte Liste gilt nicht mehr */
        char p[200];
        free(fsongs.p); free(falbums.p); fsongs = falbums = (List){ 0 };
        folder_update();
        list_path(p, sizeof(p), "folder", "bin"); remove(p);
        list_path(p, sizeof(p), "folderalbums", "bin"); remove(p);
        memcpy(folder, pick, sizeof(folder));
        conf_save();
    }
    app.view = V_FALBUMS;
    folder_scan();
}

/* ---------------------------------------------------------------- Podcasts */

static void prows_update(void)
{
    free(prows.p);
    pod_rows(pquery, (Track **)&prows.p, &prows.n);
}
static void psearch(void)
{
    Job *j;
    prows_update();
    psearching = 0;
    if (!pquery[0] || !(j = job_new(J_PSEARCH))) return;
    snprintf(j->id, sizeof(j->id), "%s", pquery);
    psearching = 1;
    submit(j);
}
static void *pods_thread(void *a)               /* Feeds sind bis 8 MB gross: eigener Faden */
{
    CURL *c = curl_easy_init();
    if (c) pod_work(c);
    curl_easy_cleanup(c);
    done(a);
    return NULL;
}
static void pods_tick(void)
{
    Album *a;
    char b[160];
    int n;
    Job *j;
    if (!podding && pod_due() && (j = job_new(J_PODS)) && !own_thread(pods_thread, j)) podding = 1;
    if (pod_message(b, sizeof(b))) say(b);
    if (pod_albums(&a, &n)) {
        free(pods.p); pods.p = a; pods.n = n;
        prows_update();
        if (!shown_is_queue && !strncmp(shown_album.id, "pc-", 3)) {             /* die offene Sendung hat neue Folgen */
            Track *t;
            if (!pod_tracks(shown_album.id, &t, &n)) { free(shown.p); shown.p = t; shown.n = n; }
        }
    }
}

static void login_changed(int server)           /* server: anderer Server oder Benutzer, alte Listen gelten nicht mehr */
{
    app.connected = 0;
    conf_save();
    if (!server) return;
    session++;
    for (int i = 0; i < L_COUNT; i++) {
        char p[200];
        free(list[i].p); list[i] = (List){ 0 }; loading[i] = 0;
        list_path(p, sizeof(p), list_file[i], "bin"); remove(p);
    }
    radios_update();
    library_search();
}
static void phone_tick(void)
{
    Config c;
    if (app.view != V_PHONE) { if (phone_url[0]) { web_stop(); phone_url[0] = 0; } return; }
    if (web_poll(&c)) {
        const int server = (c.url[0] && strcmp(c.url, conf.url)) || (c.user[0] && strcmp(c.user, conf.user));
        if (c.url[0]) memcpy(conf.url, c.url, sizeof(conf.url));
        if (c.user[0]) memcpy(conf.user, c.user, sizeof(conf.user));
        if (c.pass[0]) memcpy(conf.pass, c.pass, sizeof(conf.pass));
        memset(&c, 0, sizeof(c));
        login_changed(server);
        app.view = V_SETTINGS;
        connect_server();
    }
}
static void phone_open(void)
{
    char ip[40];
    plat_ip(ip, sizeof(ip));
    if (!ip[0] || web_start()) { say(ip[0] ? "This does not work right now - please restart the app" : "The Vita is not in a Wi-Fi"); return; }
    snprintf(phone_url, sizeof(phone_url), "http://%s:%d", ip, WEB_PORT);
    app.view = V_PHONE;
}

static void typing_tick(void)
{
    char b[200], *dst[] = { [S_URL] = conf.url, [S_USER] = conf.user, [S_PASS] = conf.pass, [S_COUNT] = query, [S_COUNT + 1] = pquery, [S_COUNT + 2] = lquery };
    const size_t size[] = { [S_URL] = sizeof(conf.url), [S_USER] = sizeof(conf.user), [S_PASS] = sizeof(conf.pass),
        [S_COUNT] = sizeof(query), [S_COUNT + 1] = sizeof(pquery), [S_COUNT + 2] = sizeof(lquery) };
    int r;
    if (typing < 0) return;
    r = plat_input_poll(b, sizeof(b));
    if (!r) return;
    if (r > 0) {
        char *s = b, *e;
        if (typing != S_PASS) {                 /* verirrte Leerzeichen */
            while (*s == ' ') s++;
            for (e = s + strlen(s); e > s && e[-1] == ' '; ) *--e = 0;
        }
        if (strcmp(dst[typing], s)) {
            snprintf(dst[typing], size[typing], "%s", s);
            if (typing == S_COUNT + 2) { typing = -1; ui_radio_top(); library_search(); return; }
            if (typing == S_COUNT + 1) { typing = -1; ui_radio_top(); psearch(); return; }
            if (typing == S_COUNT) { typing = -1; ui_radio_top(); search(); return; }
            login_changed(typing != S_PASS);
        }
    }
    typing = -1;
}
int core_typing(void) { return typing >= 0; }

/* ---------------------------------------------------------------- Wiedergabe */

static void feed(void)                          /* den Titel danach anmelden */
{
    const Track *t = queue.p;
    if (qpos >= 0 && qpos + 1 < queue.n && !IS_POD(&now)) player_next(&t[qpos + 1], qpos + 1);
    else player_next(NULL, 0);
}
static void set_now(int i)
{
    qpos = i;
    now = ((Track *)queue.p)[i];
    now_ok = 1;
    scrobbled = announced = now_done = 0;
    last_save = 0;                              /* bald sichern */
}
static void play_at(int i, double from, int paused)
{
    if (i < 0 || i >= queue.n) return;
    if (now_ok && IS_POD(&now) && want_play) pod_note(&now, app.pos, app.dur, 0);
    set_now(i);
    if (from == RESUME) from = IS_POD(&now) ? pod_resume(&now) : 0;
    app.pos = (int)from;
    want_play = !paused;
    if (IS_RADIO(&now)) {                           /* Radio: kein Vorladen, kein Anhalten im Strom */
        app.pos = app.dur = 0;
        if (paused) player_stop(); else player_play(&now, i, 0, 0);
        return;
    }
    player_play(&now, i, from, paused);
    feed();
}
static int copy_list(List *d, const Track *s, int n)
{
    void *p = n ? malloc((size_t)n * sizeof(Track)) : NULL;
    if (n && !p) return -1;
    if (n) memcpy(p, s, (size_t)n * sizeof(Track));
    free(d->p);
    d->p = p; d->n = n;
    return 0;
}
static void show_queue(void)
{
    shown_is_queue = 1;
    free(shown.p); shown = (List){ 0 };
    ui_list_reset();
}
static void start_from(const Track *t, int n, int i)
{
    if (i < 0 || i >= n || copy_list(&queue, t, n)) return;
    show_queue();
    errors = 0;
    play_at(i, RESUME, 0);
}

void core_save(void)
{
    if (now_ok && !now_done && IS_POD(&now)) pod_note(&now, app.pos, app.dur, 0);
    const int x[2] = { qpos, app.pos };
    if (queue.n && qpos >= 0) list_save("queue", &queue, sizeof(Track), x);
}

static void open_album(const Album *a)
{
    Job *j;
    shown_album = *a;
    snprintf(opening, sizeof(opening), "%s", shown_album.id);
    shown_is_queue = 0;
    free(shown.p); shown = (List){ 0 };
    app.view = V_PLAYER; app.tab = TAB_NEXT;
    ui_list_reset();
    if (!strncmp(opening, "pc-", 3)) {
        opening[0] = 0;
        if (pod_tracks(shown_album.id, (Track **)&shown.p, &shown.n)) pod_stale(shown_album.id);
        return;
    }
    if (!strncmp(opening, "lo-", 3)) {
        const Track *f = fsongs.p;
        int k = 0, n = 0;
        opening[0] = 0;
        while (k < fsongs.n && strcmp(f[k].albumid, shown_album.id)) k++;
        while (k + n < fsongs.n && !strcmp(f[k + n].albumid, shown_album.id)) n++;
        copy_list(&shown, f + k, n);
        return;
    }
    if (!offline_tracks(opening, (Track **)&shown.p, &shown.n)) { opening[0] = 0; return; }
    if (!(j = job_new(J_ALBUM))) return;
    memcpy(j->id, opening, sizeof(opening));
    submit(j);
}
static void keep_episode(const Track *t)        /* auf die Karte, abbrechen, oder nach Rueckfrage loeschen */
{
    int pc;
    const int st = ui_ep_saved(t, &pc);
    if (st == 1 && (strcmp(ask_ep, t->id) || plat_now() > ask_until)) {
        memcpy(ask_ep, t->id, sizeof(ask_ep)); ask_until = plat_now() + 4;
        say("Tap again to remove it from the memory card");
        return;
    }
    ask_until = 0;
    pod_keep(t);
    say(st == 1 ? "Removed from the memory card" : st == 2 ? "Download cancelled" : "Episode will be saved on the memory card");
}

void ui_event(int e, int a)
{
    const double t = plat_now();
    switch (e) {
    case E_VIEW:
        if ((a == V_FALBUMS || a == V_FTRACKS) && !folder[0]) a = V_FOUND;
        if (a == V_FOUND) { folder_choose(); break; }
        app.view = a;
        if ((a == V_FALBUMS || a == V_FTRACKS) && (!fsongs.n || t - folder_when > FRESH)) folder_scan();
        if (a == V_SUBS && t - pods_when > FRESH) { pods_when = t; pod_stale(NULL); }
        if (a == V_PODADD) prows_update();
        if (a == V_SEARCH) {                    /* Album- und Titelliste muessen da und frisch sein */
            if (!app.connected) connect_server();
            else for (int i = L_ALBUMS; i <= L_TRACKS; i++) if (!list[i].n || t - list_when[i] > FRESH) request(i);
            break;
        }
        if (a == V_PLAYER && now_ok && !shown_is_queue) show_queue();
        for (int i = 0; i < L_COUNT; i++) if (list_view[i] == a) {
            if (!app.connected && i != L_RADIO) { connect_server(); break; }         /* noch keine Verbindung: gleich versuchen */
            if (!list[i].n || i == L_FAVS || i == L_RADIO || t - list_when[i] > FRESH) request(i);
        }
        break;
    case E_ALBUM: if (a >= 0 && a < app.nalbums) open_album(&app.albums[a]); break;
    case E_TRACK: start_from(app.tracks, app.ntracks, a); break;
    case E_QUEUE:
        if (shown_is_queue) { errors = 0; play_at(a, RESUME, 0); }
        else start_from(shown.p, shown.n, a);
        break;
    case E_PLAY: {
        PlayerState s;
        player_state(&s);
        if (!now_ok || (!s.active && !shown_is_queue && shown.n)) { if (shown.n) start_from(shown.p, shown.n, 0); break; }
        errors = 0;
        if (!s.active) { play_at(qpos, RESUME, 0); break; }
        if (IS_RADIO(&now)) { want_play = 0; player_stop(); break; }
        want_play = !want_play;
        player_pause(!want_play);
        if (!want_play) core_save();
        break;
    }
    case E_PREV:
        if (now_ok && IS_RADIO(&now)) play_at(qpos ? qpos - 1 : queue.n - 1, 0, 0);
        else if (now_ok) play_at(app.pos > RESTART_AFTER || !qpos ? qpos : qpos - 1, app.pos > RESTART_AFTER || !qpos ? 0 : RESUME, !want_play);
        break;
    case E_NEXT: if (now_ok && IS_RADIO(&now)) play_at((qpos + 1) % queue.n, 0, 0); else if (now_ok && qpos + 1 < queue.n) play_at(qpos + 1, RESUME, !want_play); break;
    case E_OFFLINE: {
        char id[48];
        int st;
        if (!app.offline_id || !app.offline_id[0]) break;
        snprintf(id, sizeof(id), "%s", app.offline_id);
        st = ui_saved(id, NULL, NULL);
        if (!st) { offline_add(id); say("Album will be saved on the memory card"); }
        else if (st == 1 && plat_now() > ask_until) ask_until = plat_now() + 4;       /* erst fragen */
        else { offline_remove(id); ask_until = 0; say(st == 1 ? "Removed from the memory card" : "Download cancelled"); }
        break;
    }
    case E_PICK:                                /* 0 = diesen nehmen, 1 = hoeher, dann die Unterordner; bei den Laufwerken nur diese */
        if (pick[0] && a == 0) { pick_use(); break; }
        if (pick[0] && a == 1) { ui_event(E_PICKUP, 0); break; }
        if (pick[0]) a -= 2;
        if (a >= 0 && a < npick) { char p[420]; local_join(p, sizeof(p), pick, pick_dirs[a]); pick_show(p); }
        break;
    case E_FOUND:                               /* Fundort nehmen; die letzte Zeile blaettert durch alle Ordner */
        if (a >= 0 && a < spots.n) { snprintf(pick, sizeof(pick), "%s", ((Found *)spots.p)[a].path); pick_use(); }
        else if (a == spots.n) pick_open();
        break;
    case E_PICKUP:
        if (!pick[0]) folder_choose();
        else { char p[160]; memcpy(p, pick, sizeof(p)); local_up(p); pick_show(p); }
        break;
    case E_EPSAVE: if (a >= 0 && a < app.nqueue && IS_POD(&app.queue[a])) keep_episode(&app.queue[a]); break;
    case E_RADIO:
        if (app.view == V_SEARCH) {             /* erst die Alben, dann die Titel */
            const Track *r = results.p;
            if (a >= nalbumhits) start_from(r + nalbumhits, results.n - nalbumhits, a - nalbumhits);
            else if (a >= 0 && a < results.n) {
                Album x = { 0 };
                memcpy(x.id, r[a].id, sizeof(x.id)); memcpy(x.title, r[a].title, sizeof(x.title) - 1);
                memcpy(x.artist, r[a].artist, sizeof(x.artist)); memcpy(x.year, r[a].year, sizeof(x.year));
                open_album(&x);
            }
            break;
        }
        if (app.view == V_PODADD) {             /* abonniert: aufschlagen, sonst abonnieren */
            if (a < 0 || a >= prows.n) break;
            if (((Track *)prows.p)[a].saved) {
                char id[52];
                snprintf(id, sizeof(id), "pc-%.40s", ((Track *)prows.p)[a].id);
                app.albums = pods.p; app.nalbums = pods.n;
                for (int i = 0; i < pods.n; i++) if (!strcmp(((Album *)pods.p)[i].id, id)) { ui_event(E_ALBUM, i); break; }
            } else ui_event(E_RSAVE, a);
            break;
        }
        start_from(radios.p, radios.n, a); break;
    case E_RSAVE:
        if (app.view == V_SEARCH) break;
        if (app.view == V_PODADD) {
            char id[48];
            if (a < 0 || a >= prows.n) break;
            memcpy(id, ((Track *)prows.p)[a].id, sizeof(id));
            say(pod_toggle(id) ? "Subscribing ..." : "Unsubscribed");
            prows_update();
            break;
        }
        station_toggle(a); break;
    case E_RCLEAR:
        if (app.view == V_SEARCH) { lquery[0] = 0; ui_radio_top(); library_search(); break; }
        if (app.view == V_PODADD) { pquery[0] = 0; ui_radio_top(); psearch(); break; }
        query[0] = 0; app.searching = 0; ui_radio_top(); search(); break;
    case E_RSEARCH:
        if (app.view == V_SEARCH) { if (typing < 0 && !plat_input_open("Search your music", lquery, 60, TI_TEXT)) typing = S_COUNT + 2; break; }
        if (app.view == V_PODADD) { if (typing < 0 && !plat_input_open("Search podcasts", pquery, 60, TI_TEXT)) typing = S_COUNT + 1; break; }
        if (typing < 0 && !plat_input_open("Search radio stations", query, 60, TI_TEXT)) typing = S_COUNT;
        break;
    case E_SEEK: if (now_ok && !IS_RADIO(&now)) player_seek(a); break;
    case E_VOLUME: app.volume = a; plat_audio_volume(a); break;
    case E_SETTING:
        if (a == S_CONNECT) connect_server();
        else if (a == S_FOLDER) folder_choose();
        else if (a == S_PHONE) phone_open();
        else if (a == S_QUALITY) { quality = !quality ? 256 : quality > 192 ? 192 : quality > 128 ? 128 : 0; offline_quality(quality); conf_save(); }
        else if (typing < 0) {
            static const char *const title[] = { "Server address", "User", "Password" };
            const char *v[] = { conf.url, conf.user, conf.pass };
            if (!plat_input_open(title[a], v[a], a == S_URL ? 150 : a == S_USER ? 60 : 90,
                                 a == S_URL ? TI_URL : a == S_PASS ? TI_PASSWORD : TI_TEXT)) typing = a;
        }
        break;
    }
}

/* ---------------------------------------------------------------- jedes Bild */

static void finish(Job *j)
{
    if (j->type == J_PODS) { podding = 0; cover_retry(); free(j); return; }
    if (j->type == J_FIND) { finding = 0; free(spots.p); spots = j->l; free(j); return; }
    if (j->type == J_FOLDER) {
        static const int none[2];
        char b[160];
        scanning = 0;
        if (strcmp(j->id, folder)) folder_scan();                /* inzwischen einen anderen gewaehlt */
        else if (j->rc) { snprintf(b, sizeof(b), "Cannot read %.100s", folder); say(b); }
        else {
            int same = fsongs.n && fsongs.n == j->l2.n && !memcmp(fsongs.p, j->l2.p, (size_t)fsongs.n * sizeof(Track));
            free(fsongs.p); free(falbums.p);
            fsongs = j->l2; falbums = j->l; j->l.p = j->l2.p = NULL;
            folder_update();
            list_save("folder", &fsongs, sizeof(Track), none); list_save("folderalbums", &falbums, sizeof(Album), none);
            cover_retry();
            if (fsongs.n) snprintf(b, sizeof(b), "%d track%s in %d album%s", fsongs.n, fsongs.n == 1 ? "" : "s", falbums.n, falbums.n == 1 ? "" : "s");
            else snprintf(b, sizeof(b), "No music files in %.90s", folder);
            if (!same) say(b);
        }
        free(j->l.p); free(j->l2.p); free(j);
        return;
    }
    if (j->session != session) { free(j->l.p); lyrics_free(&j->ly); free(j); return; }
    switch (j->type) {
    case J_PING:
        app.connected = !j->rc;
        if (j->rc) { say(saved_albums.n ? "No connection - your saved albums are under Offline" : j->err); break; }
        say("Connected");
        request(L_HOME); request(L_ALBUMS);
        if (!list[L_TRACKS].n) request(L_TRACKS);
        break;
    case J_LIST:
        if (j->final) loading[j->which] = 0;
        if (j->rc) { say(j->err); break; }
        if (j->which == L_ALBUMS && j->final && list[L_TRACKS].n && (j->l.n != list[L_ALBUMS].n || memcmp(j->l.p, list[L_ALBUMS].p, (size_t)j->l.n * sizeof(Album))))
            request(L_TRACKS);                  /* es gibt Neues auf dem Server */
        free(list[j->which].p);
        list[j->which] = j->l; j->l.p = NULL;
        if (j->which == L_RADIO) radios_update();
        if ((j->which == L_ALBUMS || j->which == L_TRACKS) && lquery[0]) library_search();
        break;
    case J_PSEARCH:
        if (strcmp(j->id, pquery)) break;
        psearching = 0;
        if (j->rc) { say(j->err); break; }
        prows_update();
        break;
    case J_SEARCH:
        if (strcmp(j->id, query)) break;
        app.searching = 0;
        if (j->rc) { say(j->err); break; }
        free(found.p); found = j->l; j->l.p = NULL;
        radios_update();
        break;
    case J_ALBUM:
        if (strcmp(j->id, opening) || shown_is_queue) break;
        opening[0] = 0;
        if (j->rc) { say(j->err); break; }
        free(shown.p);
        shown = j->l; j->l.p = NULL;
        break;
    case J_LYRICS:
        if (strcmp(j->t.id, lyrics_for)) break;
        lyrics_free(&lyr);
        lyr = j->ly; memset(&j->ly, 0, sizeof(j->ly));
        lyrics_for_set = j->rc ? 3 : 2;
        ui_list_reset();
        break;
    }
    free(j->l.p); lyrics_free(&j->ly); free(j);
}

static void player_tick(double t)
{
    static int paused_vol = -1;
    PlayerState s;
    player_state(&s);
    if (!now_ok) return;
    if (s.active && s.tag != qpos && s.tag < queue.n) { set_now(s.tag); feed(); }
    if (s.ended) {
        if (s.error[0]) {
            char b[160];
            snprintf(b, sizeof(b), "%.50s: %s", now.title, s.error);
            say(b);
            if (!IS_RADIO(&now) && ++errors < 3 && qpos + 1 < queue.n) play_at(qpos + 1, 0, !want_play);
            else { want_play = 0; player_stop(); app.pos = 0; }
        } else {
            int i = qpos + 1;
            const int pod = IS_POD(&now);
            if (pod) {                          /* gehoert; weiter mit der naechsten, die es noch nicht ist */
                char x[16], y[16];
                int p;
                pod_note(&now, 0, app.dur, 1);
                while (i < queue.n && ui_episode(&((Track *)queue.p)[i], x, y, &p) == 3) i++;
            }
            want_play = 0;                      /* der Stand ist schon notiert */
            if (pod && i < queue.n) play_at(i, RESUME, 0);
            else { player_stop(); app.pos = 0; if (pod) now_done = 1; }
        }
        return;
    }
    snprintf(radio_title, sizeof(radio_title), "%s", IS_RADIO(&now) ? s.title : "");
    if (s.active) { app.pos = (int)s.pos; app.dur = IS_RADIO(&now) ? 0 : s.dur > 0 ? (int)(s.dur + .5) : now.secs; }
    app.buffering = s.buffering;
    if (s.active && want_play && s.pos > 1 && !IS_RADIO(&now)) errors = 0;
    if (s.active && want_play && s.pos > 1 && !now.url[0]) {      /* nur Titel vom Server */
        Job *j;
        if (!announced && (j = job_new(J_SCROBBLE))) { announced = 1; memcpy(j->id, now.id, sizeof(j->id)); submit(j); }
        if (!scrobbled && (s.pos > 240 || s.pos > app.dur / 2.) && (j = job_new(J_SCROBBLE))) {
            scrobbled = 1; j->which = 1; memcpy(j->id, now.id, sizeof(j->id)); submit(j);
        }
    }
    if (want_play && t - last_save > 15) { last_save = t; core_save(); }
    if (paused_vol != app.volume) {             /* Lautstaerke sichern, wenn der Finger weg ist */
        static double since; static int v = -1;
        if (v != app.volume) { v = app.volume; since = t; }
        else if (t - since > 2) { if (paused_vol >= 0) conf_save(); paused_vol = v; }
    }
}

static Color blend(Color a, Color b, float f)
{
    Color r = 0xFF000000u;
    for (int i = 0; i < 24; i += 8) {
        float x = a >> i & 255, y = b >> i & 255, d = (y - x) * f;
        int v = (int)(x + (d > 0 && d < 1 && y > x ? 1 : d < 0 && d > -1 && y < x ? -1 : d));
        r |= (Color)v << i;
    }
    return r;
}

void core_tick(void)
{
    double t = plat_now();
    Job *j;
    const Album *al = NULL;
    const List *wall;
    char b[160];
    Album *off;
    int noff;
    Color c;

    for (;;) {
        pthread_mutex_lock(&m);
        j = finished;
        if (j) finished = j->next;
        pthread_mutex_unlock(&m);
        if (!j) break;
        finish(j);
    }
    if (guard_until && t > guard_until) { char p[200]; guard_path(p, sizeof(p)); remove(p); guard_until = 0; }
    typing_tick();
    phone_tick();
    player_tick(t);
    pods_tick();
    if (offline_albums(&off, &noff)) { free(saved_albums.p); saved_albums.p = off; saved_albums.n = noff; }
    if (offline_message(b, sizeof(b))) say(b);

    /* was die Oberflaeche zeigt */
    app.scanned = scanning ? scanned : 0;
    wall = app.view == V_FALBUMS ? &falbums : app.view == V_SUBS ? &pods : app.view == V_OFFLINE ? &saved_albums : &list[app.view == V_HOME ? L_HOME : L_ALBUMS];
    app.albums = wall->p; app.nalbums = wall->n;
    app.radios = radios.p; app.nradios = radios.n; app.radio_query = query; app.radio_title = radio_title;
    if (app.view == V_PODADD) { app.radios = prows.p; app.nradios = prows.n; app.radio_query = pquery; }
    if (app.view == V_SEARCH) { app.radios = results.p; app.nradios = results.n; app.radio_query = lquery; }
    wall = app.view == V_FTRACKS ? &ftracks : &list[app.view == V_FAVORITES ? L_FAVS : L_TRACKS];
    app.tracks = wall->p; app.ntracks = wall->n;
    app.queue = shown_is_queue ? queue.p : shown.p;
    app.nqueue = shown_is_queue ? queue.n : shown.n;
    app.cur = -1;
    if (now_ok && shown_is_queue) app.cur = qpos;
    else if (now_ok) for (int i = 0; i < app.nqueue; i++) if (!strcmp(app.queue[i].id, now.id)) { app.cur = i; break; }
    if (!shown_is_queue && shown_album.id[0]) al = &shown_album;
    app.shown = al;
    app.offline_id = app.view != V_PLAYER ? "" : al && app.cur < 0 ? al->id : now_ok && !IS_RADIO(&now) ? now.albumid : "";
    if (!strncmp(app.offline_id, "lo-", 3) || !strncmp(app.offline_id, "pc-", 3)) app.offline_id = "";
    app.offline_ask = t < ask_until;
    app.now = now_ok ? &now : NULL;
    app.playing = want_play;
    app.loading = 0;
    for (int i = 0; i < L_COUNT; i++) if (list_view[i] == app.view && loading[i]) app.loading = 1;
    if ((app.view == V_FALBUMS || app.view == V_FTRACKS) && scanning) app.loading = 1;
    if (app.view == V_PLAYER && opening[0] && !shown_is_queue) app.loading = 1;
    app.status = t < status_until ? status : "";
    app.setting[S_URL] = conf.url; app.setting[S_USER] = conf.user; app.setting[S_PASS] = conf.pass; app.setting[S_FOLDER] = folder;
    app.setting[S_QUALITY] = quality == 256 ? "MP3, 256 kbit/s" : quality == 192 ? "MP3, 192 kbit/s" : quality ? "MP3, 128 kbit/s - smallest" : "Original files";
    app.phone_url = phone_url; app.phone_code = web_code();
    app.folder = folder;
    app.found = spots.p; app.nfound = spots.n; app.finding = finding;
    app.pick_path = pick; app.pick = (const char (*)[256])pick_dirs; app.npick = npick; app.pick_files = pick_files;

    /* Text erst holen, wenn der Reiter offen ist */
    if (now_ok && strcmp(lyrics_for, now.id)) {
        memcpy(lyrics_for, now.id, sizeof(lyrics_for));
        lyrics_free(&lyr); lyrics_for_set = 0;
    }
    if (now_ok && !IS_RADIO(&now) && !IS_POD(&now) && !lyrics_for_set && app.view == V_PLAYER && app.tab == TAB_LYRICS && (j = job_new(J_LYRICS))) {
        lyrics_for_set = 1; j->t = now; submit(j);
    }
    if (app.view == V_PLAYER && app.tab == TAB_LYRICS && lyrics_for_set == 1) app.loading = 1;
    if (app.view == V_RADIO && query[0]) app.loading = app.searching;
    if (app.view == V_PODADD) app.loading = psearching;
    if (app.view == V_SEARCH) app.loading = (loading[L_ALBUMS] && !list[L_ALBUMS].n) || (loading[L_TRACKS] && !list[L_TRACKS].n) || app.connected == 2;
    if (app.view == V_PLAYER && !app.nqueue && !strncmp(shown_album.id, "pc-", 3) && podding) app.loading = 1;
    app.lyrics = lyr.line; app.lyric_ms = lyr.ms; app.nlyrics = lyr.n; app.lyric_cur = -1;
    if (lyr.synced && now_ok) {
        PlayerState s;
        player_state(&s);
        for (int i = 0; i < lyr.n && lyr.ms[i] <= s.pos * 1000 + 200; i++) app.lyric_cur = i;
    }

    /* Farbe folgt dem Cover */
    {
        const char *id = app.view == V_PLAYER && al && app.cur < 0 ? al->id : now_ok ? now.albumid : "";
        if (!id[0]) app.color = blend(app.color, VIOLET, .12f);
        else if (cover_color(id, &c)) app.color = blend(app.color, c, .12f);
    }
    if (app.view == V_PLAYER && app.tab == TAB_VIS) {
        static short pcm[VIS_HIST];
        if (app.playing && !app.buffering) { player_pcm(pcm, VIS_HIST); vis_feed(pcm); } else vis_feed(NULL);
    }
    cover_frame();
}

int core_init(const char *d)
{
    pthread_t th;
    pthread_attr_t a;
    int x[2] = { 0, 0 };
    char p[200];
    FILE *f;

    snprintf(dir, sizeof(dir), "%s", d);
    app.color = VIOLET;
    app.status = "";
    conf_load();
    sub_setup(&conf);
    offline_quality(quality);
    snprintf(p, sizeof(p), "%s/covers", d);
    plat_log("einstellungen ok");
    if (player_init() || cover_init(p) || offline_init(d) || pod_init(d)) return -1;
    plat_log("player und cover ok");
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 512 * 1024);
    if (pthread_create(&th, &a, worker, NULL)) return -1;
    plat_audio_volume(app.volume);

    for (int i = 0; i < L_COUNT; i++) list_load(list_file[i], &list[i], list_item[i], x);
    list_load("stations", &stations, sizeof(Track), x);
    radios_update();
    if (!list_load("folder", &fsongs, sizeof(Track), x) && list_load("folderalbums", &falbums, sizeof(Album), x)) { free(fsongs.p); fsongs = (List){ 0 }; }
    folder_update();
    /* Hat sich die App beim letzten Start verabschiedet, diesmal nichts von allein tun. */
    guard_path(p, sizeof(p));
    if ((f = fopen(p, "r"))) {
        fclose(f); remove(p);
        app.view = V_SETTINGS;
        say("Last start failed - tap Connect to try again");
        status_until += 15;
        return 0;
    }
    if ((f = fopen(p, "w"))) { fputs("1", f); fclose(f); guard_until = plat_now() + 12; }
    if (!list_load("queue", &queue, sizeof(Track), x) && x[0] >= 0 && x[0] < queue.n) {
        shown_is_queue = 1;                     /* da weiter, wo aufgehoert wurde - angehalten */
        play_at(x[0], x[1] > 0 ? x[1] : 0, 1);
        app.pos = x[1];
        app.view = V_PLAYER;
    } else app.view = conf.url[0] ? V_HOME : V_SETTINGS;
    if (conf.url[0]) connect_server();
    return 0;
}
