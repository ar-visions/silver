#pragma once
#include <algorithm>
#include <array>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <utility>
#include <fstream>
#include <span>
#include <bit>
#include <stdexcept>
using namespace std;
using Clock = chrono::steady_clock;
using Stamp = Clock::time_point;
double elapsed(Stamp a) {
    return chrono::duration<double, milli>(Clock::now() - a).count();
}
struct V {
    float x, y, z;
};
struct Q {
    float x, y, z, w;
};
V operator+(V a, V b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}
V operator-(V a, V b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
V operator*(V a, float v) {
    return {a.x * v, a.y * v, a.z * v};
}
float dot(V a, V b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
float len(V v) {
    return sqrtf(dot(v, v));
}
V unit(V v) {
    return v * (1.f / max(1e-8f, len(v)));
}
V cross(V a, V b) {
    return {a.y * b.z - b.y * a.z, a.z * b.x - b.z * a.x, a.x * b.y - b.x * a.y};
}
// Silver records can have unaligned members.
#pragma pack(push, 1)
struct Base {
    void *type;
    uint64_t flags[4];
};
template <typename T> struct List {
    Base base;
    int n, capacity, step;
    T *data;
};
struct Line {
    Base base;
    float edge;
    void *segments, *cover;
    float coverStart, caveRelief;
    void *runs;
    int slots;
    bool rift, breach, coil, io, orbit;
    void *legs;
    float length, fork, join, lip, landing, bottom;
};
struct Canyon {
    Base base;
    void *design;
    bool io, breach, orbit;
    Line *rim, *cave;
    bool rift, coil;
};
struct Course {
    Base base;
    bool io, orbit, rift, breach, classic;
    void *design;
    Canyon *net;
    Line *line;
    float length;
    int sections, samples;
    void *guide, *joints, *ice, *cliffs, *items;
    bool moon, hopper, mars, tharsis, pluto;
};
struct Mesh {
    Base base;
    List<float> *vertex;
    List<uint32_t> *index;
    int stride;
    V pos(int id) const {
        auto p = vertex->data + stride * id;
        return {p[0], p[1], p[2]};
    }
};
struct Kit {
    Base base;
    Mesh *metal, *glass;
};
struct Glacier {
    Base base;
    Canyon *net;
    Mesh *rails, *banks;
    Kit *kit;
    void *items;
};
struct Field {
    Base base;
    void *ice;
    Mesh *floor;
    Canyon *net;
    Mesh *cliffs;
    void *sun;
    Q grid;
};
struct Tile {
    V center;
    float w, radius;
    int first, count;
};
struct Sight {
    Base base;
    List<Tile> *tiles;
    List<int> *spans;
};
#pragma pack(pop)
static_assert(sizeof(Base) == 40 && sizeof(Tile) == 28);
extern "C" {
void au_main_args(int, char **);
void silver_europaplay_initializer();
void *game_new(void *);
void *game_string(const char *);
int game_offset(void *, const char *);
void Au_AF_set_name(void *, const char *);
extern char silver_europaplay_Canyon_i[];
extern char silver_europaplay_RaceLine_i[];
extern char silver_europaplay_Barrier_i[];
extern char silver_europaplay_IceTile_i[];
void Au_hold_members(void *);
extern char silver_europaplay_Course_i[];
extern char silver_europaplay_Glacier_i[];
extern char silver_europaplay_IceMesh_i[];
extern char silver_europaplay_IceField_i[];
extern char silver_europaplay_Sight_i[];
void Course_init(Course *);
void Course_choose(Course *, bool);
float Course_height(Course *, float, float);
V Course_direction(Course *, float, float);
V RaceLine_point(Line *, float);
V RaceLine_floor_direction(Line *, float);
void Glacier_init(Glacier *);
void Glacier_surface(Glacier *);
void IceMesh_init(Mesh *);
void IceField_init(Field *);
void IceField_carve(Field *);
void Sight_init(Sight *);
void Sight_group(Sight *, Mesh *, Q *);
void Sight_along(Sight *, Mesh *);
Mesh *rift_ice(Line *, Mesh *);
Mesh *moon_terrain(Line *);
Mesh *mars_scenery(Line *);
Mesh *pluto_mesh(Course *);
Mesh *pluto_vault(Line *);
bool check_mariner(Course *);
Q rift_frame(float, float);
void rift_fold(Mesh *);
}
void checkFields(char *type, initializer_list<pair<const char *, int>> fields) {
    for (auto [name, offset] : fields)
        if (game_offset(type, name) != offset)
            throw runtime_error(string("Incompatible Silver field ") + name);
}
void checkLayout() {
    checkFields(silver_europaplay_Course_i, {{"io", offsetof(Course, io)},
                                             {"orbit", offsetof(Course, orbit)},
                                             {"rift", offsetof(Course, rift)},
                                             {"breach", offsetof(Course, breach)},
                                             {"classic", offsetof(Course, classic)},
                                             {"design", offsetof(Course, design)},
                                             {"canyon", offsetof(Course, net)},
                                             {"track", offsetof(Course, line)},
                                             {"metres", offsetof(Course, length)},
                                             {"sections", offsetof(Course, sections)},
                                             {"samples", offsetof(Course, samples)},
                                             {"ice", offsetof(Course, ice)},
                                             {"items", offsetof(Course, items)},
                                             {"moon", offsetof(Course, moon)},
                                             {"hopper", offsetof(Course, hopper)},
                                             {"mars", offsetof(Course, mars)},
                                             {"tharsis", offsetof(Course, tharsis)},
                                             {"pluto", offsetof(Course, pluto)}});
    checkFields(silver_europaplay_RaceLine_i, {{"breach", offsetof(Line, breach)},
                                               {"metres", offsetof(Line, length)},
                                               {"fork", offsetof(Line, fork)},
                                               {"merge", offsetof(Line, join)}});
    checkFields(silver_europaplay_Canyon_i,
                {{"design", offsetof(Canyon, design)},
                 {"breach", offsetof(Canyon, breach)},
                 {"rim", offsetof(Canyon, rim)}, {"cave", offsetof(Canyon, cave)},
                 {"coil", offsetof(Canyon, coil)}});
    checkFields(silver_europaplay_IceMesh_i, {{"vertices", offsetof(Mesh, vertex)},
                                              {"indices", offsetof(Mesh, index)},
                                              {"stride", offsetof(Mesh, stride)}});
    checkFields(silver_europaplay_Glacier_i, {{"net", offsetof(Glacier, net)},
                                              {"rails", offsetof(Glacier, rails)},
                                              {"mounts", offsetof(Glacier, banks)},
                                              {"parts", offsetof(Glacier, kit)},
                                              {"items", offsetof(Glacier, items)}});
    checkFields(silver_europaplay_Barrier_i, {{"metal", offsetof(Kit, metal)}});
    checkFields(silver_europaplay_IceField_i, {{"ice", offsetof(Field, ice)},
                                               {"floor_ice", offsetof(Field, floor)},
                                               {"net", offsetof(Field, net)},
                                               {"mesh", offsetof(Field, cliffs)},
                                               {"grid", offsetof(Field, grid)}});
    checkFields(silver_europaplay_Sight_i, {{"tiles", offsetof(Sight, tiles)}});
    checkFields(silver_europaplay_IceTile_i, {{"centre", offsetof(Tile, center)},
                                              {"radius", offsetof(Tile, radius)},
                                              {"first", offsetof(Tile, first)},
                                              {"count", offsetof(Tile, count)}});
}
template <typename T> T *make(char *meta, initializer_list<const char *> fields) {
    auto p = static_cast<T *>(game_new(meta));
    for (auto f : fields)
        Au_AF_set_name(p, f);
    return p;
}
struct Object {
    string name;
    Mesh *mesh;
    Sight *sight;
    bool mirror;
};
struct Track {
    vector<Object> objects;
    Course *road;
    bool mirror = false;
    string name;
    void add(const char *label, Mesh *m, Q *grid, bool reflects) {
        if (!m || !m->index->n) return;
        auto s = make<Sight>(silver_europaplay_Sight_i, {});
        Sight_init(s);
        Au_hold_members(s);
        if (grid)
            Sight_group(s, m, grid);
        else
            Sight_along(s, m);
        int total = 0;
        for (int i = 0; i < s->tiles->n; ++i) {
            auto t = s->tiles->data[i];
            assert(t.first == total && t.count % 3 == 0);
            total += t.count;
        }
        assert(total == m->index->n);
        printf("%s has %d vertices, %d triangles and %d draw groups\n", label,
               m->vertex->n / m->stride, total / 3, s->tiles->n);
        objects.push_back({label, m, s, reflects});
    }
    explicit Track(string which, bool geometry = false) : name(which) {
        bool extra = which == "Classic" || which == "Canyon" ||
                     which == "Breach" || which == "Undertow" ||
                     which == "Earthrise" ||
                     which == "Moon Hopper" || which == "Mars" ||
                     which == "Tharsis" || which == "Pluto";
        if (which != "Coil" && which != "Caldera" && which != "Rift" &&
            which != "Orbit" && !(geometry && extra))
            throw runtime_error(geometry
                ? "Choose Classic, Canyon, Coil, Rift, Breach, Undertow, Caldera, "
                  "Orbit, Earthrise, Moon Hopper, Mars, Tharsis or Pluto"
                : "Choose Coil, Rift, Caldera or Orbit");
        auto t = Clock::now();
        auto r = make<Course>(silver_europaplay_Course_i,
                              {"io", "orbit", "rift", "breach", "classic",
                               "moon", "hopper", "mars", "tharsis", "pluto"});
        r->io = name == "Caldera";
        r->rift = name == "Rift";
        r->orbit = name == "Orbit";
        r->breach = name == "Breach";
        r->classic = name == "Classic";
        r->hopper = name == "Moon Hopper";
        r->tharsis = name == "Tharsis";
        r->mars = name == "Mars" || r->tharsis;
        r->pluto = name == "Pluto";
        r->moon = name == "Earthrise" || r->hopper;
        if (name == "Undertow") {
            r->design = game_string(name.c_str());
            Au_AF_set_name(r, "design");
        }
        Course_init(r);
        Au_hold_members(r);
        road = r;
        if (!isfinite(r->length) || r->length <= 0)
            throw runtime_error(name + " has no valid lap length");
        if (r->classic) {
            if (r->sections <= 0 || r->samples != 128 * r->sections)
                throw runtime_error("Invalid Classic guide");
            printf("Classic length %.2f m, %d sections and %d samples\n",
                   r->length, r->sections, r->samples);
            return;
        }
        mirror = !r->rift && !r->orbit && !r->breach && !r->moon &&
                 !r->mars && !r->pluto;
        auto net = r->net;
        if (net->coil == (name == "Canyon"))
            throw runtime_error("Wrong course selected for " + name);
        printf("%s length %.2f m, fork %.2f m, merge %.2f m, "
               "upper length %.2f m, upper merge %.2f m\n",
               which.c_str(), r->length, net->cave->fork, net->cave->join,
               net->rim->length, net->rim->join);
        auto g = make<Glacier>(silver_europaplay_Glacier_i, {"net", "items"});
        g->net = net;
        g->items = r->items;
        Glacier_init(g);
        Au_hold_members(g);
        Glacier_surface(g);
        if (r->mars) {
            add("canyon", mars_scenery(r->line), nullptr, false);
            add("plasma", g->rails, nullptr, false);
            add("banks", g->banks, nullptr, false);
            if (objects.size() != 3 || !check_mariner(r))
                throw runtime_error("Missing Mars geometry");
        } else if (r->pluto) {
            add("mountains", pluto_mesh(r), nullptr, false);
            add("ice", pluto_vault(r->line), nullptr, false);
            add("plasma", g->rails, nullptr, false);
            add("banks", g->banks, nullptr, false);
            if (objects.size() != 4)
                throw runtime_error("Missing Pluto geometry");
        } else if (r->moon) {
            add(r->hopper ? "moon hopper" : "earthrise", g->banks, nullptr, false);
            add("highlands", moon_terrain(r->line), nullptr, false);
            add("plasma", g->rails, nullptr, false);
            add("walls and pads", g->kit->metal, nullptr, false);
            add("glass", g->kit->glass, nullptr, false);
            if (objects.size() != 5)
                throw runtime_error(name + " is missing a surface");
        } else if (mirror) {
            auto m = make<Mesh>(silver_europaplay_IceMesh_i, {"stride"});
            m->stride = 8;
            IceMesh_init(m);
            Au_hold_members(m);
            auto f = make<Field>(silver_europaplay_IceField_i, {"net", "mesh"});
            f->net = net;
            f->cliffs = m;
            IceField_init(f);
            Au_hold_members(f);
            IceField_carve(f);
            r->ice = f->ice;
            add("cliffs", m, &f->grid, true);
            add("banks", g->banks, &f->grid, true);
            if (g->kit) add("frames", g->kit->metal, &f->grid, true);
            add("floor", f->floor, &f->grid, false);
        } else {
            if (r->rift || r->breach) {
                auto m = rift_ice(r->line, g->banks);
                if (r->rift) {
                    rift_fold(g->banks);
                    rift_fold(g->kit->metal);
                }
                add(r->rift ? "rift" : "breach", m, nullptr, false);
            }
            add("banks", g->banks, nullptr, false);
            add("frames", g->kit->metal, nullptr, false);
        }
        if (objects.empty() || !g->rails || !g->rails->index->n)
            throw runtime_error("Missing scenery or rails for " + name);
        printf("Building existing scenery took %.2f ms\n", elapsed(t));
    }
};
void init(int n, char **v) {
    setbuf(stdout, nullptr);
    setenv("EUROPA_TRACKS", SILVER_INSTALL "/share/silver-europaplay/tracks", 1);
    au_main_args(n, v);
    silver_europaplay_initializer();
    checkLayout();
}
