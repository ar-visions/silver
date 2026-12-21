#pragma once
#include "sweep.hpp"
#include "device.hpp"

using Word = uint32_t;
using ListBits = vector<Word>;

struct Span {
    int first, count;
};
struct Ranges {
    vector<Span> spans;
    int count = 0;
    void add(int first, int n, bool sameMesh) {
        if (sameMesh && !spans.empty() &&
            spans.back().first + spans.back().count == first)
            spans.back().count += n;
        else
            spans.push_back({first, n});
        count += n;
    }
};
struct Section {
    Object obj;
    int first, end;
    bool grid;
};
struct Scene {
    vector<Section> sections;
    vector<Q> vertices;
    vector<Word> indices;
    vector<Region> layout;
    int passes;
    bool layeredReflection;
    int faces() const { return indices.size() / 3; }
    int words() const { return (faces() + 31) / 32; }
    Scene(Track &track)
        : layout(regions(track.road)), passes(track.mirror ? 2 : 1),
          layeredReflection(track.road->io) {
        size_t points = 0, refs = 0;
        for (auto &obj : track.objects) {
            points += obj.mesh->vertex->n / obj.mesh->stride;
            refs += obj.mesh->index->n;
        }
        if (refs > 0x7fffffffu) throw runtime_error("Too many triangles");
        vertices.reserve(points);
        indices.reserve(refs);
        auto add = [&](const string &name) {
            for (auto &obj : track.objects)
                if (obj.name == name) {
                    auto m = obj.mesh;
                    int first = faces();
                    Word base = vertices.size();
                    for (int i = 0; i < m->vertex->n / m->stride; i++) {
                        auto p = m->pos(i);
                        vertices.push_back({p.x, p.y, p.z, 1});
                    }
                    for (int i = 0; i < m->index->n; i++)
                        indices.push_back(base + m->index->data[i]);
                    sections.push_back({obj, first, faces(), track.mirror});
                }
        };
        if (track.mirror) {
            add("frames");
            add("banks");
            add("floor");
            add("cliffs");
        } else {
            add("rift");
            add("banks");
            add("frames");
        }
        assert(sections.size() == track.objects.size());
    }
    // Earlier colours survive under the blended lava.
    bool solid(Word face, int pass) const {
        return !pass || !layeredReflection || face < Word(sections.back().first);
    }

    Ranges ranges(const Shot &s, int pass) const {
        Ranges out;
        for (auto &mesh : sections) {
            if (pass && !mesh.obj.mirror) continue;
            bool sameMesh = false;
            auto t = mesh.obj.sight->tiles;
            bool reverse = mesh.grid && s.view[0].fwd.y < 0;
            for (int i = 0; i < t->n; i++) {
                auto &tile = t->data[reverse ? t->n - 1 - i : i];
                if (!s.view[0].inside(tile) &&
                    !(mesh.obj.mirror && s.view[1].inside(tile)))
                    continue;
                out.add(mesh.first + tile.first / 3, tile.count / 3, sameMesh);
                sameMesh = true;
            }
        }
        return out;
    }
};
using FaceList = vector<Word>;
using Lists = vector<FaceList>;
template <class Write>
void scanWords(const ListBits &bits, int first, int end, Write emit) {
    for (int i = first >> 5; i < (end + 31) >> 5; i++) {
        Word w = bits[i];
        if (i == first >> 5) w &= ~0u << (first & 31);
        if (i == end >> 5) w &= (1u << (end & 31)) - 1;
        for (; w; w &= w - 1)
            emit(i * 32 + countr_zero(w));
    }
}

// Match the camera block used by the game's depth check.
struct Camera {
    array<Q, 4> view;
    Q lens;
    Word width, height, groups, first;
    Word ends[4], bases[4];

    void project(const View &v, int w, int h) {
        auto a = v.right, b = v.up, c = v.fwd;
        view = {Q{a.x, b.x, -c.x, 0}, Q{a.y, b.y, -c.y, 0}, Q{a.z, b.z, -c.z, 0},
                Q{-dot(v.eye, a), -dot(v.eye, b), dot(v.eye, c), 1}};
        float z = farPlane / (.08f - farPlane);
        lens = {v.scaleX, v.scaleY, z, .08f * z};
        width = w;
        height = h;
    }
};
static_assert(sizeof(Camera) == 128 && offsetof(Camera, groups) == 88);

struct Renderer {
    const Scene &scene;
    Device device;
    Pipelines pipes{*device.dev};
    vk::CommandBuffer cmd = device.cmd;
    Surface frame{device, *pipes.pass};
    ListBits bits;
    Buffer positions, original, storage, download;
    Camera camera{};

    Renderer(const Scene &s)
        : scene(s), bits(s.words()),
          positions(device, s.vertices.size() * sizeof(Q),
                    Usage::eStorageBuffer | Usage::eTransferDst),
          original(device, s.indices.size() * sizeof(Word),
                   Usage::eStorageBuffer | Usage::eTransferDst),
          storage(device, bits.size() * sizeof(Word),
                  Usage::eStorageBuffer | Usage::eTransferDst | Usage::eTransferSrc),
          download(device, storage.bytes, Usage::eTransferDst,
                   VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT) {
        positions.upload(device, s.vertices);
        original.upload(device, s.indices);
        pipes.bind(0, positions);
        pipes.bind(1, original);
        pipes.bind(2, storage);
        pipes.bind(4, frame.depth);
        pipes.bind(11, frame.id);
    }

    void begin() {
        device.begin();
        for (auto kind :
             {vk::PipelineBindPoint::eCompute, vk::PipelineBindPoint::eGraphics})
            cmd.bindDescriptorSets(kind, *pipes.layout, 0, pipes.set, {});
    }

    void push() {
        cmd.pushConstants(*pipes.layout, Shader::eVertex | Shader::eCompute, 0,
                          sizeof(camera), &camera);
    }

    void start(Surface &surface) {
        vk::ClearValue clear[2]{};
        clear[1].depthStencil = vk::ClearDepthStencilValue(1.f, 0);
        vk::Rect2D rect({0, 0}, {camera.width, camera.height});
        cmd.beginRenderPass({*pipes.pass, *surface.frame, rect, clear},
                            vk::SubpassContents::eInline);
        cmd.setViewport(0, vk::Viewport(0, 0, camera.width, camera.height, 0, 1));
        cmd.setScissor(0, rect);
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipes.draw);
    }

    void reference(Surface &dst, const Ranges &runs) {
        push();
        start(dst);
        for (auto [first, n] : runs.spans) cmd.draw(n * 3, 1, first * 3, 0);
        finish();
    }

    void finish() {
        cmd.endRenderPass();
        barrier();
    }

    void barrier() {
        vk::MemoryBarrier order(Access::eMemoryWrite,
                                Access::eMemoryRead | Access::eMemoryWrite);
        cmd.pipelineBarrier(Stage::eAllCommands, Stage::eAllCommands, {}, order, {},
                            {});
    }

    void clear(const Buffer &b) {
        cmd.fillBuffer(b.handle, 0, b.bytes, 0);
        barrier();
    }

    void dispatch(const vk::UniquePipeline &pipe, Word x, Word y = 1) {
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *pipe);
        cmd.dispatch(x, y, 1);
        barrier();
    }

    void pixels(const vk::UniquePipeline &pipe) {
        dispatch(pipe, (camera.width + 15) / 16, (camera.height + 15) / 16);
    }

    void fetch() {
        cmd.copyBuffer(storage.handle, download.handle,
                       vk::BufferCopy(0, 0, storage.bytes));
        vk::MemoryBarrier ready(Access::eTransferWrite, Access::eHostRead);
        cmd.pipelineBarrier(Stage::eTransfer, Stage::eHost, {}, ready, {}, {});
        device.submit();
        download.read(bits.data(), download.bytes);
    }

    Lists bake(const vector<Shot> &shots, int width) {
        int views = shots.size() / 64;
        Lists cache;
        for (int region = 0; region < 64; region++)
            for (int p = 0; p < scene.passes; p++) {
                int w = p ? min(832, width) : width, h = w * 9 / 16;
                begin();
                clear(storage);
                for (int i = 0; i < views; i++) {
                    auto &s = shots[region * views + i];
                    assert(region == s.region);
                    if (i && i % 16 == 0) {
                        device.submit();
                        begin();
                    }
                    camera.project(s.view[p], w, h);
                    reference(frame, scene.ranges(s, p));
                    pixels(pipes.mark);
                }
                fetch();
                auto &list = cache.emplace_back();
                scanWords(bits, 0, scene.faces(), [&](Word face) {
                    if (scene.solid(face, p)) list.push_back(face);
                });
            }
        return cache;
    }
};
