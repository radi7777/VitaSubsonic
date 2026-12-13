/* Prueft die Zertifikate der App: gute Server muessen durchgehen, schlechte nicht. Aufruf: sh host/tls.sh [rechner] */
#include "../src/net.c"
void plat_log(const char *f, ...) { (void)f; }
static int try(const char *host)
{
    SSL_CTX *c = SSL_CTX_new(TLS_client_method());
    BIO *b;
    SSL *s;
    char at[200];
    long v;
    int ok;
    on_ctx(NULL, c, NULL);
    SSL_CTX_set_verify(c, SSL_VERIFY_PEER, NULL);
    b = BIO_new_ssl_connect(c);
    snprintf(at, sizeof(at), "%s:443", host);
    BIO_set_conn_hostname(b, at);
    BIO_get_ssl(b, &s);
    SSL_set_tlsext_host_name(s, host);
    SSL_set1_host(s, host);
    ok = BIO_do_connect(b) == 1;
    v = SSL_get_verify_result(s);
    printf("     %-32s %s (%s)\n", host, ok ? "angenommen" : "abgelehnt", X509_verify_cert_error_string(v));
    BIO_free_all(b); SSL_CTX_free(c);
    return ok ? 1 : v != X509_V_OK ? 0 : -1;
}
int main(int c, char **v)
{
    int bad = 0;
    net_init("vendor/cacert.pem");
    printf("     %d Zertifikate\n", net_certs());
    bad += net_certs() < 100;
    bad += try("demo.navidrome.org") != 1; bad += try("lrclib.net") != 1;
    for (int i = 1; i < c; i++) bad += try(v[i]) != 1;
    bad += try("self-signed.badssl.com") != 0; bad += try("wrong.host.badssl.com") != 0; bad += try("untrusted-root.badssl.com") != 0;
    printf("%d Fehler\n", bad);
    return bad != 0;
}
