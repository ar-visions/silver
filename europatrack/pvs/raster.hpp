#pragma once
#include "sweep.hpp"
#define GL_GLEXT_PROTOTYPES
#define EGL_EGLEXT_PROTOTYPES
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GL/glcorearb.h>
#include <cstdio>
#include <cstring>
#include <cstdlib>
void check(bool ok, const char *msg) {
    if (!ok) {
        fprintf(stderr, "Failed to %s. EGL code %x\n", msg, eglGetError());
        exit(2);
    }
}
struct Screen {
    EGLDisplay display;
    EGLContext ctx;
    Screen() {
        auto query = (PFNEGLQUERYDEVICESEXTPROC)eglGetProcAddress("eglQueryDevicesEXT");
        EGLDeviceEXT devices[8];
        EGLint n = 0;
        check(query && query(8, devices, &n), "find graphics devices");
        for (int i = 0; i < n; i++) {
            display =
                eglGetPlatformDisplay(EGL_PLATFORM_DEVICE_EXT, devices[i], nullptr);
            if (!eglInitialize(display, nullptr, nullptr)) continue;
            if (!strstr(eglQueryString(display, EGL_VENDOR), "NVIDIA")) {
                eglTerminate(display);
                continue;
            }
            check(eglBindAPI(EGL_OPENGL_API), "select OpenGL");
            const EGLint spec[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT,
                                   EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_NONE};
            EGLConfig conf;
            EGLint count = 0;
            check(eglChooseConfig(display, spec, &conf, 1, &count) && count,
                  "choose offscreen drawing");
            const EGLint attrs[] = {EGL_CONTEXT_MAJOR_VERSION, 4,
                                    EGL_CONTEXT_MINOR_VERSION, 5, EGL_NONE};
            ctx = eglCreateContext(display, conf, EGL_NO_CONTEXT, attrs);
            check(ctx != EGL_NO_CONTEXT, "start graphics");
            check(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx),
                  "start offscreen drawing");
            printf("Rendering with %s on %s\n", glGetString(GL_VERSION),
                   glGetString(GL_RENDERER));
            return;
        }
        check(false, "find an NVIDIA device");
    }
    ~Screen() {
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, ctx);
        eglTerminate(display);
    }
};
void glok() {
    auto e = glGetError();
    if (e) {
        fprintf(stderr, "OpenGL error %x\n", e);
        exit(2);
    }
}
GLuint program(initializer_list<pair<GLenum, const char *>> stages) {
    auto p = glCreateProgram();
    for (auto [kind, src] : stages) {
        auto sh = glCreateShader(kind);
        glShaderSource(sh, 1, &src, nullptr);
        glCompileShader(sh);
        GLint ok = 0;
        glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            char msg[4096];
            glGetShaderInfoLog(sh, 4096, nullptr, msg);
            fprintf(stderr, "%s\n", msg);
            exit(2);
        }
        glAttachShader(p, sh);
        glDeleteShader(sh);
    }
    glLinkProgram(p);
    GLint ok;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char msg[4096];
        glGetProgramInfoLog(p, 4096, nullptr, msg);
        fprintf(stderr, "%s\n", msg);
        exit(2);
    }
    return p;
}
void vectorUniform(int location, V v) {
    glUniform3f(location, v.x, v.y, v.z);
}

using Word = uint32_t;
using ListBits = vector<Word>;

GLuint buffer(size_t bytes, const void *data = nullptr) {
    GLuint b;
    glCreateBuffers(1, &b);
    glNamedBufferData(b, bytes, data, data ? GL_STATIC_DRAW : GL_DYNAMIC_COPY);
    return b;
}
void clear(GLuint buf) {
    Word zero = 0;
    glClearNamedBufferData(buf, GL_R32UI, GL_RED_INTEGER, GL_UNSIGNED_INT, &zero);
}
void projection(const View &v) {
    vectorUniform(0, v.eye);
    vectorUniform(1, v.right * v.scaleX);
    vectorUniform(2, v.up * v.scaleY);
    vectorUniform(3, v.fwd);
}
struct Surface {
    GLuint fbo, id, depth;
    Surface(int w, int h) {
        glCreateFramebuffers(1, &fbo);
        glCreateTextures(GL_TEXTURE_2D, 1, &id);
        glTextureStorage2D(id, 1, GL_R32UI, w, h);
        glNamedFramebufferTexture(fbo, GL_COLOR_ATTACHMENT0, id, 0);
        glCreateTextures(GL_TEXTURE_2D, 1, &depth);
        glTextureStorage2D(depth, 1, GL_DEPTH_COMPONENT32F, w, h);
        glTextureParameteri(depth, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTextureParameteri(depth, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glNamedFramebufferTexture(fbo, GL_DEPTH_ATTACHMENT, depth, 0);
        check(glCheckNamedFramebufferStatus(fbo, GL_FRAMEBUFFER) ==
                  GL_FRAMEBUFFER_COMPLETE,
              "prepare visibility buffers");
    }
    void start(int w, int h) {
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glViewport(0, 0, w, h);
        glScissor(0, 0, w, h);
        Word zero[4] = {};
        glClearBufferuiv(GL_COLOR, 0, zero);
        glClear(GL_DEPTH_BUFFER_BIT);
    }
    void read(int slot) {
        glBindImageTexture(slot, id, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32UI);
        glBindTextureUnit(slot, depth);
    }
};

const char *vertex = R"(
#version 450
layout(location=0) in vec3 position;
layout(location=0) uniform vec3 eye;
layout(location=1) uniform vec3 right;
layout(location=2) uniform vec3 up;
layout(location=3) uniform vec3 forward;
void main(){
    vec3 v=position-eye;
    float d=dot(v,forward);
    float z=(520.08*d-2.*.08*520.)/519.92;
    gl_Position=vec4(dot(v,right),dot(v,up),z,d);
}
)";
// Zero is empty. A face keeps its ID across draws.
const char *direct = R"(
#version 450
layout(location=4) uniform uint first;
layout(location=0) out uint code;
void main(){code=first+uint(gl_PrimitiveID)+1u;}
)";
const char *identify = R"(
#version 450
layout(local_size_x=16,local_size_y=16) in;
layout(binding=0,r32ui) readonly uniform uimage2D frame;
layout(std430,binding=0) buffer Data {uint seen[];};
layout(location=0) uniform ivec2 bounds;
void main(){
    ivec2 p=ivec2(gl_GlobalInvocationID.xy);
    if(any(greaterThanEqual(p,bounds)))return;
    uint id=imageLoad(frame,p).x;
    if(id!=0u){
        uint i=id-1;
        atomicOr(seen[i>>5],1u<<(i&31u));
    }
}
)";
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
struct Renderer {
    const Scene &scene;
    Surface frame{3072, 1728};
    GLuint vao, positions, original, storage, draw, scan;
    ListBits bits;
    Renderer(const Scene &s) : scene(s), bits(s.words()) {
        draw = program({{GL_VERTEX_SHADER, vertex}, {GL_FRAGMENT_SHADER, direct}});
        scan = program({{GL_COMPUTE_SHADER, identify}});
        positions = buffer(s.vertices.size() * sizeof(Q), s.vertices.data());
        original = buffer(s.indices.size() * sizeof(Word), s.indices.data());
        storage = buffer(bits.size() * sizeof(Word));
        glCreateVertexArrays(1, &vao);
        glVertexArrayVertexBuffer(vao, 0, positions, 0, sizeof(Q));
        glEnableVertexArrayAttrib(vao, 0);
        glVertexArrayAttribFormat(vao, 0, 3, GL_FLOAT, GL_FALSE, 0);
        glVertexArrayAttribBinding(vao, 0, 0);
        glBindVertexArray(vao);
        glEnable(GL_DEPTH_TEST);
        glEnable(GL_SCISSOR_TEST);
        glFinish();
        glok();
    }
    void reference(const Ranges &runs, const View &v) {
        glUseProgram(draw);
        projection(v);
        glVertexArrayElementBuffer(vao, original);
        for (auto [first, n] : runs.spans) {
            glUniform1ui(4, first);
            glDrawElements(GL_TRIANGLES, n * 3, GL_UNSIGNED_INT,
                           (void *)(uintptr_t(first) * 12));
        }
    }
    void mark(int w, int h) {
        frame.read(0);
        glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT |
                        GL_SHADER_STORAGE_BARRIER_BIT);
        glUseProgram(scan);
        glUniform2i(0, w, h);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, storage);
        glDispatchCompute((w + 15) / 16, (h + 15) / 16, 1);
    }
    void fetch() {
        glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
        glGetNamedBufferSubData(storage, 0, bits.size() * 4, bits.data());
        glok();
    }
    Lists bake(const vector<Shot> &shots, int width) {
        int views = shots.size() / 64;
        Lists cache;
        for (int region = 0; region < 64; region++)
            for (int p = 0; p < scene.passes; p++) {
                int w = p ? min(832, width) : width, h = w * 9 / 16;
                clear(storage);
                for (int i = 0; i < views; i++) {
                    auto &s = shots[region * views + i];
                    assert(region == s.region);
                    frame.start(w, h);
                    reference(scene.ranges(s, p), s.view[p]);
                    mark(w, h);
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
