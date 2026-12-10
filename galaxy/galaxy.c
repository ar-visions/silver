#include "galaxy.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

// keys and numbers, twice: a radix sort's two sides
static uint32_t* keys;
static uint32_t* nums;
static int       room;

void galaxy_sort(const float* rows, int stride, int n,
                 float ex, float ey, float ez, float* order) {
    if (n <= 0) return;
    if (n > room) {
        free(keys);
        free(nums);
        keys = malloc(sizeof(uint32_t) * 2 * (size_t)n);
        nums = malloc(sizeof(uint32_t) * 2 * (size_t)n);
        room = n;
    }
    uint32_t* ka = keys;
    uint32_t* kb = keys + n;
    uint32_t* na = nums;
    uint32_t* nb = nums + n;
    for (int i = 0; i < n; i++) {
        const float* r = rows + (size_t)i * stride;
        float dx = r[0] - ex, dy = r[1] - ey, dz = r[2] - ez;
        float d = dx * dx + dy * dy + dz * dz;
        uint32_t u;
        memcpy(&u, &d, 4);
        // far first: the larger distance the smaller key
        ka[i] = ~u;
        na[i] = (uint32_t)i;
    }
    for (int sh = 0; sh < 32; sh += 8) {
        int at[257] = { 0 };
        for (int i = 0; i < n; i++) at[((ka[i] >> sh) & 255) + 1]++;
        for (int b = 0; b < 256; b++) at[b + 1] += at[b];
        for (int i = 0; i < n; i++) {
            int b = (ka[i] >> sh) & 255;
            int j = at[b]++;
            kb[j] = ka[i];
            nb[j] = na[i];
        }
        uint32_t* t = ka; ka = kb; kb = t;
        t = na; na = nb; nb = t;
    }
    for (int i = 0; i < n; i++) order[i] = (float)na[i];
}

// gravity: disk by particle-mesh FFT, bulge and halo by formula
#include <math.h>
#include <pthread.h>
#include <unistd.h>

#define GN 256              // the grid a side
#define GM 512              // padded: no wrap-round pull
#define GL 48.0f            // the grid across (kpc)
#define GRAV 4.498e-12f     // kpc^3 / (Msun Myr^2)
#define SOFT 0.3f           // the disk's thickness (kpc)
#define HALO_M 6.4e11f      // the dark halo (NFW): its mass scale
#define HALO_R 12.0f        // and its scale radius (kpc)
#define TOOMRE 1.5f         // the old disk's stability (Q)
#define DISK_R 3.2f         // the disk's scale length (kpc)
#define BINS 96             // rings of 0.25 kpc for the start
#define BULGE_M 1.0e10f     // the bulge (Hernquist)
#define BULGE_A 0.7f
#define THREADS 16

typedef struct {
    int    n;
    float* x; float* y; float* z;
    float* vx; float* vy; float* vz;
    float* ax; float* ay; float* az;
    float* m;
    float* th0;
    unsigned char* kind;
    float  t;
    float  pend;            // time owed, under a step (Myr)
    float* kern;            // the kernel's transform, GM*GM complex
    float* work;            // GM*GM complex
    float* part;            // a deposit grid a thread, GN*GN each
    float* mass;            // GN*GN
    float* fx; float* fz;   // the grid's pull (kpc/Myr^2)
    float* cosk; float* sink;
} Sim;

typedef void (*span_fn)(Sim* s, int t, int lo, int hi);
typedef struct { Sim* s; span_fn fn; int t, lo, hi; } Span;

static void* span_run(void* p) {
    Span* sp = p;
    sp->fn(sp->s, sp->t, sp->lo, sp->hi);
    return 0;
}

// fn over 0 .. n in even spans, one a thread
static void par(Sim* s, int n, span_fn fn) {
    pthread_t th[THREADS];
    Span sp[THREADS];
    for (int t = 0; t < THREADS; t++) {
        sp[t] = (Span){ s, fn, t, n * t / THREADS,
                        n * (t + 1) / THREADS };
        pthread_create(&th[t], 0, span_run, &sp[t]);
    }
    for (int t = 0; t < THREADS; t++) pthread_join(th[t], 0);
}

// one line of GM complex numbers, in place (radix 2)
static void fft_line(Sim* s, float* d, int inv) {
    for (int i = 1, j = 0; i < GM; i++) {
        int b = GM >> 1;
        for (; j & b; b >>= 1) j ^= b;
        j |= b;
        if (i < j) {
            float tr = d[2*i], ti = d[2*i+1];
            d[2*i] = d[2*j]; d[2*i+1] = d[2*j+1];
            d[2*j] = tr; d[2*j+1] = ti;
        }
    }
    for (int len = 2; len <= GM; len <<= 1) {
        int step = GM / len;
        for (int i = 0; i < GM; i += len)
            for (int k = 0; k < len / 2; k++) {
                float wr = s->cosk[k * step];
                float wi = inv ? s->sink[k * step] : -s->sink[k * step];
                float* a = d + 2 * (i + k);
                float* b = d + 2 * (i + k + len / 2);
                float tr = b[0] * wr - b[1] * wi;
                float ti = b[0] * wi + b[1] * wr;
                b[0] = a[0] - tr; b[1] = a[1] - ti;
                a[0] += tr; a[1] += ti;
            }
    }
}

static int fft_inv;
static void rows_fn(Sim* s, int t, int lo, int hi) {
    for (int r = lo; r < hi; r++)
        fft_line(s, s->work + (size_t)r * GM * 2, fft_inv);
}
static void cols_fn(Sim* s, int t, int lo, int hi) {
    float line[GM * 2];
    for (int c = lo; c < hi; c++) {
        for (int r = 0; r < GM; r++) {
            line[2*r]   = s->work[((size_t)r * GM + c) * 2];
            line[2*r+1] = s->work[((size_t)r * GM + c) * 2 + 1];
        }
        fft_line(s, line, fft_inv);
        for (int r = 0; r < GM; r++) {
            s->work[((size_t)r * GM + c) * 2]     = line[2*r];
            s->work[((size_t)r * GM + c) * 2 + 1] = line[2*r+1];
        }
    }
}
static void fft2(Sim* s, int inv) {
    fft_inv = inv;
    par(s, GM, rows_fn);
    par(s, GM, cols_fn);
}

// a place's cell (CIC) and weights; 0 off the grid
static int cell(float x, float z, int* i, int* j, float* fx, float* fz) {
    const float h = GL / GN;
    float gx = (x + 0.5f * GL) / h - 0.5f;
    float gz = (z + 0.5f * GL) / h - 0.5f;
    *i = (int)floorf(gx);
    *j = (int)floorf(gz);
    *fx = gx - *i;
    *fz = gz - *j;
    return *i >= 0 && *j >= 0 && *i < GN - 1 && *j < GN - 1;
}

static void deposit_fn(Sim* s, int t, int lo, int hi) {
    float* g = s->part + (size_t)t * GN * GN;
    memset(g, 0, sizeof(float) * GN * GN);
    for (int p = lo; p < hi; p++) {
        if (s->m[p] <= 0.0f) continue;
        int i, j;
        float fx, fz;
        if (!cell(s->x[p], s->z[p], &i, &j, &fx, &fz)) continue;
        float m = s->m[p];
        g[i * GN + j]           += m * (1 - fx) * (1 - fz);
        g[(i + 1) * GN + j]     += m * fx * (1 - fz);
        g[i * GN + j + 1]       += m * (1 - fx) * fz;
        g[(i + 1) * GN + j + 1] += m * fx * fz;
    }
}

static void sum_fn(Sim* s, int t, int lo, int hi) {
    for (int c = lo; c < hi; c++) {
        float v = 0;
        for (int k = 0; k < THREADS; k++)
            v += s->part[(size_t)k * GN * GN + c];
        s->mass[c] = v;
    }
}

// each particle's pull: the grid's, bulge's, halo's, plane's
static void pull_fn(Sim* s, int t, int lo, int hi) {
    const float h = GL / GN;
    for (int p = lo; p < hi; p++) {
        float x = s->x[p], y = s->y[p], z = s->z[p];
        float ax = 0, ay = 0, az = 0;
        int i, j;
        float fx, fz;
        if (cell(x, z, &i, &j, &fx, &fz)) {
            float w00 = (1 - fx) * (1 - fz), w10 = fx * (1 - fz);
            float w01 = (1 - fx) * fz,       w11 = fx * fz;
            int c = i * GN + j;
            float gx = s->fx[c] * w00 + s->fx[c + GN] * w10
                     + s->fx[c + 1] * w01 + s->fx[c + GN + 1] * w11;
            float gz = s->fz[c] * w00 + s->fz[c + GN] * w10
                     + s->fz[c + 1] * w01 + s->fz[c + GN + 1] * w11;
            float sig = (s->mass[c] * w00 + s->mass[c + GN] * w10
                       + s->mass[c + 1] * w01 + s->mass[c + GN + 1] * w11)
                      / (h * h);
            // off the plane the disk pulls less, and toward it
            float off = 1.0f / (1.0f + (y / 1.5f) * (y / 1.5f));
            ax += gx * off;
            az += gz * off;
            ay -= 2.0f * 3.14159265f * GRAV * sig / SOFT * y * off;
        }
        float r2 = x * x + y * y + z * z;
        float r = sqrtf(r2) + 1e-4f;
        float hx = r / HALO_R;
        float hm = HALO_M * (logf(1.0f + hx) - hx / (1.0f + hx));
        float hv = GRAV * hm / (r * r * r);
        ax -= hv * x; ay -= hv * y; az -= hv * z;
        float bk = GRAV * BULGE_M / (r * (r + BULGE_A) * (r + BULGE_A));
        ax -= bk * x; ay -= bk * y; az -= bk * z;
        s->ax[p] = ax; s->ay[p] = ay; s->az[p] = az;
    }
}

static void pull(Sim* s) {
    const float h = GL / GN;
    par(s, s->n, deposit_fn);
    par(s, GN * GN, sum_fn);
    memset(s->work, 0, sizeof(float) * GM * GM * 2);
    for (int i = 0; i < GN; i++)
        for (int j = 0; j < GN; j++)
            s->work[((size_t)i * GM + j) * 2] = s->mass[i * GN + j];
    fft2(s, 0);
    for (size_t c = 0; c < (size_t)GM * GM; c++) {
        float ar = s->work[2*c], ai = s->work[2*c+1];
        float br = s->kern[2*c], bi = s->kern[2*c+1];
        s->work[2*c]   = ar * br - ai * bi;
        s->work[2*c+1] = ar * bi + ai * br;
    }
    fft2(s, 1);
    float k = 1.0f / ((float)GM * GM);
    for (int i = 1; i < GN - 1; i++)
        for (int j = 1; j < GN - 1; j++) {
            float pl = s->work[((size_t)(i - 1) * GM + j) * 2];
            float pr = s->work[((size_t)(i + 1) * GM + j) * 2];
            float pd = s->work[((size_t)i * GM + j - 1) * 2];
            float pu = s->work[((size_t)i * GM + j + 1) * 2];
            s->fx[i * GN + j] = -(pr - pl) * k / (2 * h);
            s->fz[i * GN + j] = -(pu - pd) * k / (2 * h);
        }
    par(s, s->n, pull_fn);
}

static uint64_t sim_rng = 88172645463325252ull;
static float gauss(void) {
    float u[2];
    for (int k = 0; k < 2; k++) {
        sim_rng ^= sim_rng << 13;
        sim_rng ^= sim_rng >> 7;
        sim_rng ^= sim_rng << 17;
        u[k] = ((sim_rng >> 11) + 1) * (1.0f / 9007199254740993.0f);
    }
    return sqrtf(-2.0f * logf(u[0])) * cosf(6.2831853f * u[1]);
}

void* galaxy_sim_new(const float* rows, int n) {
    Sim* s = calloc(1, sizeof(Sim));
    s->n = n;
    float** fl[] = { &s->x, &s->y, &s->z, &s->vx, &s->vy, &s->vz,
                     &s->ax, &s->ay, &s->az, &s->m, &s->th0 };
    for (int k = 0; k < 11; k++) *fl[k] = calloc(n, sizeof(float));
    s->kind = calloc(n, 1);
    s->kern = calloc((size_t)GM * GM * 2, sizeof(float));
    s->work = calloc((size_t)GM * GM * 2, sizeof(float));
    s->part = calloc((size_t)GN * GN * THREADS, sizeof(float));
    s->mass = calloc((size_t)GN * GN, sizeof(float));
    s->fx = calloc((size_t)GN * GN, sizeof(float));
    s->fz = calloc((size_t)GN * GN, sizeof(float));
    s->cosk = malloc(sizeof(float) * GM);
    s->sink = malloc(sizeof(float) * GM);
    for (int k = 0; k < GM; k++) {
        s->cosk[k] = cosf(6.2831853f * k / GM);
        s->sink[k] = sinf(6.2831853f * k / GM);
    }
    // the softened pull of a unit mass, on the padded grid
    const float h = GL / GN;
    for (int i = 0; i < GM; i++)
        for (int j = 0; j < GM; j++) {
            float dx = (i < GM / 2 ? i : i - GM) * h;
            float dz = (j < GM / 2 ? j : j - GM) * h;
            s->work[((size_t)i * GM + j) * 2] =
                -GRAV / sqrtf(dx * dx + dz * dz + SOFT * SOFT);
            s->work[((size_t)i * GM + j) * 2 + 1] = 0;
        }
    fft2(s, 0);
    memcpy(s->kern, s->work, sizeof(float) * GM * GM * 2);
    for (int p = 0; p < n; p++) {
        const float* r = rows + (size_t)p * 20;
        s->x[p] = r[0]; s->y[p] = r[1]; s->z[p] = r[2];
        s->m[p] = r[7];
        s->kind[p] = r[15] > 0.5f;
        s->th0[p] = atan2f(r[2], r[0]);
    }
    pull(s);
    // each ring's circle speed and the disk's mass in it
    double v2[BINS] = { 0 }, cnt[BINS] = { 0 }, mas[BINS] = { 0 };
    for (int p = 0; p < n; p++) {
        float x = s->x[p], z = s->z[p];
        float R = sqrtf(x * x + z * z) + 1e-4f;
        int b = (int)(R / 0.25f);
        if (b >= BINS) continue;
        float ar = (s->ax[p] * x + s->az[p] * z) / R;
        v2[b] += fmaxf(-ar * R, 0.0f);
        cnt[b] += 1;
        if (!s->kind[p]) mas[b] += s->m[p];
    }
    float vc[BINS], kap[BINS], sigr[BINS];
    for (int b = 0; b < BINS; b++)
        vc[b] = cnt[b] > 0 ? sqrtf(v2[b] / cnt[b])
              : (b > 0 ? vc[b - 1] : 0.0f);
    for (int b = 0; b < BINS; b++) {
        float R = (b + 0.5f) * 0.25f;
        int lo = b > 0 ? b - 1 : b, hi = b < BINS - 1 ? b + 1 : b;
        float beta = (logf(vc[hi] + 1e-6f) - logf(vc[lo] + 1e-6f))
                   / (logf((hi + 0.5f) / (lo + 0.5f)) + 1e-6f);
        beta = fminf(fmaxf(beta, -0.5f), 1.0f);
        kap[b] = vc[b] / R * sqrtf(2.0f * (1.0f + beta));
        float area = 3.14159265f * 0.0625f * (2 * b + 1);
        float sig = (float)mas[b] / area;
        // Toomre: the random speed that holds the ring at TOOMRE
        sigr[b] = TOOMRE * 3.36f * GRAV * sig / fmaxf(kap[b], 1e-4f);
        sigr[b] = fminf(fmaxf(sigr[b], 0.006f), 0.08f);
    }
    // each at its ring's speed, against the angle; the heavy disk
    // hot enough to hold, slower by asymmetric drift
    for (int p = 0; p < n; p++) {
        float x = s->x[p], z = s->z[p];
        float R = sqrtf(x * x + z * z) + 1e-4f;
        int b = (int)(R / 0.25f);
        if (b >= BINS) b = BINS - 1;
        float v = vc[b];
        float sg = rows[(size_t)p * 20 + 11];
        float tx = z / R, tz = -x / R;
        float sr = sg, sp = 0.7f * sg, sz = 0.5f * sg;
        float vt = v;
        if (s->kind[p]) {
            vt = 0.3f * v;
            sz = sg;
        } else if (s->m[p] > 0.0f) {
            sr = sigr[b];
            float om = v / R;
            sp = sr * kap[b] / (2.0f * om + 1e-6f);
            sz = 0.5f * sr;
            float drift = sr * sr * (2.0f * R / DISK_R - 1.0f
                                     + sp * sp / (sr * sr + 1e-12f));
            vt = sqrtf(fmaxf(v * v - drift, 0.3f * v * v));
        }
        vt += sp * gauss();
        float vr = sr * gauss();
        s->vx[p] = tx * vt + x / R * vr;
        s->vz[p] = tz * vt + z / R * vr;
        s->vy[p] = sz * gauss();
    }
    return s;
}

static void step(Sim* s, float dt) {
    for (int p = 0; p < s->n; p++) {
        s->vx[p] += 0.5f * dt * s->ax[p];
        s->vy[p] += 0.5f * dt * s->ay[p];
        s->vz[p] += 0.5f * dt * s->az[p];
        s->x[p] += dt * s->vx[p];
        s->y[p] += dt * s->vy[p];
        s->z[p] += dt * s->vz[p];
    }
    pull(s);
    for (int p = 0; p < s->n; p++) {
        s->vx[p] += 0.5f * dt * s->ax[p];
        s->vy[p] += 0.5f * dt * s->ay[p];
        s->vz[p] += 0.5f * dt * s->az[p];
    }
    s->t += dt;
}

void galaxy_sim_run(void* sim, float myr) {
    Sim* s = sim;
    s->pend += myr;
    while (s->pend >= 1.0f) {
        step(s, 1.0f);
        s->pend -= 1.0f;
    }
}

// each Gaussian on along its speed by the time owed
static float at(Sim* s, const float* x, const float* v, int p) {
    return x[p] + v[p] * s->pend;
}

void galaxy_sim_sort(void* sim, float ex, float ey, float ez,
                     float* order) {
    Sim* s = sim;
    int n = s->n;
    if (n > room) {
        free(keys);
        free(nums);
        keys = malloc(sizeof(uint32_t) * 2 * (size_t)n);
        nums = malloc(sizeof(uint32_t) * 2 * (size_t)n);
        room = n;
    }
    float* xyz = malloc(sizeof(float) * 4 * (size_t)n);
    for (int p = 0; p < n; p++) {
        xyz[4*p]   = at(s, s->x, s->vx, p);
        xyz[4*p+1] = at(s, s->y, s->vy, p);
        xyz[4*p+2] = at(s, s->z, s->vz, p);
    }
    galaxy_sort(xyz, 4, n, ex, ey, ez, order);
    free(xyz);
}

void galaxy_sim_put(void* sim, float* out) {
    Sim* s = sim;
    for (int p = 0; p < s->n; p++) {
        float x = at(s, s->x, s->vx, p);
        float z = at(s, s->z, s->vz, p);
        out[4*p]   = x;
        out[4*p+1] = at(s, s->y, s->vy, p);
        out[4*p+2] = z;
        out[4*p+3] = atan2f(z, x) - s->th0[p];
    }
}

float galaxy_sim_time(void* sim) { return ((Sim*)sim)->t; }

void galaxy_sim_free(void* sim) {
    Sim* s = sim;
    float* fl[] = { s->x, s->y, s->z, s->vx, s->vy, s->vz, s->ax,
                    s->ay, s->az, s->m, s->th0, s->kern, s->work,
                    s->part, s->mass, s->fx, s->fz, s->cosk, s->sink };
    for (int k = 0; k < 19; k++) free(fl[k]);
    free(s->kind);
    free(s);
}

// one corner's gradient (period p), for channel ch
static float noise_corner(int ix, int iy, int iz, int p, int ch,
                          float dx, float dy, float dz) {
    uint32_t h = (uint32_t)(((ix % p) + p) % p) * 73856093u
               ^ (uint32_t)(((iy % p) + p) % p) * 19349663u
               ^ (uint32_t)(((iz % p) + p) % p) * 83492791u
               ^ (uint32_t)ch * 2654435761u;
    h ^= h >> 13;
    h *= 1274126177u;
    h ^= h >> 16;
    // twelve edge ways, as Perlin's
    static const float g[12][3] = {
        {1,1,0},{-1,1,0},{1,-1,0},{-1,-1,0},{1,0,1},{-1,0,1},
        {1,0,-1},{-1,0,-1},{0,1,1},{0,-1,1},{0,1,-1},{0,-1,-1} };
    const float* v = g[h % 12];
    return v[0] * dx + v[1] * dy + v[2] * dz;
}

static float fade(float t) {
    return t * t * t * (t * (t * 6 - 15) + 10);
}

typedef struct { unsigned char* out; int n, period, lo, hi; } Bake;

static void* bake_run(void* arg) {
    Bake* b = arg;
    unsigned char* out = b->out;
    int n = b->n, period = b->period;
    float cells = (float)period / n;
    for (int z = b->lo; z < b->hi; z++)
        for (int y = 0; y < n; y++)
            for (int x = 0; x < n; x++)
                for (int ch = 0; ch < 4; ch++) {
                    float px = x * cells, py = y * cells, pz = z * cells;
                    int ix = (int)floorf(px), iy = (int)floorf(py);
                    int iz = (int)floorf(pz);
                    float fx = px - ix, fy = py - iy, fz = pz - iz;
                    float u = fade(fx), v = fade(fy), w = fade(fz);
                    float c[8];
                    for (int k = 0; k < 8; k++) {
                        int ox = k & 1, oy = (k >> 1) & 1, oz = k >> 2;
                        c[k] = noise_corner(ix + ox, iy + oy, iz + oz,
                                            period, ch, fx - ox,
                                            fy - oy, fz - oz);
                    }
                    float x0 = c[0] + (c[1] - c[0]) * u;
                    float x1 = c[2] + (c[3] - c[2]) * u;
                    float x2 = c[4] + (c[5] - c[4]) * u;
                    float x3 = c[6] + (c[7] - c[6]) * u;
                    float y0 = x0 + (x1 - x0) * v;
                    float y1 = x2 + (x3 - x2) * v;
                    float nv = (y0 + (y1 - y0) * w) * 0.8f + 0.5f;
                    nv = fminf(fmaxf(nv, 0.0f), 1.0f);
                    out[(((size_t)z * n + y) * n + x) * 4 + ch] =
                        (unsigned char)(nv * 255.0f + 0.5f);
                }
    return 0;
}

// its slices of z, one span a thread
void galaxy_noise3d(unsigned char* out, int n, int period) {
    pthread_t th[THREADS];
    Bake bk[THREADS];
    for (int t = 0; t < THREADS; t++) {
        bk[t] = (Bake){ out, n, period, n * t / THREADS,
                        n * (t + 1) / THREADS };
        pthread_create(&th[t], 0, bake_run, &bk[t]);
    }
    for (int t = 0; t < THREADS; t++) pthread_join(th[t], 0);
}
