#include <ctype.h>
#include <dirent.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include "json.h"
#include "plat.h"
#include "pod.h"
#define KEEP 50                                 /* die neuesten Folgen, wie auf dem Amiga */
#define MAXS 200
#define MAXE 150                                /* dazu gesicherte Folgen, die im Feed schon weiter hinten stehen */

typedef struct { char key[20], title[128], url[800], date[16]; unsigned when; int secs, pos, done, saved, turn; } Ep;       /* saved: 1 auf der Karte, 2 wird geladen; turn: Reihenfolge */
typedef struct { char id[20], title[96], author[64], feed[512], image[512], etag[96], lastmod[48]; Ep *ep; int n, due; } Show;
static Show show[MAXS], *hit;                   /* hit: das letzte Suchergebnis */
static int nshow, nhit, version = 1;
static char dir[128], msg[160], hit_query[80];
static int turn, saving;
static struct { char key[20]; long long have, total; } dl;       /* was gerade laedt */
static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake = PTHREAD_COND_INITIALIZER;
#define LOCK   pthread_mutex_lock(&m)
#define UNLOCK pthread_mutex_unlock(&m)

static void key_of(char out[20], const char *s)
{
    unsigned long long h = 1469598103934665603ULL;
    for (; *s; s++) h = (h ^ (unsigned char)*s) * 1099511628211ULL;
    snprintf(out, 20, "%08x%08x", (unsigned)(h >> 32), (unsigned)h);
}
static void cut(char *d, size_t size, const char *s)            /* nie mitten in einem Zeichen; Tab und Zeilenende trennen die Dateien */
{
    size_t n = strlen(s);
    if (n >= size) { n = size - 1; while (n && ((unsigned char)s[n] & 0xC0) == 0x80) n--; }
    memmove(d, s, n); d[n] = 0;
    for (; *d; d++) if ((unsigned char)*d < ' ') *d = ' ';
}
static void say(const char *s) { LOCK; snprintf(msg, sizeof(msg), "%s", s); UNLOCK; }
static const char *bare(const char *id) { return strncmp(id, "pc-", 3) ? id : id + 3; }
static int find(const char *id) { id = bare(id); for (int i = 0; i < nshow; i++) if (!strcmp(show[i].id, id)) return i; return -1; }
static Ep *episode(const Track *t)              /* unter der Sperre */
{
    char id[20];
    const char *s = t->url + 4, *k = strchr(s, '/');
    int i;
    if (!IS_POD(t) || !k || k - s > 19) return NULL;
    memcpy(id, s, (size_t)(k - s)); id[k - s] = 0;
    if ((i = find(id)) < 0) return NULL;
    for (int e = 0; e < show[i].n; e++) if (!strcmp(show[i].ep[e].key, k + 1)) return &show[i].ep[e];
    return NULL;
}

/* ---------------------------------------------------------------- Ablage */

static FILE *begin(const char *name, char path[200])
{
    char t[210];
    snprintf(path, 200, "%s/%s", dir, name); snprintf(t, sizeof(t), "%s.tmp", path);
    return fopen(t, "w");
}
static void commit(FILE *f, const char *path)
{
    char t[210];
    int bad = ferror(f);
    snprintf(t, sizeof(t), "%s.tmp", path);
    if (fclose(f) || bad) remove(t); else plat_rename(t, path);
}
static void save_list(void)
{
    char p[200];
    FILE *f = begin("list.txt", p);
    if (!f) return;
    for (int i = 0; i < nshow; i++) {
        const Show *s = &show[i];
        fprintf(f, "%s\t%s\t%s\t%s\t%s\t%s\t%s\n", s->id, s->feed, s->title, s->author, s->image, s->etag, s->lastmod);
    }
    commit(f, p);
}
static void save_episodes(const Show *s)
{
    char p[200], n[40];
    FILE *f;
    snprintf(n, sizeof(n), "%s.txt", s->id);
    if (!(f = begin(n, p))) return;
    for (int i = 0; i < s->n; i++) fprintf(f, "%s\t%u\t%d\t%s\t%s\t%s\n", s->ep[i].key, s->ep[i].when, s->ep[i].secs, s->ep[i].date, s->ep[i].url, s->ep[i].title);
    commit(f, p);
}
static void save_pos(const Show *s)
{
    char p[200], n[40];
    FILE *f;
    snprintf(n, sizeof(n), "%s.pos", s->id);
    if (!(f = begin(n, p))) return;
    for (int i = 0; i < s->n; i++) if (s->ep[i].pos || s->ep[i].done || s->ep[i].saved) fprintf(f, "%s\t%d\t%d\t%d\n", s->ep[i].key, s->ep[i].pos, s->ep[i].done, s->ep[i].saved);
    commit(f, p);
}
static FILE *load(const char *id, const char *ext)
{
    char p[220];
    FILE *f;
    snprintf(p, sizeof(p), "%s/%s.%s", dir, id, ext);
    if ((f = fopen(p, "r"))) return f;
    strcat(p, ".tmp");                          /* beim Ersetzen unterbrochen */
    return fopen(p, "r");
}
static int fields(char *l, char **v, int n)     /* leere Felder zaehlen mit */
{
    int k = 0;
    l[strcspn(l, "\r\n")] = 0;
    while (k < n) { v[k++] = l; if (!(l = strchr(l, '\t'))) break; *l++ = 0; }
    for (int i = k; i < n; i++) v[i] = (char *)"";
    return k;
}
static void ep_path(char *p, size_t n, const char *show_id, const char *key, const char *ext) { snprintf(p, n, "%s/files/%s-%s.%s", dir, show_id, key, ext); }
static int exists(const char *p) { FILE *f = fopen(p, "rb"); if (f) fclose(f); return f != NULL; }
static void load_pos(Show *s)
{
    char l[120], p[220], *v[4];
    FILE *f = load(s->id, "pos");
    if (!f) return;
    while (fgets(l, sizeof(l), f)) if (fields(l, v, 4) >= 3)
        for (int i = 0; i < s->n; i++) if (!strcmp(s->ep[i].key, v[0])) {
            Ep *e = &s->ep[i];
            e->pos = atoi(v[1]); e->done = atoi(v[2]); e->saved = atoi(v[3]);
            ep_path(p, sizeof(p), s->id, e->key, "mp3");
            if (e->saved == 1 && !exists(p)) e->saved = 0;
            if (e->saved == 2) e->turn = ++turn;
        }
    fclose(f);
}
static void load_all(void)
{
    static char l[2400];
    char *v[7];
    FILE *f = load("list", "txt");
    if (!f) return;
    while (fgets(l, sizeof(l), f) && nshow < MAXS) {
        Show *s = &show[nshow];
        if (fields(l, v, 7) < 5 || !v[0][0] || strlen(v[0]) > 19 || !v[1][0]) continue;
        memset(s, 0, sizeof(*s));
        strcpy(s->id, v[0]); cut(s->feed, sizeof(s->feed), v[1]); cut(s->title, sizeof(s->title), v[2]); cut(s->author, sizeof(s->author), v[3]);
        cut(s->image, sizeof(s->image), v[4]); cut(s->etag, sizeof(s->etag), v[5]); cut(s->lastmod, sizeof(s->lastmod), v[6]);
        nshow++;
    }
    fclose(f);
    for (int i = 0; i < nshow; i++) {
        Show *s = &show[i];
        if ((s->ep = calloc(MAXE, sizeof(Ep))) && (f = load(s->id, "txt"))) {
            while (s->n < MAXE && fgets(l, sizeof(l), f)) {
                Ep *e = &s->ep[s->n];
                if (fields(l, v, 6) < 6 || strlen(v[0]) > 19) continue;
                strcpy(e->key, v[0]); e->when = (unsigned)strtoul(v[1], NULL, 10); e->secs = atoi(v[2]);
                cut(e->date, sizeof(e->date), v[3]); cut(e->url, sizeof(e->url), v[4]); cut(e->title, sizeof(e->title), v[5]);
                s->n++;
            }
            fclose(f);
        }
        if (!s->n) s->etag[0] = s->lastmod[0] = 0;               /* sonst kaeme nur "unveraendert" */
        load_pos(s);
    }
}

/* ---------------------------------------------------------------- Feed lesen, Stueck fuer Stueck: bis 8 MB gross */

enum { M_TEXT, M_TAG, M_CDATA, M_COMMENT };
enum { C_NONE, C_TITLE, C_GUID, C_DATE, C_SECS, C_AUTHOR };
typedef struct {
    CURL *c;
    char tag[2048], text[2048], title[96], author[64], image[512], etag[96], lastmod[48];
    int tlen, xlen, mode, marks, cap, in_item, in_image, stop, n, total, other, asc;
    char quote;
    unsigned first;
    Ep cur, ep[KEEP];
} Rss;

static size_t utf8(char *o, unsigned long c)
{
    if (c < 0x80) { o[0] = (char)(c ? c : ' '); return 1; }
    if (c < 0x800) { o[0] = (char)(0xC0 | c >> 6); o[1] = (char)(0x80 | (c & 63)); return 2; }
    if (c < 0x10000) { o[0] = (char)(0xE0 | c >> 12); o[1] = (char)(0x80 | (c >> 6 & 63)); o[2] = (char)(0x80 | (c & 63)); return 3; }
    if (c > 0x10FFFF) { o[0] = '?'; return 1; }
    o[0] = (char)(0xF0 | c >> 18); o[1] = (char)(0x80 | (c >> 12 & 63)); o[2] = (char)(0x80 | (c >> 6 & 63)); o[3] = (char)(0x80 | (c & 63));
    return 4;
}
static void decode(const char *s, char *o, size_t size)         /* Entitaeten aufloesen, Leerraum zusammenziehen; o darf s sein */
{
    static const struct { const char *e; const char *c; } ent[] = { { "&amp;", "&" }, { "&lt;", "<" }, { "&gt;", ">" }, { "&quot;", "\"" },
        { "&apos;", "'" }, { "&nbsp;", " " } };
    size_t n = 0;
    int space = 1;
    while (*s && n + 5 < size) {
        if (*s == '&') {
            size_t i;
            for (i = 0; i < 6 && strncmp(s, ent[i].e, strlen(ent[i].e)); i++) ;
            if (i < 6) { o[n++] = ent[i].c[0]; s += strlen(ent[i].e); space = 0; continue; }
            if (s[1] == '#') {
                char *e;
                unsigned long c = s[2] == 'x' || s[2] == 'X' ? strtoul(s + 3, &e, 16) : strtoul(s + 2, &e, 10);
                if (*e == ';' && e - s < 12) { n += utf8(o + n, c); s = e + 1; space = 0; continue; }
            }
        }
        if ((unsigned char)*s <= ' ') { if (!space) o[n++] = ' '; space = 1; s++; continue; }
        o[n++] = *s++; space = 0;
    }
    while (n && o[n - 1] == ' ') n--;
    o[n] = 0;
}
static void attr(const char *tag, const char *name, char *out, size_t size)
{
    const size_t k = strlen(name);
    char b[2048];
    out[0] = 0;
    for (const char *p = tag; (p = strstr(p, name)); p += k) {
        const char *q = p + k, *e;
        if (p == tag || !isspace((unsigned char)p[-1])) continue;
        while (isspace((unsigned char)*q)) q++;
        if (*q++ != '=') continue;
        while (isspace((unsigned char)*q)) q++;
        if ((*q != '"' && *q != '\'') || !(e = strchr(q + 1, *q)) || (size_t)(e - q) > sizeof(b)) return;
        memcpy(b, q + 1, (size_t)(e - q - 1)); b[e - q - 1] = 0;
        decode(b, b, sizeof(b));
        if (strlen(b) < size) strcpy(out, b);   /* eine halbe Adresse nuetzt nichts */
        return;
    }
}
static int has(const char *s, const char *w) { for (; *s; s++) if (!strncasecmp(s, w, strlen(w))) return 1; return 0; }
static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
static void parse_date(const char *s, Ep *e)    /* "Mon, 12 Oct 2026 05:00:00 +0200"; die Zeitzone ist hier egal */
{
    int day = 0, mon = 0, year = 0, hh = 0, mm = 0;
    char t[16];
    while (*s) {
        size_t n, k;
        s += strspn(s, " ,"); n = strcspn(s, " ,"); k = n < 15 ? n : 15;
        memcpy(t, s, k); t[k] = 0; s += n;
        if (strchr(t, ':')) { hh = atoi(t) % 24; mm = atoi(strchr(t, ':') + 1) % 60; }
        else if (isdigit((unsigned char)t[0])) { int v = atoi(t); if (v > 31) year = v % 10000; else if (!day) day = v; }
        else if (k >= 3 && !mon) for (int i = 0; i < 12; i++) if (!strncasecmp(t, months + i * 3, 3)) mon = i + 1;
    }
    if (year && year < 100) year += 2000;
    e->when = (unsigned)(((year * 12 + mon) * 31 + day) * 1440 + hh * 60 + mm);
    if (day && mon && year) snprintf(e->date, sizeof(e->date), "%d %.3s %d", day, months + (mon - 1) * 3, year);
}
static int parse_secs(const char *s)            /* "01:02:03", "62:03", "3723.5" */
{
    int v = 0, part = 0;
    for (; *s && *s != '.'; s++) {
        if (isdigit((unsigned char)*s) && part < 1000000) part = part * 10 + *s - '0';
        else if (*s == ':' && v < 100000) { v = (v + part) * 60; part = 0; }
    }
    v += part;
    return v < 360000 ? v : 0;
}
static void item_done(Rss *r)
{
    Ep *e = &r->cur;
    int old = 0;
    if (!e->url[0]) return;
    if (e->done) {                              /* kein MP3 (Video, M4A): zaehlen, und bei lauter solchen nicht alles laden */
        if (++r->other >= 20 && !r->n) r->stop = 1;
        return;
    }
    if (!e->key[0]) key_of(e->key, e->url);
    if (++r->total == 1) r->first = e->when;
    else if (r->total == 2) r->asc = e->when > r->first;
    if (r->n < KEEP) r->ep[r->n++] = *e;
    else {
        for (int i = 1; i < KEEP; i++) if (r->ep[i].when < r->ep[old].when) old = i;
        if (e->when > r->ep[old].when) r->ep[old] = *e;
    }
    if (!r->asc && r->n >= KEEP) r->stop = 1;   /* die neuesten stehen vorn: genug */
}
static void tag_done(Rss *r)
{
    char name[40], b[2048];
    const char *t = r->tag;
    int closing, empty;
    size_t n;
    r->tag[r->tlen] = 0;
    if (*t == '?' || *t == '!') return;
    if ((closing = *t == '/')) t++;
    n = strcspn(t, " /\t\r\n"); if (n > 39) n = 39;
    memcpy(name, t, n); name[n] = 0;
    empty = r->tlen && r->tag[r->tlen - 1] == '/';
    if (closing) {
        if (!strcmp(name, "item")) { if (r->in_item) item_done(r); r->in_item = 0; }
        else if (!strcmp(name, "image")) r->in_image = 0;
        else if (r->cap) {
            r->text[r->xlen] = 0;
            if (r->cap == C_GUID) key_of(r->cur.key, r->text);
            else {
                decode(r->text, b, sizeof(b));
                if (strchr(b, '&')) decode(b, b, sizeof(b));     /* manche Feeds maskieren doppelt */
                if (r->cap == C_TITLE && r->in_item) cut(r->cur.title, sizeof(r->cur.title), b);
                else if (r->cap == C_TITLE && !r->title[0]) cut(r->title, sizeof(r->title), b);
                else if (r->cap == C_DATE) parse_date(b, &r->cur);
                else if (r->cap == C_SECS) r->cur.secs = parse_secs(b);
                else if (r->cap == C_AUTHOR && !r->author[0]) cut(r->author, sizeof(r->author), b);
            }
        }
        r->cap = C_NONE;
        return;
    }
    if (!strcmp(name, "item")) { r->in_item = 1; memset(&r->cur, 0, sizeof(r->cur)); return; }
    if (!strcmp(name, "image") && !r->in_item) { r->in_image = !empty; return; }
    if (!strcmp(name, "enclosure") && r->in_item && !r->cur.url[0]) {
        attr(r->tag, "url", r->cur.url, sizeof(r->cur.url));
        attr(r->tag, "type", b, 64);
        r->cur.done = !(has(b, "mpeg") || has(b, "mp3") || (strncasecmp(b, "video/", 6) && has(r->cur.url, ".mp3")))
                      || !strncasecmp(b, "video/", 6) || strncmp(r->cur.url, "http", 4);
        return;
    }
    if (!strcmp(name, "itunes:image") && !r->in_item && !r->image[0]) { attr(r->tag, "href", r->image, sizeof(r->image)); return; }
    r->cap = C_NONE; r->xlen = 0;
    if (empty) return;
    if (!strcmp(name, "title") && !r->in_image) r->cap = C_TITLE;
    else if (r->in_item && !strcmp(name, "guid")) r->cap = C_GUID;
    else if (r->in_item && !strcmp(name, "pubDate")) r->cap = C_DATE;
    else if (r->in_item && !strcmp(name, "itunes:duration")) r->cap = C_SECS;
    else if (!r->in_item && !strcmp(name, "itunes:author")) r->cap = C_AUTHOR;
}
static void add(Rss *r, char c) { if (r->cap && r->xlen < (int)sizeof(r->text) - 1) r->text[r->xlen++] = c; }
static void parse(Rss *r, const char *d, size_t n)
{
    for (size_t i = 0; i < n && !r->stop; i++) {
        const char c = d[i];
        switch (r->mode) {
        case M_TEXT: if (c == '<') { r->mode = M_TAG; r->tlen = 0; r->quote = 0; } else add(r, c); break;
        case M_TAG:
            if (r->quote) { if (c == r->quote) r->quote = 0; }
            else if (c == '"' || c == '\'') r->quote = c;
            else if (c == '>') { r->mode = M_TEXT; tag_done(r); break; }
            if (r->tlen < (int)sizeof(r->tag) - 1) r->tag[r->tlen++] = c;
            if (r->tlen == 8 && !memcmp(r->tag, "![CDATA[", 8)) { r->mode = M_CDATA; r->marks = 0; }
            else if (r->tlen == 3 && !memcmp(r->tag, "!--", 3)) { r->mode = M_COMMENT; r->marks = 0; }
            break;
        case M_CDATA:
            if (c == ']') { r->marks++; break; }
            if (c == '>' && r->marks >= 2) { while (r->marks-- > 2) add(r, ']'); r->mode = M_TEXT; break; }
            while (r->marks > 0) { add(r, ']'); r->marks--; }
            add(r, c);
            break;
        case M_COMMENT: if (c == '-') r->marks++; else { if (c == '>' && r->marks >= 2) r->mode = M_TEXT; r->marks = 0; } break;
        }
    }
}
static size_t on_feed(char *d, size_t a, size_t b, void *u) { parse(u, d, a * b); return ((Rss *)u)->stop ? 0 : a * b; }
static size_t on_head(char *d, size_t a, size_t b, void *u)
{
    Rss *r = u;
    char h[160];
    const size_t n = a * b < sizeof(h) - 1 ? a * b : sizeof(h) - 1;
    memcpy(h, d, n); h[n] = 0; h[strcspn(h, "\r\n")] = 0;
    if (!strncasecmp(h, "HTTP/", 5)) r->etag[0] = r->lastmod[0] = 0;             /* nach einer Weiterleitung */
    if (!strncasecmp(h, "etag:", 5) && a * b < 100) cut(r->etag, sizeof(r->etag), h + 5 + strspn(h + 5, " "));
    if (!strncasecmp(h, "last-modified:", 14)) cut(r->lastmod, sizeof(r->lastmod), h + 14 + strspn(h + 14, " "));
    return a * b;
}
static int newest(const void *a, const void *b) { const Ep *x = a, *y = b; return x->when < y->when ? 1 : x->when > y->when ? -1 : 0; }

static void refresh(CURL *c, const char *id, const char *feed, const char *etag, const char *lastmod, int fresh)
{
    Rss *r = calloc(1, sizeof(*r));
    struct curl_slist *h = NULL;
    char b[200], title[96] = "";
    CURLcode rc;
    long st = 0;
    int i, gone = 0;

    if (!r) return;
    net_prepare(c);
    curl_easy_setopt(c, CURLOPT_URL, feed);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, on_feed);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, r);
    curl_easy_setopt(c, CURLOPT_HEADERFUNCTION, on_head);
    curl_easy_setopt(c, CURLOPT_HEADERDATA, r);
    curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(c, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 180L);
    if (etag[0]) { snprintf(b, sizeof(b), "If-None-Match: %s", etag); h = curl_slist_append(h, b); }
    if (lastmod[0]) { snprintf(b, sizeof(b), "If-Modified-Since: %s", lastmod); h = curl_slist_append(h, b); }
    if (h) curl_easy_setopt(c, CURLOPT_HTTPHEADER, h);
    rc = curl_easy_perform(c);
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &st);
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, NULL);
    curl_slist_free_all(h);
    plat_log("podcast %s: HTTP %ld, %d Folgen, %d andere, %s", id, st, r->n, r->other, r->stop ? "genug" : curl_easy_strerror(rc));

    LOCK;
    if ((i = find(id)) >= 0) {
        Show *s = &show[i];
        if (!title[0]) cut(title, sizeof(title), s->title[0] ? s->title : r->title);
        if (r->n && (r->stop || !rc)) {
            Ep *e = calloc(MAXE, sizeof(Ep));
            if (e) {
                int n = r->n;
                memcpy(e, r->ep, (size_t)n * sizeof(Ep));
                for (int o = 0; o < s->n; o++) {
                    const Ep *x = &s->ep[o];
                    int k;
                    for (k = 0; k < n && strcmp(e[k].key, x->key); k++) ;
                    if (k < n) { e[k].pos = x->pos; e[k].done = x->done; e[k].saved = x->saved; e[k].turn = x->turn; }
                    else if (x->saved && n < MAXE) e[n++] = *x;
                }
                qsort(e, (size_t)n, sizeof(Ep), newest);
                free(s->ep);
                s->ep = e;
                if (!s->n) { s->n = n; load_pos(s); }           /* frueher schon einmal abonniert */
                s->n = n;
            }
            if (!s->title[0]) cut(s->title, sizeof(s->title), r->title[0] ? r->title : "Podcast");
            if (!s->author[0]) cut(s->author, sizeof(s->author), r->author);
            if (!s->image[0]) cut(s->image, sizeof(s->image), r->image);
            strcpy(s->etag, r->etag); strcpy(s->lastmod, r->lastmod);
            save_episodes(s); save_list();
            version++;
        } else if (!s->n && (!rc || r->stop || st >= 400)) {    /* damit wird es nie etwas */
            free(s->ep);
            memmove(s, s + 1, (size_t)(nshow - i - 1) * sizeof(*s));
            nshow--; gone = 1; version++;
            save_list();
        }
    }
    UNLOCK;
    if (gone) say(r->other ? "This podcast has no MP3 episodes - try another version of it" : "This podcast's feed cannot be read");
    else if (i >= 0 && r->n && fresh) { snprintf(b, sizeof(b), "Subscribed: %.80s", title); say(b); }
    else if (i >= 0 && fresh && rc) { snprintf(b, sizeof(b), "%.60s: %s", title, curl_easy_strerror(rc)); say(b); }
    free(r);
}
int pod_due(void)
{
    int r = 0;
    LOCK; for (int i = 0; i < nshow; i++) r |= show[i].due; UNLOCK;
    return r;
}
void pod_work(CURL *c)
{
    for (;;) {
        Show s;
        int i;
        LOCK;
        for (i = 0; i < nshow && !show[i].due; i++) ;
        if (i < nshow) { show[i].due = 0; s = show[i]; }
        i = i < nshow;
        UNLOCK;
        if (!i) return;
        refresh(c, s.id, s.feed, s.etag, s.lastmod, !s.n);
    }
}
void pod_stale(const char *id)
{
    LOCK;
    for (int i = 0; i < nshow; i++) if (!id || !strcmp(show[i].id, bare(id))) show[i].due = 1;
    UNLOCK;
}

/* ---------------------------------------------------------------- Suche und Abos */

int pod_search(CURL *c, const char *q, char *err, size_t es)
{
    Buf b = { 0 };
    char u[700], esc[400];
    Show *l = calloc(50, sizeof(*l));
    int n = 0;
    if (!l) return -1;
    net_escape(esc, sizeof(esc), q);
    snprintf(u, sizeof(u), "https://itunes.apple.com/search?media=podcast&entity=podcast&country=DE&limit=50&term=%s", esc);
    if (net_get(c, u, 25, &b, err, es)) { free(b.p); free(l); return -1; }
    for (const char *e = js_first(js_get(b.p, "results")); e && n < 50; e = js_next(e)) {
        Show *s = &l[n];
        char *p, t[1024];
        memset(s, 0, sizeof(*s));
        js_str(js_get(e, "feedUrl"), t, sizeof(t));
        if (strncmp(t, "http", 4) || strlen(t) >= sizeof(s->feed)) continue;
        cut(s->feed, sizeof(s->feed), t);
        js_str(js_get(e, "collectionName"), t, sizeof(t)); cut(s->title, sizeof(s->title), t);
        js_str(js_get(e, "artistName"), t, sizeof(t)); cut(s->author, sizeof(s->author), t);
        js_str(js_get(e, "artworkUrl600"), t, sizeof(t));
        if (strlen(t) < sizeof(s->image)) cut(s->image, sizeof(s->image), t);
        if ((p = strstr(s->image, "600x600"))) memcpy(p, "300x300", 7);          /* Apple rechnet jede Groesse um */
        key_of(s->id, s->feed);
        n++;
    }
    free(b.p);
    LOCK;
    free(hit); hit = l; nhit = n;
    snprintf(hit_query, sizeof(hit_query), "%s", q);
    UNLOCK;
    return 0;
}
static int by_title(const void *a, const void *b) { return strcasecmp(((const Track *)a)->title, ((const Track *)b)->title); }
void pod_rows(const char *q, Track **t, int *n)
{
    LOCK;
    {
        const Show *s = q[0] ? hit : show;
        int k = q[0] ? (strcmp(q, hit_query) ? 0 : nhit) : nshow;
        Track *l = calloc((size_t)k + 1, sizeof(*l));
        if (!l) k = 0;
        for (int i = 0; i < k; i++) {
            snprintf(l[i].id, sizeof(l[i].id), "%s", s[i].id);
            cut(l[i].title, sizeof(l[i].title), s[i].title[0] ? s[i].title : "...");
            cut(l[i].artist, sizeof(l[i].artist), s[i].author);
            l[i].saved = find(s[i].id) >= 0;
        }
        if (!q[0] && k) qsort(l, (size_t)k, sizeof(*l), by_title);
        *t = l; *n = k;
    }
    UNLOCK;
}
int pod_toggle(const char *id)
{
    int i, r = 0;
    LOCK;
    if ((i = find(id)) >= 0) {                  /* die .pos-Datei bleibt: wer wieder abonniert, hoert da weiter */
        char p[220];
        int kept = 0;
        for (int e = 0; e < show[i].n; e++) if (show[i].ep[e].saved) {
            ep_path(p, sizeof(p), show[i].id, show[i].ep[e].key, "mp3"); remove(p);
            show[i].ep[e].saved = 0; kept = 1;
        }
        if (kept) save_pos(&show[i]);
        snprintf(p, sizeof(p), "%s/%s.txt", dir, show[i].id); remove(p);
        free(show[i].ep);
        memmove(&show[i], &show[i + 1], (size_t)(nshow - i - 1) * sizeof(show[0]));
        nshow--;
    } else if (nshow < MAXS) for (i = 0; i < nhit; i++) if (!strcmp(hit[i].id, id)) {
        show[nshow] = hit[i];
        show[nshow++].due = 1;
        r = 1;
        break;
    }
    version++;
    save_list();
    UNLOCK;
    return r;
}
static int album_by_title(const void *a, const void *b) { return strcasecmp(((const Album *)a)->title, ((const Album *)b)->title); }
int pod_albums(Album **copy, int *n)
{
    static int seen;
    int r = 0;
    LOCK;
    if (seen != version) {
        Album *a = calloc((size_t)nshow + 1, sizeof(*a));
        if (a) {
            for (int i = 0; i < nshow; i++) {
                int fresh = 0;
                for (int e = 0; e < show[i].n; e++) fresh += !show[i].ep[e].pos && !show[i].ep[e].done;
                snprintf(a[i].id, sizeof(a[i].id), "pc-%s", show[i].id);
                cut(a[i].title, sizeof(a[i].title), show[i].title[0] ? show[i].title : "...");
                cut(a[i].artist, sizeof(a[i].artist), show[i].author);
                if (fresh) snprintf(a[i].year, sizeof(a[i].year), "%d new", fresh);
            }
            *copy = a; *n = nshow; seen = version; r = 1;
        }
    }
    UNLOCK;
    if (r) qsort(*copy, (size_t)*n, sizeof(Album), album_by_title);
    return r;
}
int pod_tracks(const char *id, Track **t, int *n)
{
    int i;
    *t = NULL; *n = 0;
    LOCK;
    if ((i = find(id)) >= 0 && show[i].n && (*t = calloc((size_t)show[i].n, sizeof(Track)))) {
        const Show *s = &show[i];
        for (int k = 0; k < s->n; k++) {
            Track *o = &(*t)[k];
            snprintf(o->id, sizeof(o->id), "pe-%s", s->ep[k].key);
            snprintf(o->albumid, sizeof(o->albumid), "pc-%s", s->id);
            cut(o->title, sizeof(o->title), s->ep[k].title[0] ? s->ep[k].title : "Episode");
            cut(o->artist, sizeof(o->artist), s->author); cut(o->album, sizeof(o->album), s->title);
            strcpy(o->suffix, "mp3");
            o->secs = s->ep[k].secs;
            snprintf(o->url, sizeof(o->url), "pod:%s/%s", s->id, s->ep[k].key);
        }
        *n = s->n;
    }
    UNLOCK;
    return *n ? 0 : -1;
}
int pod_url(const Track *t, char *out, size_t size)
{
    const Ep *e;
    LOCK; if ((e = episode(t))) snprintf(out, size, "%s", e->url); UNLOCK;
    return e ? 0 : -1;
}
int pod_image(const char *id, char *out, size_t size)
{
    int i;
    out[0] = 0;
    LOCK; if ((i = find(id)) >= 0) snprintf(out, size, "%s", show[i].image); UNLOCK;
    return out[0] ? 0 : -1;
}

/* ---------------------------------------------------------------- Stand */

int pod_resume(const Track *t)
{
    const Ep *e;
    int r;
    LOCK; e = episode(t); r = e && !e->done ? e->pos : 0; UNLOCK;
    return r;
}
void pod_note(const Track *t, int pos, int dur, int finished)
{
    Ep *e;
    LOCK;
    if ((e = episode(t))) {
        const int was_new = !e->pos && !e->done, done = finished || (dur > 300 && pos > dur - 30);
        if (done || pos > 5) {                  /* nur angetippt zaehlt nicht */
            if (done != e->done || pos != e->pos) {
                const char *s = t->url + 4;
                char id[20];
                snprintf(id, sizeof(id), "%.*s", (int)strcspn(s, "/"), s);
                e->done = done; e->pos = done ? 0 : pos;
                if (dur > 0) e->secs = dur;
                save_pos(&show[find(id)]);
                if (was_new) version++;
            }
        }
    }
    UNLOCK;
}
int ui_episode(const Track *t, char date[16], char brief[16], int *pos)
{
    const Ep *e;
    int r = 0;
    static int year;
    if (!year) { time_t n = time(NULL); struct tm *x = localtime(&n); year = x ? x->tm_year + 1900 : 2026; }
    date[0] = brief[0] = 0; *pos = 0;
    LOCK;
    if ((e = episode(t))) {
        const char *y = strrchr(e->date, ' ');
        r = e->done ? 3 : e->pos ? 2 : 1;
        *pos = e->pos;
        strcpy(date, e->date);
        if (y && atoi(y + 1) == year) snprintf(brief, 16, "%.*s", (int)(y - e->date), e->date);
        else if (y) snprintf(brief, 16, "%s", strchr(e->date, ' ') + 1);
    }
    UNLOCK;
    return r;
}

/* ---------------------------------------------------------------- Folgen auf die Karte */

typedef struct { Track t; FILE *f; CURL *c; char part[220]; long long from; int first, again, refused, full; } Get;
static int wanted(const Track *t) { const Ep *e; int r; LOCK; e = episode(t); r = e && e->saved == 2; UNLOCK; return r; }
static size_t on_part(char *d, size_t a, size_t b, void *u)
{
    Get *g = u;
    if (g->first) {
        char *ct = NULL;
        long st = 0;
        curl_off_t len = -1;
        g->first = 0;
        curl_easy_getinfo(g->c, CURLINFO_CONTENT_TYPE, &ct);
        curl_easy_getinfo(g->c, CURLINFO_RESPONSE_CODE, &st);
        curl_easy_getinfo(g->c, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &len);
        if (ct && (strstr(ct, "html") || strstr(ct, "json") || strstr(ct, "xml"))) { g->refused = 1; return 0; }
        if (g->from && (st != 206 || len + g->from != dl.total)) { g->again = 1; return 0; }        /* andere Datei als vorhin */
        LOCK; if (!g->from) dl.total = len > 0 ? len : 0; UNLOCK;
    }
    if (fwrite(d, 1, a * b, g->f) != a * b) { g->full = 1; return 0; }
    LOCK; dl.have += (long long)(a * b); UNLOCK;
    return a * b;
}
static int on_wanted(void *u, curl_off_t a, curl_off_t b, curl_off_t c, curl_off_t d) { (void)a; (void)b; (void)c; (void)d; return !wanted(&((Get *)u)->t); }
/* 0 = da, 1 = gibt es nicht, -1 = Netz (spaeter geht es da weiter), -2 = Karte voll */
static int get_episode(CURL *c, const Track *t, const char *id, const char *key)
{
    Get g = { .t = *t, .c = c, .first = 1 };
    char url[900], range[32], p[220];
    CURLcode rc;
    long st = 0;
    if (pod_url(t, url, sizeof(url))) return 1;
    ep_path(g.part, sizeof(g.part), id, key, "part"); ep_path(p, sizeof(p), id, key, "mp3");
    LOCK;
    if (strcmp(dl.key, key) || !dl.total || !exists(g.part)) { snprintf(dl.key, sizeof(dl.key), "%s", key); dl.have = dl.total = 0; }
    g.from = dl.have;
    UNLOCK;
    if (!(g.f = fopen(g.part, g.from ? "ab" : "wb"))) return -2;
    setvbuf(g.f, NULL, _IOFBF, 128 * 1024);
    net_prepare(c);
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, on_part);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &g);
    curl_easy_setopt(c, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, on_wanted);
    curl_easy_setopt(c, CURLOPT_XFERINFODATA, &g);
    curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
    if (g.from) { snprintf(range, sizeof(range), "%lld-", g.from); curl_easy_setopt(c, CURLOPT_RANGE, range); }
    rc = curl_easy_perform(c);
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &st);
    if (fclose(g.f)) g.full = 1;
    if (rc || g.first) plat_log("folge laden: %s, HTTP %ld, %lld von %lld", curl_easy_strerror(rc), st, dl.have, dl.total);
    if (!rc && !g.full && !g.first && (!dl.total || dl.have == dl.total)) { LOCK; dl.key[0] = 0; UNLOCK; return plat_rename(g.part, p) ? -2 : 0; }
    if (g.again || g.full || g.refused || st == 416) { LOCK; dl.key[0] = 0; UNLOCK; }
    if (g.full) return -2;
    return g.refused || (st >= 400 && st != 416 && st < 500) ? 1 : -1;
}
static void clean_files(void)                   /* was zu keiner gesicherten Folge mehr gehoert */
{
    char p[220], (*l)[64] = NULL;
    int n = 0;
    DIR *d;
    struct dirent *e;
    snprintf(p, sizeof(p), "%s/files", dir);
    if (!nshow || !(d = opendir(p))) return;
    while ((e = readdir(d)) && n < 2000) if (strlen(e->d_name) > 30 && strlen(e->d_name) < 64) {
        void *q = realloc(l, (size_t)(n + 1) * 64);
        if (!q) break;
        l = q; strcpy(l[n++], e->d_name);
    }
    closedir(d);
    for (int i = 0; i < n; i++) {
        int used = 0;
        char name[64];
        LOCK;
        for (int s = 0; s < nshow && !used; s++) for (int k = 0; k < show[s].n && !used; k++) {
            snprintf(name, sizeof(name), "%s-%s.mp3", show[s].id, show[s].ep[k].key);
            used = show[s].ep[k].saved && !strcmp(name, l[i]);
        }
        UNLOCK;
        if (!used) { snprintf(p, sizeof(p), "%s/files/%s", dir, l[i]); remove(p); }
    }
    free(l);
}
static void *keeper(void *arg)
{
    CURL *c = curl_easy_init();
    (void)arg;
    clean_files();
    for (;;) {
        Track t = { 0 };
        char id[20], key[20], title[100], b[160];
        const Ep *best = NULL;
        Ep *e;
        int r;
        LOCK;
        for (int s = 0; s < nshow; s++) for (int k = 0; k < show[s].n; k++) if (show[s].ep[k].saved == 2 && (!best || show[s].ep[k].turn < best->turn)) {
            best = &show[s].ep[k];
            strcpy(id, show[s].id); strcpy(key, best->key); cut(title, sizeof(title), best->title);
            snprintf(t.url, sizeof(t.url), "pod:%s/%s", id, key);
        }
        saving = best != NULL;
        if (!best) { pthread_cond_wait(&wake, &m); UNLOCK; continue; }
        UNLOCK;
        r = get_episode(c, &t, id, key);
        LOCK;
        e = episode(&t);
        if (!e || e->saved != 2) {              /* inzwischen abbestellt */
            char p[220];
            ep_path(p, sizeof(p), id, key, "part"); remove(p);
            if (!e || !e->saved) { ep_path(p, sizeof(p), id, key, "mp3"); remove(p); }
            dl.key[0] = 0;
            r = 2;
        } else if (r >= 0 || r == -2) {
            e->saved = r == 0;
            save_pos(&show[find(id)]);
            if (r) { char p[220]; ep_path(p, sizeof(p), id, key, "part"); remove(p); }
        } else saving = 0;                      /* kein Netz: die Vita darf schlafen */
        UNLOCK;
        if (!r) { snprintf(b, sizeof(b), "Saved: %.80s", title); say(b); }
        if (r == 1) say("This episode cannot be downloaded");
        if (r == -2) say("Memory card is full");
        if (r == -1) for (int k = 0; k < 100 && wanted(&t); k++) plat_sleep_ms(100);
    }
    return NULL;
}
void pod_keep(const Track *t)
{
    Ep *e;
    LOCK;
    if ((e = episode(t))) {
        char id[20], p[220];
        snprintf(id, sizeof(id), "%.*s", (int)strcspn(t->url + 4, "/"), t->url + 4);
        if (e->saved == 1) { ep_path(p, sizeof(p), id, e->key, "mp3"); remove(p); }
        e->saved = e->saved ? 0 : 2;
        e->turn = ++turn;
        save_pos(&show[find(id)]);
        pthread_cond_signal(&wake);
    }
    UNLOCK;
}
int pod_file(const Track *t, char *out, size_t size)
{
    const Ep *e;
    int r = -1;
    LOCK;
    if ((e = episode(t)) && e->saved == 1) {
        char id[20];
        snprintf(id, sizeof(id), "%.*s", (int)strcspn(t->url + 4, "/"), t->url + 4);
        ep_path(out, size, id, e->key, "mp3");
        r = exists(out) ? 0 : -1;
    }
    UNLOCK;
    return r;
}
int pod_saving(void) { int r; LOCK; r = saving; UNLOCK; return r; }
int ui_ep_saved(const Track *t, int *percent)
{
    const Ep *e;
    int r;
    LOCK;
    e = episode(t); r = e ? e->saved : 0;
    *percent = r == 2 && !strcmp(dl.key, e->key) && dl.total > 0 ? (int)(dl.have * 100 / dl.total) : -1;
    UNLOCK;
    return r;
}
int pod_message(char *out, size_t size)
{
    int r;
    LOCK; if ((r = msg[0] != 0)) { snprintf(out, size, "%s", msg); msg[0] = 0; } UNLOCK;
    return r;
}
int pod_init(const char *d)
{
    snprintf(dir, sizeof(dir), "%s/podcasts", d);
    pthread_t t;
    pthread_attr_t a;
    char p[160];
    plat_mkdir(dir);
    snprintf(p, sizeof(p), "%s/files", dir); plat_mkdir(p);
    load_all();
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 512 * 1024);
    return pthread_create(&t, &a, keeper, NULL);
}
