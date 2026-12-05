#ifndef FLORA_H
#define FLORA_H
#include <stdint.h>

// rgba8 (w x h) and its first n mip levels as BC7 blocks, the
// first level first: the bytes they take, and the blocks into out
// (perceptual: a colour's weights, else every channel alike)
int64_t flora_bc7_size (int w, int h, int n);
void    flora_bc7      (const uint8_t* rgba, int w, int h, int n,
                        int perceptual, uint8_t* out);
// two channels (c0, c1) of rgba8 and its first n mip levels, two
// bytes a pixel, the first level first
int64_t flora_rg_size  (int w, int h, int n);
void    flora_rg       (const uint8_t* rgba, int w, int h, int n,
                        int c0, int c1, uint8_t* out);
#endif
