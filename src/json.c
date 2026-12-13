#include <stdlib.h>
#include <string.h>
#include "json.h"

static const char *ws(const char *p) { while (*p && strchr(" \t\r\n", *p)) p++; return p; }

static const char *skip_str(const char *p)               /* p steht auf dem ersten '"' */
{
    for (p++; *p && *p != '"'; p++) if (*p == '\\' && p[1]) p++;
    return *p ? p + 1 : p;
}
static const char *skip(const char *p)
{
    int depth = 0;
    do {
        p = ws(p);
        if (!*p) return p;
        if (*p == '"') p = skip_str(p);
        else if (*p == '{' || *p == '[') { depth++; p++; }
        else if (*p == '}' || *p == ']') { depth--; p++; }
        else if (*p == ',' || *p == ':') { if (!depth) return p; p++; }
        else while (*p && !strchr(",:]}[{\" \t\r\n", *p)) p++;
    } while (depth > 0);
    return p;
}

const char *js_get(const char *o, const char *path)
{
    while (o && *path) {
        size_t n = strcspn(path, ".");
        const char *found = NULL;
        o = ws(o);
        if (*o != '{') return NULL;
        for (o = ws(o + 1); *o == '"'; ) {
            const char *k = o + 1, *e = skip_str(o);
            int hit = (size_t)(e - k) == n + 1 && !memcmp(k, path, n);
            o = ws(e);
            if (*o != ':') return NULL;
            o = ws(o + 1);
            if (hit) { found = o; break; }
            o = ws(skip(o));
            if (*o != ',') break;
            o = ws(o + 1);
        }
        o = found;
        path += n + (path[n] == '.');
    }
    return o;
}
const char *js_first(const char *a)
{
    if (!a) return NULL;
    a = ws(a);
    if (*a != '[') return NULL;
    a = ws(a + 1);
    return *a && *a != ']' ? a : NULL;
}
const char *js_next(const char *e)
{
    e = ws(skip(e));
    if (*e != ',') return NULL;
    e = ws(e + 1);
    return *e && *e != ']' ? e : NULL;
}

static unsigned hex4(const char *p)
{
    char h[5] = { 0 };
    for (int i = 0; i < 4 && p[i]; i++) h[i] = p[i];
    return (unsigned)strtoul(h, NULL, 16);
}
void js_str(const char *v, char *out, size_t size)
{
    size_t n = 0;
    out[0] = 0;
    if (!v) return;
    if (*v != '"') {
        if (*v != '-' && (*v < '0' || *v > '9')) return;
        while (*v && !strchr(",]} \t\r\n", *v) && n < size - 1) out[n++] = *v++;
        out[n] = 0;
        return;
    }
    for (v++; *v && *v != '"' && n + (*v == '\\' ? 4u : 1u) < size; v++) {
        unsigned c;
        if (*v != '\\') { out[n++] = *v; continue; }
        v++;
        if (!*v) break;
        if (*v != 'u') { const char *t = "n\nt\tr b f "; const char *q = strchr("ntrbf", *v) ? strchr(t, *v) : NULL; out[n++] = q ? q[1] : *v; continue; }
        if (strlen(v) < 5) break;
        c = hex4(v + 1); v += 4;
        if (c >= 0xD800 && c < 0xDC00 && v[1] == '\\' && v[2] == 'u' && strlen(v) > 6) {
            c = 0x10000 + ((c - 0xD800) << 10) + ((hex4(v + 3) - 0xDC00) & 1023); v += 6;
        }
        if (!c) continue;
        if (c < 0x80) out[n++] = (char)c;
        else if (c < 0x800) { out[n++] = (char)(0xC0 | c >> 6); out[n++] = (char)(0x80 | (c & 63)); }
        else if (c < 0x10000) { out[n++] = (char)(0xE0 | c >> 12); out[n++] = (char)(0x80 | (c >> 6 & 63)); out[n++] = (char)(0x80 | (c & 63)); }
        else { out[n++] = (char)(0xF0 | c >> 18); out[n++] = (char)(0x80 | (c >> 12 & 63)); out[n++] = (char)(0x80 | (c >> 6 & 63)); out[n++] = (char)(0x80 | (c & 63)); }
    }
    /* abgeschnitten: kein halbes Zeichen am Ende */
    if (*v && *v != '"') {
        size_t k = n;
        while (k && ((unsigned char)out[k - 1] & 0xC0) == 0x80) k--;
        if (k && (unsigned char)out[k - 1] >= 0xC0) {
            unsigned char b = (unsigned char)out[k - 1];
            size_t want = b >= 0xF0 ? 3 : b >= 0xE0 ? 2 : 1;
            if (n - k < want) n = k - 1;
        }
    }
    out[n] = 0;
}
long js_int(const char *v) { return v ? strtol(v, NULL, 10) : 0; }
