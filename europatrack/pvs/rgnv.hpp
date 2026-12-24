#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include <zlib.h>
#include <zstd.h>

namespace rgnv {
using namespace std;
using Word = uint32_t;
using Bytes = vector<unsigned char>;
using FaceList = vector<Word>;
struct Region {
    bool lower;
    float first, last;
};
struct Routes {
    float fork, merge, length, upperFork, upperMerge, upperLength;

    vector<Region> regions() const {
        vector<Region> spans;
        if (upperFork == upperMerge)
            spans.push_back({true, 0, length});
        else
            spans = {{true, 0, fork},
                     {true, fork, merge},
                     {false, upperFork, upperMerge},
                     {true, merge, length}};
        vector<int> bins(spans.size(), 1);
        for (int i = spans.size(); i < 64; ++i) {
            int best = 0;
            auto step = [&](int j) { return (spans[j].last - spans[j].first) / bins[j]; };
            for (int j = 1; j < int(bins.size()); ++j)
                if (step(j) > step(best)) best = j;
            bins[best]++;
        }
        vector<Region> result;
        for (int j = 0; j < int(bins.size()); ++j) {
            Region s = spans[j];
            float step = (s.last - s.first) / bins[j];
            auto boundary = [&](int i) {
                if (i == bins[j]) return s.last;
                // File offsets round before adding the origin.
                volatile float offset = i * step;
                return s.first + offset;
            };
            for (int i = 0; i < bins[j]; ++i)
                result.push_back({s.lower, boundary(i), boundary(i + 1)});
        }
        return result;
    }

    int lookup(const vector<Region> &layout, bool lower, float d) const {
        float metres = lower ? length : upperLength;
        d -= floorf(d / metres) * metres;
        if (!lower) {
            if (upperFork == upperMerge || d < upperFork)
                lower = true;
            else if (d >= upperMerge) {
                d = min(merge + (d - upperMerge), nextafterf(length, 0));
                lower = true;
            }
        }
        for (int i = 0; i < 64; ++i) {
            auto s = layout[i];
            if (s.lower == lower && d >= s.first && d < s.last) return i;
        }
        return -1;
    }
};

struct Format {
    char magic[8] = {'R', 'G', 'N', 'V', 0, 0, 0, 0};
    Word course = 0, version = 1;
    Word regions = 64, passes, faces;
    Word width, steps, lanes;
    Word vertices, indices;
    Word segments[64][3];
    template<class Scene, class Track>
    Format(const Scene &scene, const Track &track, Word w, Word n, Word l)
        : passes(scene.passes), faces(scene.faces()), width(w), steps(n), lanes(l) {
        auto crc = [](const auto &v) {
            return crc32_z(0, (const Bytef *)v.data(), v.size() * sizeof(*v.data()));
        };
        course = crc(track.name);
        vertices = crc(scene.vertices);
        indices = crc(scene.indices);
        for (int i = 0; i < 64; i++) {
            auto &s = scene.layout[i];
            segments[i][0] = s.lower;
            memcpy(&segments[i][1], &s.first, sizeof(float));
            memcpy(&segments[i][2], &s.last, sizeof(float));
        }
    }
};
static_assert(sizeof(Format) == 816);

inline Word number(string_view &data) {
    Word x = 0;
    for (int shift = 0; shift < 32; shift += 7) {
        if (data.empty()) break;
        Word b = static_cast<unsigned char>(data.front());
        data.remove_prefix(1);
        if (shift == 28 && b > 15) break;
        x |= (b & 127) << shift;
        if (b < 128) return x;
    }
    throw runtime_error("Invalid triangle number");
}
inline void require(bool ok) {
    if (!ok) throw runtime_error("Stale or damaged triangle list");
}

struct Packed {
    Bytes raw;
    vector<size_t> offsets;
    Word faces;

    template <class Emit> void runs(string_view &data, Emit emit) const {
        auto count = number(data);
        require(count <= faces);
        Word next = 0;
        while (count) {
            Word token = number(data);
            Word gap = token >> 2, run = token & 3u;
            if (run == 3) {
                Word extra = number(data);
                require(extra < faces);
                run += extra;
            }
            require(gap < faces - next && run < faces - next - gap && run < count);
            next += gap;
            emit(next, run + 1);
            next += run + 1;
            count -= run + 1;
        }
    }

    Packed(const Format &f, const Bytes &file) : faces(f.faces) {
        auto n = ZSTD_getFrameContentSize(file.data(), file.size());
        require(n >= sizeof f && n <= 256 * 1024 * 1024);
        raw.resize(n);
        require(ZSTD_decompress(raw.data(), n, file.data(), file.size()) == n);
        require(!memcmp(raw.data(), &f, sizeof f));
        auto data = from(sizeof f);
        for (Word i = 0; i < f.regions * f.passes; i++) {
            offsets.push_back(n - data.size());
            runs(data, [](Word, Word) {});
        }
        require(data.empty());
    }

    string_view from(size_t offset) const {
        return {reinterpret_cast<const char *>(raw.data() + offset),
                raw.size() - offset};
    }

    Word count(size_t slot) const {
        auto data = from(offsets.at(slot));
        return number(data);
    }

    FaceList get(size_t slot) const {
        auto data = from(offsets.at(slot));
        FaceList list;
        auto header = data;
        list.reserve(number(header));
        runs(data, [&](Word first, Word count) {
            for (Word i = 0; i < count; i++)
                list.push_back(first + i);
        });
        return list;
    }
};

inline Bytes readFile(const string &path) {
    ifstream f(path, ios::binary | ios::ate);
    auto n = f.tellg();
    if (n < 1 || n > 256 * 1024 * 1024) throw runtime_error("Invalid file " + path);
    Bytes data(n);
    f.seekg(0);
    f.read((char *)data.data(), n);
    require(f.good());
    return data;
}
}
