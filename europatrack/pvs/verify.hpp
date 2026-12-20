#pragma once
#include "lists.hpp"
struct Trial {
    long samples = 0, submitted = 0, baked = 0, guarded = 0, visible = 0, missing = 0;
    long pixels = 0, total = 0, lost = 0, wrong = 0, fail = 0;
    long originalWalls = 0, guardedWalls = 0, seenWalls = 0, seedWalls = 0;
    double gpu = 0, minimum = 0;
    void report(int p, bool sampled) const {
        const char *name = p ? "Reflection" : "Main";
        if (sampled) {
            printf("%s matched all %ld sampled views across %ld pixels.\n", name,
                   samples, total);
            return;
        }
        double n = samples;
        printf("%s, %ld views. Mean triangles in original tiles %.2f, "
               "baked %.2f, depth checked %.2f, visible %.2f, missing from bake %.2f\n",
               name, samples, submitted / n, baked / n, guarded / n, visible / n,
               missing / n);
        if (originalWalls)
            printf("%s wall triangles in original tiles %.2f, baked %.2f, "
                   "depth checked %.2f, visible %.2f\n",
                   name, originalWalls / n, seedWalls / n, guardedWalls / n,
                   seenWalls / n);
        printf("%s bake alone missed %ld of %ld covered pixels. "
               "After checking, %ld ID and %ld depth differences across %ld pixels.\n",
               name, lost, pixels, fail, wrong, total);
        if (minimum)
            printf("GPU time to prepare the depth-checked list %.3f ms, or %.3f ms "
                   "for visible triangles only\n",
                   gpu / n, minimum / n);
        else
            puts("GPU timestamps are unavailable.");
    }
};

struct Verify {
    Renderer &gpu;
    Device &device;
    Pipelines &pipes;
    vk::CommandBuffer cmd;
    Surface full;
    using Batch = array<Word, 2>;
    using Counts = array<vk::DrawIndexedIndirectCommand, 2>;
    vector<Batch> batches;
    ListBits mask;
    FaceList selected;
    Buffer groups, depths, masks, offsets, output, seed, stats, results;

    static size_t capacityFor(const Scene &s) {
        size_t limit = s.faces() / 256;
        for (auto &part : s.sections) limit += part.obj.sight->tiles->n;
        return limit;
    }

    explicit Verify(Renderer &r)
        : gpu(r), device(r.device), pipes(r.pipes), cmd(r.cmd),
          full(device, *pipes.pass), mask(r.scene.words()),
          groups(device, capacityFor(r.scene) * sizeof(Batch), Usage::eStorageBuffer,
                 VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT),
          depths(device, capacity.width * capacity.height / 4),
          masks(device, capacityFor(r.scene) * 8 * sizeof(Word)),
          offsets(device, (capacityFor(r.scene) + 1) * sizeof(Word)),
          output(device, 4 * sizeof(vk::DrawIndexedIndirectCommand) + r.original.bytes,
                 Usage::eStorageBuffer | Usage::eIndexBuffer | Usage::eIndirectBuffer |
                     Usage::eTransferSrc),
          seed(device, r.storage.bytes, Usage::eStorageBuffer,
               VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT),
          stats(device, 4 * sizeof(Word),
                Usage::eStorageBuffer | Usage::eTransferSrc | Usage::eTransferDst),
          results(device, 2 * sizeof(Counts) + stats.bytes, Usage::eTransferDst,
                  VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT) {
        pipes.bind(3, groups);
        pipes.bind(5, depths);
        pipes.bind(6, masks);
        pipes.bind(7, offsets);
        pipes.bind(8, output);
        pipes.bind(9, seed);
        pipes.bind(10, stats);
        pipes.bind(12, full.id);
        pipes.bind(13, full.depth);
    }

    void openRegion(const FaceList &faces) {
        fill(mask.begin(), mask.end(), 0);
        for (Word id : faces) mask[id / 32] |= 1u << (id % 32);
        seed.write(mask);
    }

    void prepare(const Ranges &runs, int wall) {
        batches.clear();
        auto &cam = gpu.camera;
        cam.ends[0] = 0;
        for (auto [first, n] : runs.spans) {
            for (int i = 0; i < n; i += 256)
                batches.push_back({Word(first + i), Word(min(n - i, 256))});
            if (first < wall) cam.ends[0] = batches.size();
        }
        if (batches.size() * sizeof(Batch) > groups.bytes ||
            batches.size() > device.limits.maxComputeWorkGroupCount[0])
            throw runtime_error("Too many triangle batches for this GPU");
        cam.groups = batches.size();
        cam.ends[1] = cam.ends[2] = cam.ends[3] = cam.groups;
        groups.write(batches);
    }

    void compact() {
        gpu.dispatch(pipes.scan, 1);
        gpu.dispatch(pipes.expand, gpu.camera.groups);
    }

    void select(bool visible) {
        gpu.camera.first = visible;
        gpu.push();
        gpu.dispatch(pipes.select, (gpu.camera.groups + 127) / 128);
        compact();
    }

    void paint() {
        gpu.start(gpu.frame);
        cmd.bindIndexBuffer(output.handle, 0, vk::IndexType::eUint32);
        // Keep wall counts separate without requiring multi-draw.
        constexpr size_t stride = sizeof(vk::DrawIndexedIndirectCommand);
        cmd.drawIndexedIndirect(output.handle, 0, 1, stride);
        cmd.drawIndexedIndirect(output.handle, stride, 1, stride);
        cmd.endRenderPass();
    }

    void correct() {
        paint();
        auto &cam = gpu.camera;
        gpu.dispatch(pipes.reduce, (cam.width + 63) / 64, (cam.height + 31) / 32);
        gpu.dispatch(pipes.test, cam.groups);
        compact();
    }

    void keepCounts(int slot) {
        cmd.copyBuffer(output.handle, results.handle,
                       vk::BufferCopy(0, slot * sizeof(Counts), sizeof(Counts)));
    }

    void collect(Trial &t) {
        device.times(t.gpu, t.minimum);
        Counts guarded, visible;
        results.read(guarded.data(), sizeof(guarded));
        results.read(visible.data(), sizeof(visible), sizeof(guarded));
        t.guarded += (guarded[0].indexCount + guarded[1].indexCount) / 3;
        t.guardedWalls += guarded[1].indexCount / 3;
        require(visible[0].indexCount + visible[1].indexCount == 3 * selected.size());
    }

    void check(Trial &t, const Shot &s, int p, const FaceList &faces, bool sampled,
               int width) {
        int w = p ? min(width, 832) : width, h = w * 9 / 16;
        auto runs = gpu.scene.ranges(s, p);
        int wall =
            gpu.scene.passes == 2 ? gpu.scene.sections.back().first : gpu.scene.faces();
        auto walls = [&](const FaceList &list) {
            return count_if(list.begin(), list.end(), [&](int f) { return f >= wall; });
        };
        t.samples++;
        t.submitted += runs.count;
        t.baked += faces.size();
        for (auto [first, n] : runs.spans)
            t.originalWalls += max(0, first + n - max(first, wall));
        t.seedWalls += walls(faces);

        prepare(runs, wall);
        gpu.camera.project(s.view[p], w, h);
        gpu.begin();
        gpu.reference(full, runs);
        bool blended = p && gpu.scene.layeredReflection;
        if (!sampled) device.stamp(0);
        select(false);
        if (!sampled || blended) correct();
        if (!sampled) {
            device.stamp(1);
            keepCounts(0);
            paint();
            gpu.clear(gpu.storage);
            gpu.pixels(pipes.mark);
            select(true);
            device.stamp(2);
            keepCounts(1);
        }
        paint();
        gpu.clear(stats);
        gpu.pixels(pipes.compare);
        cmd.copyBuffer(stats.handle, results.handle,
                       vk::BufferCopy(0, 2 * sizeof(Counts), stats.bytes));
        gpu.clear(gpu.storage);
        gpu.pixels(pipes.mark);
        gpu.fetch();

        Word out[4];
        results.read(out, sizeof(out), 2 * sizeof(Counts));
        t.pixels += out[0];
        t.total += w * h;
        t.lost += out[1];
        t.fail += out[2];
        t.wrong += out[3];
        if (out[2] || out[3] || (sampled && !blended && out[1])) {
            fprintf(stderr,
                    "Region %d pass %d at %.2f m lost %u IDs, %u depths and %u seed "
                    "pixels\n",
                    s.region, p, s.d, out[2], out[3], out[1]);
            throw runtime_error("View comparison failed");
        }
        selected.clear();
        for (auto [first, n] : runs.spans)
            scanWords(gpu.bits, first, first + n,
                      [&](Word id) { selected.push_back(id); });
        if (!sampled) collect(t);
        t.visible += selected.size();
        t.seenWalls += walls(selected);
        for (Word id : selected) {
            bool missing = !(mask[id / 32] & (1u << (id & 31)));
            if (sampled && missing) require(!gpu.scene.solid(id, p));
            t.missing += missing;
        }
    }
    void test(const vector<Shot> &shots, const Packed &data, int width,
              bool sampled = false) {
        int passes = gpu.scene.passes;
        for (int p = 0; p < passes; p++) {
            Trial trial;
            int region = -1;
            FaceList active;
            for (auto &s : shots) {
                if (region != s.region) {
                    region = s.region;
                    active = data.get(region * passes + p);
                    if (p && gpu.scene.layeredReflection)
                        for (Word id : active)
                            if (!gpu.scene.solid(id, p))
                                throw runtime_error(
                                    "Reflected lava cannot hide scenery");
                    openRegion(active);
                }
                check(trial, s, p, active, sampled, width);
            }
            trial.report(p, sampled);
        }
    }
};
