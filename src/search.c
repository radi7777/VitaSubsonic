#include <stdlib.h>
#include <string.h>
#include "search.h"
#define MAX_ALBUMS 60
#define MAX_TRACKS 300

/* klein, ohne Akzente, Satzzeichen als Leerraum; haengt an und schliesst mit einem Leerzeichen ab */
static size_t fold(char *d, size_t at, size_t size, const char *s)
{
    static const char latin[] = "aaaaaaaceeeeiiiidnooooo ouuuuytsaaaaaaaceeeeiiiidnooooo ouuuuyty";       /* U+00C0 bis U+00FF */
    static const char ext[] = "aaaaaaccccccccddddeeeeeeeeeegggggggghhhhiiiiiiiiiiiijjkkkllllllllllnnnnnnnnnoooooooorrrrrrssssssssttttttuuuuuuuuuuuuwwyyyzzzzzzs";    /* U+0100 bis U+017F */
    for (; *s && at + 4 < size; s++) {
        unsigned char c = (unsigned char)*s, e = (unsigned char)s[1];
        if (c >= 'A' && c <= 'Z') d[at++] = (char)(c + 32);
        else if (c == '\'') continue;           /* "don't" findet auch "dont" */
        else if (c < 0x80) { if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) d[at++] = (char)c; else if (at && d[at - 1] != ' ') d[at++] = ' '; }
        else if (c == 0xC3 && e >= 0x80) {
            if (e == 0x9F) d[at++] = 's';
            if (e == 0x86 || e == 0xA6) { d[at++] = 'a'; d[at++] = 'e'; }
            else d[at++] = latin[e & 63];
            s++;
        } else if ((c == 0xC4 || c == 0xC5) && e >= 0x80) { d[at++] = ext[(c - 0xC4) * 64 + (e & 63)]; s++; }
        else if (c == 0xE2 && e == 0x80 && s[2]) { const unsigned char x = (unsigned char)s[2]; s += 2; if (x != 0x98 && x != 0x99 && at && d[at - 1] != ' ') d[at++] = ' '; }
        else if (c == 0xD0 && e >= 0x90 && e <= 0xAF) {        /* Kyrillisch */
            const unsigned u = 0x430u + (e - 0x90u);
            d[at++] = (char)(0xC0 | u >> 6); d[at++] = (char)(0x80 | (u & 63)); s++;
        } else d[at++] = (char)c;
    }
    if (at && d[at - 1] != ' ') d[at++] = ' ';
    d[at] = 0;
    return at;
}
static int hits(const char *text, char word[][64], int n)
{
    for (int i = 0; i < n; i++) if (!strstr(text, word[i])) return 0;
    return n > 0;
}
static const char *skip(const char *q) { while (*q == ' ') q++; return q; }

int search_lists(const char *query, const Album *a, int na, const Track *t, int nt, Track **out, int *albums)
{
    char q[256], b[700], word[12][64];
    unsigned char *rank;
    Track *l;
    int nw = 0, n = 0, most = na > nt ? na : nt;

    *out = NULL; *albums = 0;
    q[fold(q, 0, sizeof(q), query)] = 0;
    for (const char *p = skip(q); *p && nw < 12; p = skip(p)) {
        size_t k = strcspn(p, " "), c = k < 63 ? k : 63;
        memcpy(word[nw], p, c); word[nw++][c] = 0;
        p += k;
    }
    l = calloc(MAX_ALBUMS + MAX_TRACKS, sizeof(*l)); rank = malloc((size_t)most + 1);
    if (!l || !rank || !nw) { free(l); free(rank); return 0; }

    for (int kind = 0; kind < 2; kind++) {      /* Alben, Titel; Treffer im Namen selbst stehen vorn */
        const int total = kind ? nt : na, end = n + (kind ? MAX_TRACKS : MAX_ALBUMS);
        for (int i = 0; i < total; i++) {
            size_t k = fold(b, 0, sizeof(b), kind ? t[i].title : a[i].title);
            rank[i] = hits(b, word, nw) ? !strncmp(b, skip(q), strlen(skip(q)) - 1) ? 1 : 2 : 0;
            if (rank[i]) continue;
            k = fold(b, k, sizeof(b), kind ? t[i].artist : a[i].artist);
            if (kind) fold(b, k, sizeof(b), t[i].album);
            rank[i] = hits(b, word, nw) ? 3 : 0;
        }
        for (int r = 1; r <= 3; r++) for (int i = 0; i < total && n < end; i++) if (rank[i] == r) {
            if (kind) { l[n] = t[i]; l[n++].saved = 0; continue; }
            memcpy(l[n].id, a[i].id, sizeof(a[i].id)); memcpy(l[n].albumid, a[i].id, sizeof(a[i].id));
            memcpy(l[n].title, a[i].title, sizeof(a[i].title)); memcpy(l[n].artist, a[i].artist, sizeof(a[i].artist));
            memcpy(l[n].year, a[i].year, sizeof(a[i].year));
            l[n++].saved = 1;
        }
        if (!kind) *albums = n;
    }
    free(rank);
    *out = l;
    return n;
}
