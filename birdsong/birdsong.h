#ifndef BIRDSONG_H
#define BIRDSONG_H
#include <stdint.h>

// an onnx model, mapped: its nodes and initializers read in place
typedef struct OnnxModel OnnxModel;
OnnxModel*  onnx_open        (const char* path);
void        onnx_close       (OnnxModel* m);
int         onnx_nodes       (OnnxModel* m);
const char* onnx_op          (OnnxModel* m, int i);
int         onnx_in_count    (OnnxModel* m, int i);
const char* onnx_in          (OnnxModel* m, int i, int j);
int         onnx_out_count   (OnnxModel* m, int i);
const char* onnx_out         (OnnxModel* m, int i, int j);
// an attribute's int, or dflt; its ints into out (at most max)
int64_t     onnx_attr_int    (OnnxModel* m, int i, const char* name,
                              int64_t dflt);
int         onnx_attr_ints   (OnnxModel* m, int i, const char* name,
                              int64_t* out, int max);
int         onnx_inits       (OnnxModel* m);
const char* onnx_init_name   (OnnxModel* m, int k);
// 1 float, 7 int64
int         onnx_init_type   (OnnxModel* m, int k);
int         onnx_init_rank   (OnnxModel* m, int k);
int64_t     onnx_init_dim    (OnnxModel* m, int k, int d);
int64_t     onnx_init_count  (OnnxModel* m, int k);
const void* onnx_init_data   (OnnxModel* m, int k);
int         onnx_find_init   (OnnxModel* m, const char* name);
int         onnx_outputs     (OnnxModel* m);
const char* onnx_output      (OnnxModel* m, int k);
const char* onnx_input       (OnnxModel* m, int k);

int bird_place(const char* place, float* latitude, float* longitude);
int bird_week(void);
int bird_geo_order(const char* dir, float latitude, float longitude,
                   int week, int* order, int count);

// mono 16-bit pcm as a wave file
int         wav_write        (const char* path, const int16_t* pcm,
                              int64_t frames, int rate);
#endif
