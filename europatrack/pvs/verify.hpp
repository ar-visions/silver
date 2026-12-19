#pragma once
#include "lists.hpp"
const char *sumShader = R"(
#version 450
layout(local_size_x=256) in;
layout(std430,binding=11) buffer Sizes {uint offsets[];};
layout(std430,binding=10) writeonly buffer Command {uint n,instances,offset,vertex,first,walls;};
layout(location=0) uniform uint count;
layout(location=1) uniform uint wall;
shared uint size[256];
void main(){
    uint lane=gl_LocalInvocationID.x;
    uint base=0;
    for(uint i=0;i<count;i+=256){
        uint k=i+lane;
        uint add=k<count?offsets[k]:0;
        size[lane]=add;
        barrier();
        for(uint step=1;step<256;step*=2u){
            uint extra=lane>=step?size[lane-step]:0;
            barrier();
            size[lane]+=extra;
            barrier();
        }
        if(k<count)offsets[k]=base+size[lane]-add;
        if(k==wall&&k<count)walls=base+size[lane]-add;
        base+=size[255];
        barrier();
    }
    if(lane==0){n=3*base;instances=1;offset=0;vertex=0;first=0;if(wall==count)walls=base;}
}
)";
// Preserve draw order for faces at equal depth.
const char *compactShader = R"(
#version 450
layout(local_size_x=256) in;
layout(std430,binding=0) readonly buffer Mask {uint seen[];};
layout(std430,binding=2) readonly buffer Index {uint ids[];};
layout(std430,binding=5) writeonly buffer Map {uint source[];};
layout(std430,binding=8) readonly buffer Chunks {uvec2 chunks[];};
layout(std430,binding=9) writeonly buffer Output {uint outputIds[];};
layout(std430,binding=11) buffer Sizes {uint offsets[];};
layout(location=0) uniform bool countOnly;
shared uint total[256];
void main(){
    uint group=gl_WorkGroupID.x;
    uint lane=gl_LocalInvocationID.x;
    uvec2 span=chunks[group];
    uint base=(span.x&~31u)+32u*lane;
    uint word=0;
    if(base<span.y){
        word=seen[base>>5];
        if(base<span.x)word &= ~0u<<(span.x-base);
        if(base+32u>span.y)word &= (1u<<(span.y-base))-1u;
    }
    uint count=bitCount(word);
    total[lane]=count;
    barrier();
    for(uint d=1;d<256;d*=2u){
        uint extra=lane>=d?total[lane-d]:0;
        barrier();
        total[lane]+=extra;
        barrier();
    }
    if(countOnly){
        if(lane==255)offsets[group]=total[lane];
        return;
    }
    uint dst=offsets[group]+total[lane]-count;
    for(;word!=0;word&=word-1u){
        uint f=base+findLSB(word);
        source[dst]=f;
        outputIds[3*dst]=ids[3*f];
        outputIds[3*dst+1]=ids[3*f+1];
        outputIds[3*dst+2]=ids[3*f+2];
        dst++;
    }
}
)";

const char *remap = R"(
#version 450
layout(std430,binding=5) readonly buffer Original {uint face[];};
layout(location=0) out uint code;
void main(){code=face[gl_PrimitiveID]+1u;}
)";
// Keep a face if any covered block may have a gap.
const char *reduceDepth = R"(
#version 450
layout(local_size_x=8,local_size_y=8) in;
layout(binding=0) uniform sampler2D depth;
layout(std430,binding=4) writeonly buffer Depths {float farthest[];};
layout(location=0) uniform ivec2 dim;
float block(ivec2 p){
    vec4 z=textureGather(depth,vec2(p)/vec2(textureSize(depth,0)));
    return max(max(z.x,z.y),max(z.z,z.w));
}
void main(){
    ivec2 p=ivec2(gl_GlobalInvocationID.xy);
    if(any(greaterThanEqual(p,dim)))return;
    ivec2 q=p*4+1;
    float a=max(block(q),block(q+ivec2(2,0)));
    float b=max(block(q+ivec2(0,2)),block(q+2));
    farthest[p.y*dim.x+p.x]=.08*520./(520.-max(a,b)*519.92);
}
)";
const char *testFaces = R"(
#version 450
layout(local_size_x=256) in;
layout(std430,binding=0) buffer Mask {uint seen[];};
layout(std430,binding=1) readonly buffer Positions {vec4 pos[];};
layout(std430,binding=2) readonly buffer Index {uint ids[];};
layout(std430,binding=3) readonly buffer Starts {uint base[];};
layout(std430,binding=4) readonly buffer Depths {float farthest[];};
layout(location=0) uniform vec3 eye;
layout(location=1) uniform vec3 right;
layout(location=2) uniform vec3 up;
layout(location=3) uniform vec3 forward;
layout(location=4) uniform ivec2 bounds;
layout(location=5) uniform uint count;
vec3 project(uint i){
    vec3 v=pos[ids[i]].xyz-eye;
    return vec3(dot(v,right),dot(v,up),dot(v,forward));
}
bool visible(uint i){
    vec3 a=project(i),b=project(i+1),c=project(i+2);
    vec3 lo=min(a,min(b,c)),hi=max(a,max(b,c));
    float nearZ=lo.z-.01;
    float farZ=hi.z+.01;
    if(farZ<.08||nearZ>520.||any(greaterThan(max(lo.xy,-hi.xy),vec2(farZ))))
        return false;
    if(nearZ<.08)return true;
    vec2 x=a.xy/a.z,y=b.xy/b.z,z=c.xy/c.z;
    vec2 scale=vec2(bounds)*.5;
    vec2 low=(min(x,min(y,z))+1.)*scale;
    vec2 high=(max(x,max(y,z))+1.)*scale;
    ivec2 first=max(ivec2(0),ivec2(ceil(low-.52)));
    ivec2 last=min(bounds-1,ivec2(floor(high-.48)));
    if(any(greaterThan(first,last)))return false;
    first/=4; last/=4;
    ivec2 size=last-first+1;
    if(size.x*size.y>64)return true;
    for(int v=first.y;v<=last.y;v++)
        for(int u=first.x;u<=last.x;u++)
            if(farthest[v*(bounds.x/4)+u]>=nearZ-.4)return true;
    return false;
}
void main(){
    uint i=base[gl_WorkGroupID.x]+gl_LocalInvocationIndex;
    if(i<count&&visible(i*3u))atomicOr(seen[i>>5],1u<<(i&31u));
}
)";
const char *compareCode = R"(
#version 450
layout(local_size_x=16,local_size_y=16) in;
layout(binding=0,r32ui) readonly uniform uimage2D frame;
layout(binding=1,r32ui) readonly uniform uimage2D original;
layout(binding=0) uniform sampler2D depth;
layout(binding=1) uniform sampler2D before;
layout(std430,binding=6) buffer Counts {uint pixels,lost,errors,wrong;};
layout(std430,binding=7) readonly buffer Seed {uint seed[];};
layout(location=0) uniform ivec2 bounds;
shared uint covered,miss;
void main(){
    if(gl_LocalInvocationIndex==0){covered=0;miss=0;}
    barrier();
    ivec2 p=ivec2(gl_GlobalInvocationID.xy);
    if(all(lessThan(p,bounds))){
        uint id=imageLoad(original,p).x;
        if(id!=0u){
            uint f=id-1u;
            atomicAdd(covered,1);
            if((seed[f>>5]&(1u<<(f&31u)))==0u)atomicAdd(miss,1);
        }
        if(imageLoad(frame,p).x!=id)atomicAdd(errors,1);
        if(texelFetch(depth,p,0).x!=texelFetch(before,p,0).x)atomicAdd(wrong,1);
    }
    barrier();
    if(gl_LocalInvocationIndex==0){
        if(covered>0)atomicAdd(pixels,covered);
        if(miss>0)atomicAdd(lost,miss);
    }
}
)";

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
               "After checking, %ld ID and %ld depth differences across %ld pixels. "
               "GPU time to prepare the depth-checked list %.3f ms, or %.3f ms for "
               "visible triangles only\n",
               name, lost, pixels, fail, wrong, total, gpu / n, minimum / n);
    }
};
struct Verify {
    Renderer &gpu;
    Surface full{3072, 1728};
    GLuint indexed, depthTest, reduce, compare;
    GLuint blocks, depths, temp, map, stats, seed;
    GLuint sum, sizes, scatter, chunks, commands, finalDraw;
    struct Draw {
        Word n, instances, offset, vertex, first, walls;
    };
    Word cliffStart;
    vector<Word> starts, selected;
    vector<array<Word, 2>> slices;
    ListBits mask;
    Verify(Renderer &r) : gpu(r), mask(r.scene.words()) {
        indexed = program({{GL_VERTEX_SHADER, vertex}, {GL_FRAGMENT_SHADER, remap}});
        depthTest = program({{GL_COMPUTE_SHADER, testFaces}});
        reduce = program({{GL_COMPUTE_SHADER, reduceDepth}});
        compare = program({{GL_COMPUTE_SHADER, compareCode}});
        blocks = buffer((r.scene.faces() + 255) / 256 * 4);
        depths = buffer(3072 * 1728 / 16 * 4);
        temp = buffer(r.scene.indices.size() * 4);
        map = buffer(r.scene.faces() * 4);
        stats = buffer(16);
        seed = buffer(mask.size() * 4);
        int limit = 1 + r.scene.faces() / 8192;
        for (auto &part : r.scene.sections)
            limit += part.obj.sight->tiles->n;
        chunks = buffer(limit * 8);
        sizes = buffer((limit + 1) * 4);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 11, sizes);
        sum = program({{GL_COMPUTE_SHADER, sumShader}});
        commands = buffer(sizeof(Draw));
        finalDraw = buffer(sizeof(Draw));
        scatter = program({{GL_COMPUTE_SHADER, compactShader}});
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 8, chunks);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 9, temp);
        GLuint data[] = {r.storage, r.positions, r.original, blocks,
                         depths,    map,         stats,      seed};
        for (int i = 0; i < 8; i++)
            glBindBufferBase(GL_SHADER_STORAGE_BUFFER, i, data[i]);
        glok();
    }
    void compact(GLuint source, GLuint output) {
        glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);

        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, source);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 10, output);
        glUseProgram(scatter);
        glUniform1i(0, 1);
        glDispatchCompute(slices.size(), 1, 1);
        glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
        glUseProgram(sum);
        glUniform1ui(0, slices.size());
        glUniform1ui(1, cliffStart);
        glDispatchCompute(1, 1, 1);
        glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
        glUseProgram(scatter);
        glUniform1i(0, 0);
        glDispatchCompute(slices.size(), 1, 1);
        glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_ELEMENT_ARRAY_BARRIER_BIT |
                        GL_COMMAND_BARRIER_BIT);
        glVertexArrayElementBuffer(gpu.vao, temp);
        glBindBuffer(GL_DRAW_INDIRECT_BUFFER, output);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, gpu.storage);
    }
    void paint(const View &v) {
        glUseProgram(indexed);
        projection(v);
        if (!slices.empty())
            glDrawElementsIndirect(GL_TRIANGLES, GL_UNSIGNED_INT, nullptr);
    }
    void openRegion(const FaceList &faces) {
        fill(mask.begin(), mask.end(), 0);
        for (auto id : faces)
            mask[id / 32] |= 1u << (id & 31);
        glNamedBufferSubData(seed, 0, mask.size() * 4, mask.data());
    }
    void prepare(const Ranges &runs) {
        starts.clear();
        slices.clear();
        for (auto [first, n] : runs.spans) {
            for (int i = first; i < first + n;) {
                int end = min(first + n, ((i / 8192) + 1) * 8192);
                slices.push_back({Word(i), Word(end)});
                i = end;
            }
            for (int i = first / 256; i < (first + n + 255) / 256; i++)
                starts.push_back(i * 256);
        }
        sort(starts.begin(), starts.end());
        starts.erase(unique(starts.begin(), starts.end()), starts.end());
        cliffStart = slices.size();
        if (gpu.scene.passes == 2) {
            int wall = gpu.scene.sections.back().first;
            for (int j = 0; j < int(slices.size()); j++)
                if (slices[j][0] >= Word(wall)) {
                    cliffStart = j;
                    break;
                }
        }
        glNamedBufferSubData(blocks, 0, starts.size() * 4, starts.data());
        glNamedBufferSubData(chunks, 0, slices.size() * 8, slices.data());
    }
    void correct(const View &view, int w, int h) {
        gpu.frame.start(w, h);
        paint(view);
        gpu.frame.read(0);
        glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);
        glUseProgram(reduce);
        glUniform2i(0, w / 4, h / 4);
        glDispatchCompute((w + 31) / 32, (h + 31) / 32, 1);
        clear(gpu.storage);
        glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
        glUseProgram(depthTest);
        projection(view);
        glUniform2i(4, w, h);
        glUniform1ui(5, gpu.scene.faces());
        glDispatchCompute(starts.size(), 1, 1);
    }
    void gather(const Ranges &ranges) {
        selected.clear();
        for (auto [first, n] : ranges.spans)
            scanWords(gpu.bits, first, first + n,
                      [&](Word id) { selected.push_back(id); });
    }
    void check(Trial &t, const Shot &s, int p, const FaceList &faces, bool sampled,
               int width) {
        const View &v = s.view[p];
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
        full.start(w, h);
        gpu.reference(runs, v);
        full.read(1);
        prepare(runs);
        Draw final{};
        bool blended = p && gpu.scene.layeredReflection;
        if (sampled) {
            compact(seed, commands);
            if (blended) {
                correct(v, w, h);
                compact(gpu.storage, commands);
            }
            gpu.frame.start(w, h);
            paint(v);
        } else {
            GLuint timers[3];
            glGenQueries(3, timers);
            glQueryCounter(timers[0], GL_TIMESTAMP);
            compact(seed, commands);
            correct(v, w, h);
            compact(gpu.storage, commands);
            glQueryCounter(timers[1], GL_TIMESTAMP);
            gpu.frame.start(w, h);
            paint(v);
            glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
            clear(gpu.storage);
            gpu.mark(w, h);
            compact(gpu.storage, finalDraw);
            glQueryCounter(timers[2], GL_TIMESTAMP);
            gpu.frame.start(w, h);
            paint(v);
            GLuint64 ns[3];
            for (int i = 0; i < 3; i++)
                glGetQueryObjectui64v(timers[i], GL_QUERY_RESULT, ns + i);
            glDeleteQueries(3, timers);
            t.gpu += (ns[1] - ns[0]) * 1.e-6;
            t.minimum += (ns[2] - ns[0]) * 1.e-6;
            Draw b;
            glGetNamedBufferSubData(commands, 0, sizeof b, &b);
            t.guarded += b.n / 3;
            t.guardedWalls += b.n / 3 - b.walls;
            glGetNamedBufferSubData(finalDraw, 0, sizeof final, &final);
        }
        gpu.frame.read(0);
        clear(stats);
        glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT |
                        GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
        glUseProgram(compare);
        glUniform2i(0, w, h);
        glDispatchCompute((w + 15) / 16, (h + 15) / 16, 1);
        clear(gpu.storage);
        gpu.mark(w, h);
        gpu.fetch();
        Word out[4];
        glGetNamedBufferSubData(stats, 0, 16, out);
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
        gather(runs);
        if (!sampled) require(final.n == 3 * selected.size());
        t.visible += selected.size();
        t.seenWalls += walls(selected);
        for (Word id : selected) {
            bool missing = !(mask[id / 32] & (1u << (id & 31)));
            if (sampled && missing) require(!gpu.scene.solid(id, p));
            t.missing += missing;
        }
        glok();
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
                                throw runtime_error("Reflected lava cannot hide scenery");
                    openRegion(active);
                }
                check(trial, s, p, active, sampled, width);
            }
            trial.report(p, sampled);
        }
    }
};
