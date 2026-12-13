#include <ctype.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include "plat.h"
#include "websetup.h"
#define MAX_WRONG 10

static pthread_t thread;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static volatile int running;
static int have_new, listener = -1, wrong;
static char code[8];
static Config conf;

static int readable(int s, int ms)
{
    fd_set r;
    struct timeval tv = { ms / 1000, (ms % 1000) * 1000 };
    FD_ZERO(&r); FD_SET(s, &r);
    return select(s + 1, &r, NULL, NULL, &tv) > 0;
}
static void send_all(int s, const char *p)
{
    size_t n = strlen(p);
    while (n) {
        ssize_t w = send(s, p, n, 0);
        if (w <= 0) return;
        p += w; n -= (size_t)w;
    }
}
static void field(const char *b, const char *key, char *out, size_t size, int space)
{
    size_t k = strlen(key), n = 0;
    out[0] = 0;
    for (; b && *b; b = strchr(b, '&'), b += b != NULL) {
        if (strncmp(b, key, k) || b[k] != '=') continue;
        for (b += k + 1; *b && *b != '&' && n < size - 1; b++) {
            char c = *b == '+' ? ' ' : *b;
            if (c == '%' && isxdigit((unsigned char)b[1]) && isxdigit((unsigned char)b[2])) {
                const char h[3] = { b[1], b[2], 0 };
                c = (char)strtol(h, NULL, 16); b += 2;
            }
            if ((unsigned char)c > ' ' || (c == ' ' && space)) out[n++] = c;     /* Zeilenenden wuerden config.txt zerlegen */
        }
        out[n] = 0;
        return;
    }
}
static void page(int s, const char *msg, int done)
{
    send_all(s, "HTTP/1.0 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n"
        "<!doctype html><meta name=viewport content='width=device-width'><title>VitaSubsonic</title><style>body{font:17px system-ui;"
        "background:#160a24;color:#fff;max-width:30em;margin:2em auto;padding:0 1em}input,button{width:100%;box-sizing:border-box;font:inherit;"
        "padding:.7em;margin:.3em 0 1.1em;border-radius:10px;border:1px solid #4a3566;background:#24123a;color:#fff}"
        "button{background:#7fa8ff;color:#111;font-weight:600}small{color:#b0a8bc}.m{color:#ffc84a}</style><h1>VitaSubsonic</h1><p class=m>");
    send_all(s, msg);
    if (!done) send_all(s, "</p><form method=post autocomplete=off>Code on the Vita<input name=code inputmode=numeric required>"
        "Server address<input name=url type=text inputmode=url autocapitalize=none autocorrect=off spellcheck=false placeholder='https://music.example.com'>"
        "User<input name=user autocapitalize=none autocorrect=off spellcheck=false>"
        "Password<input name=pass type=password><small>Leave a field empty to keep what is already on the Vita. "
        "This page is only reachable in your own Wi-Fi and is not encrypted.</small><p><button>Send to the Vita</button></form>");
}
static void serve(int s)
{
    static char buf[6000];
    size_t n = 0, want = 0;
    char *body = NULL, cd[16];
    Config c;
    while (running && n < sizeof(buf) - 1 && readable(s, 1000)) {
        ssize_t r = recv(s, buf + n, sizeof(buf) - 1 - n, 0);
        if (r <= 0) break;
        n += (size_t)r; buf[n] = 0;
        if (!body && (body = strstr(buf, "\r\n\r\n"))) {
            for (char *p = buf; p < body; p++) if (!strncasecmp(p, "\ncontent-length:", 16)) want = strtoul(p + 16, NULL, 10);
            body += 4;
        }
        if (body && n - (size_t)(body - buf) >= want) break;
    }
    if (!body) return;
    if (strncmp(buf, "POST", 4)) { page(s, "", 0); return; }
    field(body, "code", cd, sizeof(cd), 0);
    field(body, "url", c.url, sizeof(c.url), 0);
    field(body, "user", c.user, sizeof(c.user), 1);
    field(body, "pass", c.pass, sizeof(c.pass), 1);
    memset(buf, 0, sizeof(buf));
    if (wrong >= MAX_WRONG) { page(s, "Too many tries. Please open this again on the Vita.", 1); return; }
    if (strcmp(cd, code)) { wrong++; page(s, "That code is not right.", 0); return; }
    if (!c.url[0] && !c.user[0] && !c.pass[0]) { page(s, "Please fill in at least one field.", 0); return; }
    pthread_mutex_lock(&lock);
    conf = c; have_new = 1;
    pthread_mutex_unlock(&lock);
    page(s, "Sent. Carry on at the Vita.", 1);
}
static void *worker(void *arg)
{
    (void)arg;
    while (running) {
        int s;
        if (!readable(listener, 250)) continue;
        if ((s = accept(listener, NULL, NULL)) < 0) { plat_sleep_ms(100); continue; }
        serve(s);
        shutdown(s, SHUT_WR);
        close(s);
    }
    return NULL;
}
int web_start(void)
{
    struct sockaddr_in a;
    int on = 1;
    pthread_attr_t at;
    if (running) return 0;
    have_new = wrong = 0;
    snprintf(code, sizeof(code), "%06u", plat_random() % 1000000);
    if ((listener = socket(AF_INET, SOCK_STREAM, 0)) < 0) return -1;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET; a.sin_port = htons(WEB_PORT); a.sin_addr.s_addr = htonl(INADDR_ANY);
    running = 1;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 128 * 1024);
    if (bind(listener, (struct sockaddr *)&a, sizeof(a)) || listen(listener, 4) || pthread_create(&thread, &at, worker, NULL)) {
        running = 0;
        close(listener);
        return -1;
    }
    return 0;
}
void web_stop(void)
{
    if (!running) return;
    running = 0;
    pthread_join(thread, NULL);
    close(listener);
    memset(&conf, 0, sizeof(conf));
}
const char *web_code(void) { return code; }
int web_poll(Config *c)
{
    int r;
    pthread_mutex_lock(&lock);
    if ((r = have_new)) { *c = conf; memset(&conf, 0, sizeof(conf)); have_new = 0; }
    pthread_mutex_unlock(&lock);
    return r;
}
