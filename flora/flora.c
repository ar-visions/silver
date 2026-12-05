// flora's bakes for the GPU: mip levels made here (each the mean of
// the 2 x 2 above it), colour and normal encoded as BC7 blocks
#include <flora.h>
#include <bc7enc.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// the next level of an n-channel picture: each pixel the mean of the
// 2 x 2 above it (a side of one pixel keeps it)
static uint8_t* half(const uint8_t* src, int w, int h, int n, int* ow,
                     int* oh) {
    int nw = w > 1 ? w / 2 : 1, nh = h > 1 ? h / 2 : 1;
    uint8_t* dst = malloc((size_t)nw * nh * n);
    for (int y = 0; y < nh; y++) {
        int y0 = y * 2 < h ? y * 2 : h - 1;
        int y1 = y * 2 + 1 < h ? y * 2 + 1 : y0;
        for (int x = 0; x < nw; x++) {
            int x0 = x * 2 < w ? x * 2 : w - 1;
            int x1 = x * 2 + 1 < w ? x * 2 + 1 : x0;
            for (int c = 0; c < n; c++) {
                int s = src[((size_t)y0 * w + x0) * n + c]
                      + src[((size_t)y0 * w + x1) * n + c]
                      + src[((size_t)y1 * w + x0) * n + c]
                      + src[((size_t)y1 * w + x1) * n + c];
                dst[((size_t)y * nw + x) * n + c] = (uint8_t)((s + 2) / 4);
            }
        }
    }
    *ow = nw;
    *oh = nh;
    return dst;
}

static int64_t bc7_level(int w, int h) {
    return (int64_t)((w + 3) / 4) * ((h + 3) / 4) * 16;
}

int64_t flora_bc7_size(int w, int h, int levels) {
    int64_t n = 0;
    for (int l = levels; l > 0; l--) {
        n += bc7_level(w, h);
        w = w > 1 ? w / 2 : 1;
        h = h > 1 ? h / 2 : 1;
    }
    return n;
}

int64_t flora_rg_size(int w, int h, int levels) {
    int64_t n = 0;
    for (int l = levels; l > 0; l--) {
        n += (int64_t)w * h * 2;
        w = w > 1 ? w / 2 : 1;
        h = h > 1 ? h / 2 : 1;
    }
    return n;
}

// one level's block rows shared by the threads in turn
typedef struct {
    const uint8_t* px;
    int w, h, bw, bh;
    uint8_t* out;
    bc7enc_compress_block_params* p;
    pthread_mutex_t lock;
    int next;
} Job;

static void* encode_rows(void* arg) {
    Job* j = arg;
    uint8_t block[64];
    for (;;) {
        pthread_mutex_lock(&j->lock);
        int by = j->next++;
        pthread_mutex_unlock(&j->lock);
        if (by >= j->bh) return NULL;
        for (int bx = 0; bx < j->bw; bx++) {
            // the 4 x 4 pixels, an edge's repeated past it
            for (int y = 0; y < 4; y++) {
                int sy = by * 4 + y < j->h ? by * 4 + y : j->h - 1;
                for (int x = 0; x < 4; x++) {
                    int sx = bx * 4 + x < j->w ? bx * 4 + x : j->w - 1;
                    memcpy(block + (y * 4 + x) * 4,
                           j->px + ((size_t)sy * j->w + sx) * 4, 4);
                }
            }
            bc7enc_compress_block(
                j->out + ((size_t)by * j->bw + bx) * 16, block, j->p);
        }
    }
}

static void encode(const uint8_t* px, int w, int h,
                   bc7enc_compress_block_params* p, uint8_t* out) {
    Job j = { px, w, h, (w + 3) / 4, (h + 3) / 4, out, p };
    pthread_mutex_init(&j.lock, NULL);
    int n = (int)sysconf(_SC_NPROCESSORS_ONLN);
    if (n < 1) n = 1;
    if (n > 64) n = 64;
    pthread_t t[64];
    for (int i = 0; i < n; i++) pthread_create(&t[i], NULL, encode_rows, &j);
    for (int i = 0; i < n; i++) pthread_join(t[i], NULL);
    pthread_mutex_destroy(&j.lock);
}

void flora_bc7(const uint8_t* rgba, int w, int h, int levels,
               int perceptual, uint8_t* out) {
    static int ready;
    if (!ready) {
        bc7enc_compress_block_init();
        ready = 1;
    }
    bc7enc_compress_block_params p;
    memset(&p, 0, sizeof p);
    p.m_max_partitions_mode = BC7ENC_MAX_PARTITIONS1;
    p.m_try_least_squares = BC7ENC_TRUE;
    p.m_mode_partition_estimation_filterbank = BC7ENC_TRUE;
    p.m_use_mode5_for_alpha = BC7ENC_TRUE;
    p.m_use_mode7_for_alpha = BC7ENC_TRUE;
    p.m_perceptual = perceptual ? BC7ENC_TRUE : BC7ENC_FALSE;
    uint32_t pw[4] = { 128, 64, 16, 32 }, lw[4] = { 1, 1, 1, 1 };
    memcpy(p.m_weights, perceptual ? pw : lw, sizeof pw);
    const uint8_t* px = rgba;
    uint8_t* own = NULL;
    for (int l = levels; l > 0; l--) {
        encode(px, w, h, &p, out);
        out += bc7_level(w, h);
        if (l == 1) break;
        uint8_t* next = half(px, w, h, 4, &w, &h);
        free(own);
        own = next;
        px = next;
    }
    free(own);
}

void flora_rg(const uint8_t* rgba, int w, int h, int levels, int c0,
              int c1, uint8_t* out) {
    uint8_t* px = malloc((size_t)w * h * 2);
    for (size_t i = 0; i < (size_t)w * h; i++) {
        px[i * 2] = rgba[i * 4 + c0];
        px[i * 2 + 1] = rgba[i * 4 + c1];
    }
    for (int l = levels; l > 0; l--) {
        memcpy(out, px, (size_t)w * h * 2);
        out += (size_t)w * h * 2;
        if (l == 1) break;
        uint8_t* next = half(px, w, h, 2, &w, &h);
        free(px);
        px = next;
    }
    free(px);
}
