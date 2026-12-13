/* Kleiner JSON-Leser ohne Baum: arbeitet mit Zeigern in den Text. NULL ist ueberall erlaubt. */
#ifndef JSON_H
#define JSON_H
#include <stddef.h>
const char *js_get(const char *obj, const char *path);   /* "a.b.c", NULL wenn es fehlt */
const char *js_first(const char *arr);                   /* erstes Element oder NULL */
const char *js_next(const char *elem);
void        js_str(const char *v, char *out, size_t size);   /* auch Zahlen; sonst leer */
long        js_int(const char *v);
#endif
