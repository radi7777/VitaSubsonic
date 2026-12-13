/* HTTP ueber curl. Jeder Faden hat sein eigenes CURL-Handle, die Verbindung bleibt darin offen. */
#ifndef NET_H
#define NET_H
#include <curl/curl.h>
#include <stddef.h>
#define UA "Mozilla/5.0 (compatible; MusicPlayer/1.0)"
typedef struct { char *p; size_t n, cap; } Buf;
void  net_init(const char *ca_file);                     /* NULL: Zertifikate des Systems */
int   net_certs(void);                                   /* Zahl der eigenen Zertifikate, -1: die des Systems */
void  net_prepare(CURL *c);
int   net_get(CURL *c, const char *url, int secs, Buf *out, char *err, size_t errsize);  /* 0 = ok, p endet mit 0 */
void  net_escape(char *out, size_t size, const char *s);
#endif
