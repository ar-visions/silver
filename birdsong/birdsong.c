#include "birdsong.h"
#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>
#include <math.h>
#include <time.h>
#include <string.h>

#if defined(__linux__) && !defined(__ANDROID__)
#include <dlfcn.h>
#include <onnxruntime_c_api.h>
#endif

// a protobuf reader over the onnx file: only what a graph needs

typedef struct { const uint8_t* p; const uint8_t* e; } Pb;
typedef struct { char* name; int64_t i; int64_t* ints; int n; } Attr;
typedef struct {
    char*  op;
    char** in;  int nin;
    char** out; int nout;
    Attr*  at;  int nat;
} Node;
typedef struct {
    char*   name;
    int     type;
    int64_t dims[8];
    int     rank;
    const void* data;
    int64_t bytes;
} Init;
struct OnnxModel {
    uint8_t* buf;
    Node*    nodes; int nn, cn;
    Init*    inits; int ni, ci;
    char**   outs;  int no;
    char**   ins;   int nins;
};

static uint64_t pb_var(Pb* b) {
    uint64_t v = 0; int s = 0;
    while (b->p < b->e) {
        uint8_t c = *b->p++;
        v |= (uint64_t)(c & 0x7f) << s;
        if (!(c & 0x80)) break;
        s += 7;
    }
    return v;
}

// the next field: its number and wire type; a length field's bytes
static int pb_next(Pb* b, int* wt, Pb* sub, uint64_t* v) {
    if (b->p >= b->e) return 0;
    uint64_t k = pb_var(b);
    *wt = (int)(k & 7);
    if (*wt == 0) *v = pb_var(b);
    else if (*wt == 1) { memcpy(v, b->p, 8); b->p += 8; }
    else if (*wt == 5) { uint32_t u; memcpy(&u, b->p, 4); *v = u; b->p += 4; }
    else if (*wt == 2) {
        uint64_t n = pb_var(b);
        sub->p = b->p; sub->e = b->p + n; b->p += n;
    }
    return (int)(k >> 3);
}

static char* pb_str(Pb s) {
    size_t n = (size_t)(s.e - s.p);
    char* c = malloc(n + 1);
    memcpy(c, s.p, n); c[n] = 0;
    return c;
}

static char** push_str(char** a, int* n, char* s) {
    a = realloc(a, sizeof(char*) * (*n + 1));
    a[(*n)++] = s;
    return a;
}

static void read_attr(Pb b, Attr* a) {
    int wt; Pb s; uint64_t v;
    memset(a, 0, sizeof(*a));
    int f;
    while ((f = pb_next(&b, &wt, &s, &v))) {
        if (f == 1 && wt == 2) a->name = pb_str(s);
        else if (f == 3 && wt == 0) a->i = (int64_t)v;
        else if (f == 8 && wt == 2) {
            while (s.p < s.e) {
                a->ints = realloc(a->ints, sizeof(int64_t) * (a->n + 1));
                a->ints[a->n++] = (int64_t)pb_var(&s);
            }
        } else if (f == 8 && wt == 0) {
            a->ints = realloc(a->ints, sizeof(int64_t) * (a->n + 1));
            a->ints[a->n++] = (int64_t)v;
        }
    }
}

static void read_node(OnnxModel* m, Pb b) {
    if (m->nn == m->cn) {
        m->cn = m->cn ? m->cn * 2 : 256;
        m->nodes = realloc(m->nodes, sizeof(Node) * m->cn);
    }
    Node* n = &m->nodes[m->nn++];
    memset(n, 0, sizeof(*n));
    int wt; Pb s; uint64_t v; int f;
    while ((f = pb_next(&b, &wt, &s, &v))) {
        if (wt != 2) continue;
        if (f == 1) n->in = push_str(n->in, &n->nin, pb_str(s));
        else if (f == 2) n->out = push_str(n->out, &n->nout, pb_str(s));
        else if (f == 4) n->op = pb_str(s);
        else if (f == 5) {
            n->at = realloc(n->at, sizeof(Attr) * (n->nat + 1));
            read_attr(s, &n->at[n->nat++]);
        }
    }
}

static void read_init(OnnxModel* m, Pb b) {
    if (m->ni == m->ci) {
        m->ci = m->ci ? m->ci * 2 : 256;
        m->inits = realloc(m->inits, sizeof(Init) * m->ci);
    }
    Init* t = &m->inits[m->ni++];
    memset(t, 0, sizeof(*t));
    int wt; Pb s; uint64_t v; int f;
    while ((f = pb_next(&b, &wt, &s, &v))) {
        if (f == 1 && wt == 2)
            while (s.p < s.e && t->rank < 8)
                t->dims[t->rank++] = (int64_t)pb_var(&s);
        else if (f == 1 && wt == 0 && t->rank < 8)
            t->dims[t->rank++] = (int64_t)v;
        else if (f == 2 && wt == 0) t->type = (int)v;
        else if (f == 8 && wt == 2) t->name = pb_str(s);
        else if ((f == 9 || f == 4 || f == 7) && wt == 2) {
            t->data = s.p;
            t->bytes = s.e - s.p;
        }
    }
}

static char* value_name(Pb b) {
    int wt; Pb s; uint64_t v; int f;
    while ((f = pb_next(&b, &wt, &s, &v)))
        if (f == 1 && wt == 2) return pb_str(s);
    return pb_str((Pb){ 0, 0 });
}

OnnxModel* onnx_open(const char* path) {
    FILE* fp = fopen(path, "rb");
    if (!fp) return NULL;
    fseek(fp, 0, SEEK_END);
    long n = ftell(fp);
    rewind(fp);
    OnnxModel* m = calloc(1, sizeof(OnnxModel));
    m->buf = malloc((size_t)n);
    if (!m->buf || fread(m->buf, 1, (size_t)n, fp) != (size_t)n) {
        fclose(fp); free(m->buf); free(m);
        return NULL;
    }
    fclose(fp);
    Pb b = { m->buf, m->buf + n };
    int wt; Pb s; uint64_t v; int f;
    while ((f = pb_next(&b, &wt, &s, &v))) {
        if (f != 7 || wt != 2) continue;
        Pb g = s; Pb gs; int gw; uint64_t gv; int gf;
        while ((gf = pb_next(&g, &gw, &gs, &gv))) {
            if (gw != 2) continue;
            if (gf == 1) read_node(m, gs);
            else if (gf == 5) read_init(m, gs);
            else if (gf == 11) m->ins = push_str(m->ins, &m->nins,
                                                value_name(gs));
            else if (gf == 12) m->outs = push_str(m->outs, &m->no,
                                                 value_name(gs));
        }
    }
    return m;
}

void onnx_close(OnnxModel* m) {
    if (!m) return;
    for (int i = 0; i < m->nn; i++) {
        Node* n = &m->nodes[i];
        for (int j = 0; j < n->nin; j++) free(n->in[j]);
        for (int j = 0; j < n->nout; j++) free(n->out[j]);
        for (int j = 0; j < n->nat; j++) {
            free(n->at[j].name); free(n->at[j].ints);
        }
        free(n->in); free(n->out); free(n->at); free(n->op);
    }
    for (int k = 0; k < m->ni; k++) free(m->inits[k].name);
    for (int k = 0; k < m->no; k++) free(m->outs[k]);
    for (int k = 0; k < m->nins; k++) free(m->ins[k]);
    free(m->nodes); free(m->inits); free(m->outs); free(m->ins);
    free(m->buf); free(m);
}

int onnx_nodes(OnnxModel* m) { return m->nn; }
const char* onnx_op(OnnxModel* m, int i) { return m->nodes[i].op; }
int onnx_in_count(OnnxModel* m, int i) { return m->nodes[i].nin; }
const char* onnx_in(OnnxModel* m, int i, int j) {
    return m->nodes[i].in[j];
}
int onnx_out_count(OnnxModel* m, int i) { return m->nodes[i].nout; }
const char* onnx_out(OnnxModel* m, int i, int j) {
    return m->nodes[i].out[j];
}

static Attr* attr_of(OnnxModel* m, int i, const char* name) {
    Node* n = &m->nodes[i];
    for (int j = 0; j < n->nat; j++)
        if (n->at[j].name && strcmp(n->at[j].name, name) == 0)
            return &n->at[j];
    return NULL;
}

int64_t onnx_attr_int(OnnxModel* m, int i, const char* name,
                      int64_t dflt) {
    Attr* a = attr_of(m, i, name);
    return a ? a->i : dflt;
}

int onnx_attr_ints(OnnxModel* m, int i, const char* name, int64_t* out,
                   int max) {
    Attr* a = attr_of(m, i, name);
    if (!a) return 0;
    int n = a->n < max ? a->n : max;
    memcpy(out, a->ints, sizeof(int64_t) * (size_t)n);
    return n;
}

int onnx_inits(OnnxModel* m) { return m->ni; }
const char* onnx_init_name(OnnxModel* m, int k) { return m->inits[k].name; }
int onnx_init_type(OnnxModel* m, int k) { return m->inits[k].type; }
int onnx_init_rank(OnnxModel* m, int k) { return m->inits[k].rank; }
int64_t onnx_init_dim(OnnxModel* m, int k, int d) {
    return m->inits[k].dims[d];
}
int64_t onnx_init_count(OnnxModel* m, int k) {
    int64_t n = 1;
    for (int d = 0; d < m->inits[k].rank; d++) n *= m->inits[k].dims[d];
    return n;
}
const void* onnx_init_data(OnnxModel* m, int k) { return m->inits[k].data; }

int onnx_find_init(OnnxModel* m, const char* name) {
    for (int k = 0; k < m->ni; k++)
        if (strcmp(m->inits[k].name, name) == 0) return k;
    return -1;
}

int onnx_outputs(OnnxModel* m) { return m->no; }
const char* onnx_output(OnnxModel* m, int k) { return m->outs[k]; }
const char* onnx_input(OnnxModel* m, int k) {
    return k < m->nins ? m->ins[k] : "";
}

static void put32(uint8_t* p, uint32_t v) {
    p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24;
}

int wav_write(const char* path, const int16_t* pcm, int64_t frames,
              int rate) {
    FILE* fp = fopen(path, "wb");
    if (!fp) return 0;
    uint8_t h[44];
    uint32_t data = (uint32_t)(frames * 2);
    memcpy(h, "RIFF", 4); put32(h + 4, 36 + data);
    memcpy(h + 8, "WAVEfmt ", 8); put32(h + 16, 16);
    h[20] = 1; h[21] = 0; h[22] = 1; h[23] = 0;
    put32(h + 24, (uint32_t)rate); put32(h + 28, (uint32_t)rate * 2);
    h[32] = 2; h[33] = 0; h[34] = 16; h[35] = 0;
    memcpy(h + 36, "data", 4); put32(h + 40, data);
    int ok = fwrite(h, 1, 44, fp) == 44 &&
             fwrite(pcm, 2, (size_t)frames, fp) == (size_t)frames;
    fclose(fp);
    return ok;
}

int bird_place(const char* place, float* latitude, float* longitude) {
    char* end;
    float lat = strtof(place, &end);
    if (end == place) return 0;
    while (isspace((unsigned char)*end)) ++end;
    if (*end != ',') return 0;
    const char* next = end + 1;
    float lon = strtof(next, &end);
    if (next == end) return 0;
    while (isspace((unsigned char)*end)) ++end;
    if (*end || !isfinite(lat) || !isfinite(lon) ||
        fabsf(lat) > 90 || fabsf(lon) > 180) return 0;
    *latitude = lat;
    *longitude = lon;
    return 1;
}

int bird_week(void) {
    time_t now = time(NULL);
    struct tm* date = localtime(&now);
    if (!date) return 0;
    int part = (date->tm_mday - 1) / 7;
    return date->tm_mon * 4 + (part > 3 ? 3 : part) + 1;
}

#if defined(__linux__) && !defined(__ANDROID__)

typedef struct {
    float score;
    int index;
} BirdScore;

static int order_score(const void* left, const void* right) {
    const BirdScore* a = left;
    const BirdScore* b = right;
    if (a->score > b->score) return -1;
    if (a->score < b->score) return 1;
    return a->index - b->index;
}

int bird_geo_order(const char* dir, float latitude, float longitude,
                   int week, int* order, int count) {
    char path[4096];
    snprintf(path, sizeof(path), "%s/libonnxruntime.so", dir);
    void* runtime = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!runtime) return 0;
    const OrtApiBase* (*get_api)(void) = dlsym(runtime, "OrtGetApiBase");
    const OrtApi* api = get_api ? get_api()->GetApi(ORT_API_VERSION) : NULL;
    if (!api) {
        dlclose(runtime);
        return 0;
    }

    OrtEnv* env = NULL;
    OrtSessionOptions* options = NULL;
    OrtSession* session = NULL;
    OrtMemoryInfo* heap = NULL;
    OrtValue* input = NULL;
    OrtValue* output = NULL;
    OrtTensorTypeAndShapeInfo* shape = NULL;
    BirdScore* ranked = NULL;
    OrtStatus* error = NULL;
    int result = 0;
    float points[] = { latitude, longitude, week };
    int64_t dims[] = { 1, 3 };
    const char* feeds[] = { "input" };
    OrtAllocator* allocator = NULL;
    char* name = NULL;
    snprintf(path, sizeof(path), "%s/geo.onnx", dir);

    if ((error = api->CreateEnv(ORT_LOGGING_LEVEL_ERROR, "birdsong", &env)) ||
        (error = api->CreateSessionOptions(&options)) ||
        (error = api->SetIntraOpNumThreads(options, 1)) ||
        (error = api->CreateSession(env, path, options, &session)) ||
        (error = api->GetAllocatorWithDefaultOptions(&allocator)) ||
        (error = api->SessionGetOutputName(session, 0, allocator, &name)) ||
        (error = api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &heap)) ||
        (error = api->CreateTensorWithDataAsOrtValue(
            heap, points, sizeof(points), dims, 2, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT,
            &input)) ||
        (error = api->Run(session, NULL, feeds, (const OrtValue* const*)&input,
                          1, (const char* const*)&name, 1, &output)) ||
        (error = api->GetTensorTypeAndShape(output, &shape)))
        goto done;

    size_t total;
    float* scores = NULL;
    if ((error = api->GetTensorShapeElementCount(shape, &total)) ||
        (error = api->GetTensorMutableData(output, (void**)&scores)) ||
        total != (size_t)count)
        goto done;
    ranked = malloc(total * sizeof(*ranked));
    if (!ranked) goto done;
    for (int i = 0; i < count; ++i)
        ranked[i] = (BirdScore){ scores[i], i };
    qsort(ranked, total, sizeof(*ranked), order_score);
    for (int i = 0; i < count; ++i)
        order[i] = ranked[i].index;
    result = count;

done:
    free(ranked);
    if (error) api->ReleaseStatus(error);
    if (name) allocator->Free(allocator, name);
    api->ReleaseTensorTypeAndShapeInfo(shape);
    api->ReleaseValue(output);
    api->ReleaseValue(input);
    api->ReleaseMemoryInfo(heap);
    api->ReleaseSession(session);
    api->ReleaseSessionOptions(options);
    api->ReleaseEnv(env);
    dlclose(runtime);
    return result;
}
#else
int bird_geo_order(const char* dir, float latitude, float longitude,
                   int week, int* order, int count) {
    return 0;
}
#endif
