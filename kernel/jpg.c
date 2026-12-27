/* jpg.c - small baseline JPEG decoder for Yellowfin (no libc, no floats) */
#include "jpg.h"

const char *jpg_last_error = "";

/* cos((2x+1)u*pi/16) * C(u)/2, scaled by 4096 */
static const int ctab[8][8] = {
    {1448, 2009, 1892, 1703, 1448, 1138, 784, 400},
    {1448, 1703, 784, -400, -1448, -2009, -1892, -1138},
    {1448, 1138, -784, -2009, -1448, 400, 1892, 1703},
    {1448, 400, -1892, -1138, 1448, 1703, -784, -2009},
    {1448, -400, -1892, 1138, 1448, -1703, -784, 2009},
    {1448, -1138, -784, 2009, -1448, -400, 1892, -1703},
    {1448, -1703, 784, 400, -1448, 2009, -1892, 1138},
    {1448, -2009, 1892, -1703, 1448, -1138, 784, -400},
};

static const uint8_t zigzag[64] = {
     0,  1,  8, 16,  9,  2,  3, 10, 17, 24, 32, 25, 18, 11,  4,  5,
    12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13,  6,  7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63
};

struct huff { int count[17]; uint8_t sym[256]; int ok; };
struct comp { int id, h, v, q, dc, ac, pred, w, ht; uint8_t *plane; };

static struct huff hdc[4], hac[4];
static uint16_t qt[4][64];
static const uint8_t *p, *end;
static uint32_t bitbuf;
static int bitcnt;

static int fail(const char *m) { jpg_last_error = m; return 0; }

static int get_bit(void)
{
    if (!bitcnt) {
        uint32_t b = 0;

        if (p < end) {
            b = *p;
            if (b != 0xFF)                        p++;
            else if (p + 1 < end && p[1] == 0)    p += 2;   /* stuffed FF */
            else                                  b = 0;    /* marker: feed zeros */
        }
        bitbuf = b;
        bitcnt = 8;
    }
    return (bitbuf >> --bitcnt) & 1;
}

static int get_bits(int n)
{
    int v = 0;

    while (n--) v = (v << 1) | get_bit();
    return v;
}

static int decode(const struct huff *h)
{
    int code = 0, first = 0, index = 0;

    for (int len = 1; len <= 16; len++) {
        code |= get_bit();
        if (code - first < h->count[len])
            return h->sym[index + code - first];
        index += h->count[len];
        first = (first + h->count[len]) << 1;
        code <<= 1;
    }
    return -1;
}

static int extend(int v, int n) { return (n && v < (1 << (n - 1))) ? v - (1 << n) + 1 : v; }

static uint8_t clamp(int v) { return v < 0 ? 0 : v > 255 ? 255 : (uint8_t)v; }

static void idct(const int *in, uint8_t *out, int stride)
{
    int tmp[64];

    for (int v = 0; v < 8; v++)                   /* rows */
        for (int x = 0; x < 8; x++) {
            int s = 0;
            for (int u = 0; u < 8; u++) s += ctab[x][u] * in[v * 8 + u];
            tmp[v * 8 + x] = (s + 256) >> 9;
        }
    for (int x = 0; x < 8; x++)                   /* columns */
        for (int y = 0; y < 8; y++) {
            int s = 0;
            for (int v = 0; v < 8; v++) s += ctab[y][v] * tmp[v * 8 + x];
            out[y * stride + x] = clamp(((s + (1 << 14)) >> 15) + 128);
        }
}

static int block(struct comp *c, uint8_t *out)
{
    int coef[64] = { 0 };
    int t = decode(&hdc[c->dc]);

    if (t < 0 || t > 11) return 0;
    c->pred += extend(get_bits(t), t);
    coef[0] = c->pred * qt[c->q][0];

    for (int k = 1; k < 64; k++) {
        int rs = decode(&hac[c->ac]), s;

        if (rs < 0) return 0;
        s = rs & 15;
        if (!s) {
            if (rs != 0xF0) break;                /* end of block */
            k += 15;
            continue;
        }
        k += rs >> 4;
        if (k > 63) return 0;
        coef[zigzag[k]] = extend(get_bits(s), s) * qt[c->q][k];
    }
    idct(coef, out, c->w);
    return 1;
}

int jpg_load(const uint8_t *data, uint32_t size, gfx_image *out,
             uint32_t *pixels, uint32_t pixel_cap,
             uint8_t *work, uint32_t work_cap)
{
    struct comp c[3];
    int nc = 0, w = 0, h = 0, hmax = 1, vmax = 1, restart = 0;

    jpg_last_error = "";
    end = data + size;
    if (size < 4 || data[0] != 0xFF || data[1] != 0xD8)
        return fail("jpg: not a JPEG");
    for (int i = 0; i < 4; i++) hdc[i].ok = hac[i].ok = 0;
    p = data + 2;

    for (;;) {
        const uint8_t *s, *next;
        int m, len;

        while (p < end && *p != 0xFF) p++;
        while (p < end && *p == 0xFF) p++;
        if (end - p < 3) return fail("jpg: file ends early");
        m = *p++;
        len = (p[0] << 8) | p[1];
        if (len < 2 || len > end - p) return fail("jpg: bad segment");
        s = p + 2;
        next = p + len;

        if (m == 0xDB) {                          /* quantisation tables */
            while (s < next) {
                int pq = *s >> 4, id = *s & 3;
                s++;
                if (next - s < (pq ? 128 : 64)) return fail("jpg: bad DQT");
                for (int i = 0; i < 64; i++) {
                    qt[id][i] = pq ? (uint16_t)((s[0] << 8) | s[1]) : s[0];
                    s += pq ? 2 : 1;
                }
            }
        } else if (m == 0xC4) {                   /* Huffman tables */
            while (next - s >= 17) {
                struct huff *t = (*s >> 4) ? &hac[*s & 3] : &hdc[*s & 3];
                int n = 0;
                s++;
                for (int i = 1; i <= 16; i++) { t->count[i] = *s++; n += t->count[i]; }
                if (n > 256 || n > next - s) return fail("jpg: bad DHT");
                for (int i = 0; i < n; i++) t->sym[i] = *s++;
                t->ok = 1;
            }
        } else if (m == 0xC0 || m == 0xC1) {      /* baseline frame */
            if (len < 8 || s[0] != 8) return fail("jpg: only 8-bit supported");
            h = (s[1] << 8) | s[2];
            w = (s[3] << 8) | s[4];
            nc = s[5];
            if ((nc != 1 && nc != 3) || len < 8 + 3 * nc || !w || !h)
                return fail("jpg: unsupported colour layout");
            s += 6;
            for (int i = 0; i < nc; i++, s += 3) {
                c[i].id = s[0];
                c[i].h = s[1] >> 4;
                c[i].v = s[1] & 15;
                c[i].q = s[2] & 3;
                if (c[i].h < 1 || c[i].h > 2 || c[i].v < 1 || c[i].v > 2)
                    return fail("jpg: unsupported sampling");
                if (nc == 1) c[i].h = c[i].v = 1;
                if (c[i].h > hmax) hmax = c[i].h;
                if (c[i].v > vmax) vmax = c[i].v;
            }
        } else if (m == 0xC2) {
            return fail("jpg: progressive not supported, re-save as baseline");
        } else if (m == 0xDD && len >= 4) {
            restart = (s[0] << 8) | s[1];
        } else if (m == 0xDA) {                   /* start of scan */
            if (!nc || len < 6 + 2 * nc || *s++ != nc) return fail("jpg: unsupported scan");
            for (int i = 0; i < nc; i++, s += 2) {
                if (s[0] != c[i].id) return fail("jpg: unsupported scan order");
                c[i].dc = (s[1] >> 4) & 3;
                c[i].ac = s[1] & 3;
                if (!hdc[c[i].dc].ok || !hac[c[i].ac].ok) return fail("jpg: missing table");
            }
            p = next;
            break;
        }
        p = next;
    }

    if ((uint32_t)w > pixel_cap / (uint32_t)h) return fail("jpg: image too big");

    int mx = (w + 8 * hmax - 1) / (8 * hmax);
    int my = (h + 8 * vmax - 1) / (8 * vmax);
    uint32_t used = 0;

    for (int i = 0; i < nc; i++) {
        c[i].w = mx * c[i].h * 8;
        c[i].ht = my * c[i].v * 8;
        c[i].pred = 0;
        c[i].plane = work + used;
        if ((uint32_t)c[i].w > (work_cap - used) / (uint32_t)c[i].ht)
            return fail("jpg: image too big");
        used += (uint32_t)c[i].w * (uint32_t)c[i].ht;
    }

    bitcnt = 0;
    for (int n = 0; n < mx * my; n++) {
        int col = n % mx, row = n / mx;

        if (restart && n && n % restart == 0) {
            bitcnt = 0;
            while (p + 1 < end && !(p[0] == 0xFF && p[1] >= 0xD0 && p[1] <= 0xD7)) p++;
            p += 2;
            for (int i = 0; i < nc; i++) c[i].pred = 0;
        }
        for (int i = 0; i < nc; i++)
            for (int by = 0; by < c[i].v; by++)
                for (int bx = 0; bx < c[i].h; bx++) {
                    uint8_t *dst = c[i].plane
                                 + (row * c[i].v + by) * 8 * c[i].w
                                 + (col * c[i].h + bx) * 8;
                    if (!block(&c[i], dst)) return fail("jpg: corrupt data");
                }
    }

    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            int v[3];

            for (int i = 0; i < nc; i++)
                v[i] = c[i].plane[(y * c[i].v / vmax) * c[i].w + x * c[i].h / hmax];
            if (nc == 1) v[1] = v[2] = 128;

            int cb = v[1] - 128, cr = v[2] - 128;
            int r = clamp(v[0] + ((91881 * cr) >> 16));
            int g = clamp(v[0] - ((22554 * cb + 46802 * cr) >> 16));
            int b = clamp(v[0] + ((116130 * cb) >> 16));

            pixels[y * w + x] = 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
        }

    out->w = w;
    out->h = h;
    out->px = pixels;
    return 1;
}