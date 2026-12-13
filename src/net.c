#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <openssl/evp.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include "net.h"
#include "plat.h"
#define MAX_BODY (32u << 20)

/* Jedes X509 haelt mehrere Sperren, und die Vita gibt einer App davon nur begrenzt viele. Mit allen
 * Zertifikaten auf einmal (CURLOPT_CAINFO) waren sie nach 94 Stueck alle: Laden schlug fehl, und danach
 * hing die App. Darum liegen hier nur die Rohdaten, und jede Verbindung bekommt die paar, die zu ihrer
 * Kette passen. Geprueft wird voll. */
static struct { unsigned char *der; int len; unsigned long subject; } certs[300];
static int ncerts, own_certs;

static void load_certs(const char *path)
{
    static char b64[16384];
    static unsigned char der[12288 + 16];
    char line[256];
    size_t n = 0;
    int in = 0;
    FILE *f = fopen(path, "rb");
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        if (!strncmp(line, "-----BEGIN CERT", 15)) { in = 1; n = 0; }
        else if (in && !strncmp(line, "-----END", 8)) {
            int len = n % 4 ? -1 : EVP_DecodeBlock(der, (unsigned char *)b64, (int)n);
            const unsigned char *p = der;
            X509 *x = len > 0 ? d2i_X509(NULL, &p, len) : NULL;      /* Fuellbytes am Ende stoeren nicht */
            if (x && ncerts < 300 && (certs[ncerts].der = malloc((size_t)(p - der)))) {
                certs[ncerts].len = (int)(p - der);
                memcpy(certs[ncerts].der, der, (size_t)(p - der));
                certs[ncerts++].subject = X509_NAME_hash(X509_get_subject_name(x));
            } else plat_log("zertifikat nach %d nicht lesbar", ncerts);
            X509_free(x);
            in = 0;
        } else if (in) {
            size_t k = strcspn(line, "\r\n");
            if (n + k < sizeof(b64)) { memcpy(b64 + n, line, k); n += k; }
            else in = 0;
        }
    }
    fclose(f);
}
static void add_matching(X509_STORE *s, unsigned long name)
{
    for (int i = 0; i < ncerts; i++) if (certs[i].subject == name) {
        const unsigned char *p = certs[i].der;
        X509 *x = d2i_X509(NULL, &p, certs[i].len);
        if (x) X509_STORE_add_cert(s, x);
        X509_free(x);
    }
}
static int on_verify(X509_STORE_CTX *v, void *u)
{
    X509_STORE *s = X509_STORE_CTX_get0_store(v);
    STACK_OF(X509) *sent = X509_STORE_CTX_get0_untrusted(v);
    X509 *leaf = X509_STORE_CTX_get0_cert(v);
    (void)u;
    if (leaf) add_matching(s, X509_NAME_hash(X509_get_issuer_name(leaf)));
    for (int i = 0; i < sk_X509_num(sent) && i < 10; i++) {
        add_matching(s, X509_NAME_hash(X509_get_issuer_name(sk_X509_value(sent, i))));
        add_matching(s, X509_NAME_hash(X509_get_subject_name(sk_X509_value(sent, i))));
    }
    return X509_verify_cert(v);
}
static CURLcode on_ctx(CURL *c, void *ctx, void *u)
{
    (void)c; (void)u;
    SSL_CTX_set_cert_verify_callback(ctx, on_verify, NULL);
    return CURLE_OK;
}

void net_init(const char *ca_file)
{
    curl_global_init(CURL_GLOBAL_DEFAULT);
    if (ca_file) { own_certs = 1; load_certs(ca_file); }
}
int net_certs(void) { return own_certs ? ncerts : -1; }

void net_prepare(CURL *c)
{
    curl_easy_reset(c);                                  /* Verbindungen bleiben erhalten */
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_USERAGENT, UA);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_MAXREDIRS, 10L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 15L);
    /* Mit HTTP/2 blieb nach einem abgebrochenen Strom die naechste Anfrage 15 s haengen. */
    curl_easy_setopt(c, CURLOPT_HTTP_VERSION, (long)CURL_HTTP_VERSION_1_1);
    if (own_certs) {
        curl_easy_setopt(c, CURLOPT_CAINFO, NULL);
        curl_easy_setopt(c, CURLOPT_CAPATH, NULL);
        curl_easy_setopt(c, CURLOPT_SSL_CTX_FUNCTION, on_ctx);
    }
}

static size_t on_data(char *d, size_t a, size_t b, void *u)
{
    Buf *o = u;
    size_t n = a * b;
    if (o->n + n + 1 > MAX_BODY) return 0;
    if (o->n + n + 1 > o->cap) {
        size_t cap = (o->n + n + 1) * 2;
        char *p = realloc(o->p, cap);
        if (!p) return 0;
        o->p = p; o->cap = cap;
    }
    memcpy(o->p + o->n, d, n);
    o->n += n; o->p[o->n] = 0;
    return n;
}

/* die ersten Meldungen von curl ins Protokoll, ohne Kopfzeilen und Adressen mit Anmeldung */
static int on_debug(CURL *c, curl_infotype t, char *d, size_t n, void *u)
{
    static int lines;
    (void)c; (void)u;
    while (n && (d[n - 1] == '\n' || d[n - 1] == '\r')) n--;
    if (t == CURLINFO_TEXT && lines < 150 && !memchr(d, '?', n)) { lines++; plat_log("curl: %.*s", (int)(n > 200 ? 200 : n), d); }
    return 0;
}
int net_get(CURL *c, const char *url, int secs, Buf *out, char *err, size_t errsize)
{
    long status = 0;
    CURLcode rc;
    char why[CURL_ERROR_SIZE] = "";
    out->n = 0;
    if (out->p) out->p[0] = 0;
    net_prepare(c);
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, on_data);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, out);
    curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(c, CURLOPT_TIMEOUT, (long)secs);
    curl_easy_setopt(c, CURLOPT_ERRORBUFFER, why);
    curl_easy_setopt(c, CURLOPT_DEBUGFUNCTION, on_debug);
    curl_easy_setopt(c, CURLOPT_VERBOSE, 1L);
    rc = curl_easy_perform(c);
    curl_easy_setopt(c, CURLOPT_ERRORBUFFER, NULL);
    if (rc) {
        snprintf(err, errsize, "%d: %s", (int)rc, own_certs && !ncerts ? "cacert.pem could not be read" : why[0] ? why : curl_easy_strerror(rc));
        return -1;
    }
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
    if (status / 100 != 2) { snprintf(err, errsize, "Server answered with HTTP %ld", status); return (int)status; }
    if (!out->n) { snprintf(err, errsize, "Empty answer from server"); return -1; }
    return 0;
}

void net_escape(char *out, size_t size, const char *s)
{
    size_t n = 0;
    for (; *s && n + 4 < size; s++) {
        unsigned char c = (unsigned char)*s;
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || strchr("-_.~", c)) out[n++] = (char)c;
        else n += (size_t)snprintf(out + n, 4, "%%%02X", c);
    }
    out[n] = 0;
}
