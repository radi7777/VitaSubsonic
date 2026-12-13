#include <math.h>
#include <string.h>
#include "vis.h"

/* Zwei FFTs zu 1024 Punkten: grob (43 Hz je Bin) fuer Mitten und Hoehen, fein (je 4 Werte
 * gemittelt, 11 Hz je Bin) fuer die Baesse. Pegel in log2 der Leistung, eine Stufe = 3 dB.
 * Die Untergrenze laeuft mit dem Mittelwert mit, 6 dB darueber beginnt die Anzeige. */
#define N 1024
#define BINS 512
#define FINE 64
#define DEC 4
#define OFF 2.f
#define RANGE 6.977f                         /* 21 dB */
#define MEAN0 2
#define MEAN1 370
#define PI2 6.28318530718f

static float wr[N / 2], wi[N / 2], hann[N], tilt[BINS];
static int rev[N], ready;
static float plin[BINS], level[BINS], fplin[FINE], flevel[FINE], floor_;
static int floor_ok;

static void tables(void)
{
    for (int i = 0; i < N / 2; i++) { wr[i] = cosf(PI2 * i / N); wi[i] = -sinf(PI2 * i / N); }
    for (int i = 0; i < N; i++) {
        hann[i] = .5f - .5f * cosf(PI2 * i / N);
        for (int b = 0; b < 10; b++) if (i & (1 << b)) rev[i] |= 512 >> b;
    }
    for (int k = 1; k < BINS; k++) tilt[k] = log2f(k) * .75f;
    ready = 1;
}

static float shape(float lg, float lo, float old)
{
    float h = (lg - lo) / RANGE;
    if (h < 0) h = 0;
    if (h > .75f) h = .75f + (h - .75f) * .25f;   /* oben weich begrenzen */
    if (h > 1) h = 1;
    return h > old ? old + (h - old) * .75f : old - (old - h) * .125f;
}

void vis_feed(const short *m)
{
    static float re[N], im[N], lg[BINS], flg[FINE];
    float sum = 0, lo;

    if (!ready) tables();
    if (!m) {                                /* Pause: die Linie sinkt ab */
        for (int k = 0; k < BINS; k++) { plin[k] *= .75f; level[k] *= .75f; }
        for (int k = 0; k < FINE; k++) { fplin[k] *= .75f; flevel[k] *= .75f; }
        return;
    }
    for (int i = 0; i < N; i++) {            /* fein in den Realteil, grob in den Imaginaerteil */
        const short *q = m + i * DEC;
        re[rev[i]] = (q[0] + q[1] + q[2] + q[3]) * .25f * hann[i] / N;
        im[rev[i]] = m[VIS_HIST - N + i] * hann[i] / N;
    }
    for (int len = 2; len <= N; len <<= 1)
        for (int j = 0, half = len >> 1, step = N / len; j < half; j++)
            for (int a = j; a < N; a += len) {
                int b = a + half;
                float tr = wr[j * step] * re[b] - wi[j * step] * im[b];
                float ti = wr[j * step] * im[b] + wi[j * step] * re[b];
                re[b] = re[a] - tr; im[b] = im[a] - ti;
                re[a] += tr; im[a] += ti;
            }
    for (int k = 1; k < BINS; k++) {
        int j = N - k;
        float br = (im[k] + im[j]) * .5f, bi = (re[j] - re[k]) * .5f;
        plin[k] = (plin[k] + br * br + bi * bi) * .5f;
        lg[k] = log2f(plin[k] + 1e-3f) + tilt[k];
        if (k >= MEAN0 && k < MEAN1) sum += lg[k];
        if (k < FINE) {
            float ar = (re[k] + re[j]) * .5f, ai = (im[k] - im[j]) * .5f;
            fplin[k] = (fplin[k] + ar * ar + ai * ai) * .5f;
            flg[k] = log2f(fplin[k] + 1e-3f) + (log2f(k) - 2) * .75f;
        }
    }
    sum /= MEAN1 - MEAN0;
    floor_ = floor_ok ? floor_ + (sum - floor_) * .125f : sum;
    floor_ok = 1;
    lo = floor_ + OFF;
    for (int k = 1; k < BINS; k++) level[k] = shape(lg[k], lo, level[k]);
    for (int k = DEC; k < FINE; k++) flevel[k] = shape(flg[k], lo, flevel[k]);
    level[0] = level[1];
}

static float smooth(float f) { return f * f * (3 - 2 * f); }

/* Hoehe 0..1 an der Stelle t (0..1) der logarithmischen Achse, dt = Spaltenbreite */
static float at(float t, float dt)
{
    float f = exp2f(t * log2f(BINS - 1)), e = exp2f((t + dt) * log2f(BINS - 1)), h, w;
    int k;
    if (f < FINE / DEC) {
        f *= DEC; k = (int)f; w = smooth(f - k);
        h = k + 1 < FINE ? flevel[k] + (flevel[k + 1] - flevel[k]) * w : flevel[k];
    } else if (e - f >= 1) {
        for (h = 0, k = (int)f; k <= (int)e && k < BINS; k++) if (level[k] > h) h = level[k];
    } else {
        k = (int)f; w = smooth(f - k);
        h = k + 1 < BINS ? level[k] + (level[k + 1] - level[k]) * w : level[k];
    }
    return t < .1f ? h * smooth(t * 10) : h;      /* links weich aus der Grundlinie */
}

static Color hsv(float h, float s, float v, int a)
{
    int i;
    float f, p, q, t, r, g, b;
    h = fmodf(h, 6); if (h < 0) h += 6;
    i = (int)h; f = h - i;
    p = v * (1 - s); q = v * (1 - s * f); t = v * (1 - s * (1 - f));
    switch (i) {
    case 0: r = v; g = t; b = p; break;
    case 1: r = q; g = v; b = p; break;
    case 2: r = p; g = v; b = t; break;
    case 3: r = p; g = q; b = v; break;
    case 4: r = t; g = p; b = v; break;
    default: r = v; g = p; b = q;
    }
    return RGBA((int)(r * 255), (int)(g * 255), (int)(b * 255), a);
}

static float hue_of(Color c)
{
    float r = c & 255, g = c >> 8 & 255, b = c >> 16 & 255;
    float mx = fmaxf(r, fmaxf(g, b)), d = mx - fminf(r, fminf(g, b)), h;
    if (d == 0) return 4;
    h = mx == r ? (g - b) / d : mx == g ? 2 + (b - r) / d : 4 + (r - g) / d;
    return h < 0 ? h + 6 : h;
}

void vis_draw(int x, int y, int w, int h, Color cover)
{
    float base = h * .56f, amp = base * .9f, refl = fminf(h - 1 - base, amp);
    float hue = hue_of(cover), d = 1 - hue, span, prev = 0;

    /* vom Farbton des Covers bis zu 120 Grad in Richtung Gelb */
    if (d > 3) d -= 6;
    if (d < -3) d += 6;
    if (d > 2) span = 2; else if (d < -2) span = -2; else if (fabsf(d) >= 1) span = d;
    else { span = d >= 0 ? 1 : -1; hue = 1 - span; }

    for (int i = 0; i < w; i++) {
        float v = at((float)i / w, 1.f / w), a = fminf(prev, v), b = fmaxf(prev, v);
        Color lo = hsv(hue + span * a, .745f, .96f, 255), hi = hsv(hue + span * b, .745f, .96f, 255);
        float y0 = base - b * amp - .9f, len = (b - a) * amp + 1.8f;
        gfx_grad(x + i, y + y0, 1, len, hi, lo);
        if (a * amp < refl) {                /* Spiegelung, nach unten ausblendend */
            float e = fminf(b * amp + .9f, refl);
            gfx_grad(x + i, y + base + a * amp - .9f, 1, e - a * amp + .9f,
                     ALPHA(lo, (int)(95 * (1 - a * amp / refl))), ALPHA(hi, (int)(95 * (1 - e / refl))));
        }
        prev = v;
    }
}
