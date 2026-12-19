#pragma once
#include "raster.hpp"
using rgnv::Bytes;
using rgnv::Format;
using rgnv::Packed;
using rgnv::readFile;
using rgnv::require;
static_assert(endian::native == endian::little);
void variable(Bytes &out, Word x) {
    while (x >= 128) {
        out.push_back(128 | (x & 127));
        x >>= 7;
    }
    out.push_back(x);
}
// Two low bits carry one to four consecutive faces.
Bytes pack(const Format &f, const Lists &lists) {
    Bytes raw(sizeof f);
    memcpy(raw.data(), &f, sizeof f);
    require(lists.size() == f.passes * f.regions);
    for (auto &ids : lists) {
        variable(raw, ids.size());
        Word next = 0;
        for (size_t i = 0; i < ids.size(); i++) {
            Word face = ids[i];
            require(face >= next && face < f.faces);
            Word run = 0;
            while (i + 1 < ids.size() && ids[i + 1] == face + run + 1) {
                run++;
                i++;
            }
            require(face + run < f.faces);
            variable(raw, ((face - next) << 2) | min(run, 3u));
            if (run >= 3) variable(raw, run - 3);
            next = face + run + 1;
        }
    }
    Bytes data(ZSTD_compressBound(raw.size()));
    auto ctx = ZSTD_createCCtx();
    require(ctx);
    ZSTD_CCtx_setParameter(ctx, ZSTD_c_checksumFlag, 1);
    ZSTD_CCtx_setParameter(ctx, ZSTD_c_compressionLevel, 9);
    auto n = ZSTD_compress2(ctx, data.data(), data.size(), raw.data(), raw.size());
    ZSTD_freeCCtx(ctx);
    require(!ZSTD_isError(n));
    data.resize(n);
    return data;
}

void save(const string &path, const Bytes &data) {
    ofstream out(path, ios::binary);
    out.write((const char *)data.data(), data.size());
    out.close();
    if (!out) throw runtime_error("Could not write " + path);
}
