#pragma once
#include "course.hpp"
extern "C" {
float ice_drop(Line *, float, float);
float RaceLine_floor_z(Line *, float);
float IceMap_clear_view(void *, V *, V *, float, float);
V clear_eye(Line *, float, V *);
}
#include "rgnv.hpp"
using rgnv::Region;
inline rgnv::Routes routes(Course *road) {
    auto a = road->net->cave, b = road->net->rim;
    return {a->fork, a->join, a->length, b->fork, b->join, b->length};
}
vector<Region> regions(Course *r) {
    return routes(r).regions();
}
int lookup(Course *r, const vector<Region> &layout, bool lower, float d) {
    int slot = routes(r).lookup(layout, lower, d);
    if (slot < 0) throw runtime_error("Position outside the road");
    return slot;
}
constexpr float farPlane = 520;
struct View {
    V eye, right, up, fwd;
    float scaleX, scaleY;
    bool inside(const Tile &t) const {
        V q = t.center - eye;
        float z = dot(fwd, q), r = t.radius;
        if (z < -r || z > farPlane + r) return false;
        if ((fabsf(dot(right, q)) - r) * scaleX > r + z) return false;
        return (fabsf(dot(up, q)) - r) * scaleY <= r + z;
    }
};
struct Shot {
    int region;
    float d, x;
    int camera;
    View view[2];
};
Shot camera(Course *r, int region, float d, float offset, int mode, float angle,
            float zoom, float air, bool bake) {
    auto l = r->line;
    d -= floorf(d / l->length) * l->length;
    V p = RaceLine_point(l, d);
    V t = RaceLine_floor_direction(l, d);
    float z = Course_height(r, d, offset) + .48f + air;
    V pos = {p.x + t.y * offset, p.y - t.x * offset, z};
    float yaw = atan2f(t.x, t.y) + angle;
    float grade = Course_direction(r, d, offset).z;
    V axis = {sinf(yaw), cosf(yaw), clamp(grade, -.32f, .32f) * .8f};
    bool high = mode == 2, hood = mode == 1;
    float lift = high ? 8.8f : 2.83f, back = 9.4f + zoom * .9f;
    if (r->rift && (d < 364 || d > 3380)) {
        back += 2;
        if (!high) lift += 1.2f;
    }
    if (r->ice) back = IceMap_clear_view(r->ice, &pos, &axis, back, lift);
    V up = {0, 0, 1};
    V eye = pos - axis * back + up * lift;
    if (high && !r->rift) eye = clear_eye(l, d - back * cosf(angle), &eye);
    V target = pos + axis * (high ? 3.2f : 7.f) + up * (high ? .85f : 1.61f);
    if (hood) {
        eye = pos - axis * .9f + up * 1.66f;
        target = eye + axis * 14 - up * 1.32f;
    }
    if (r->rift) {
        Q frame = rift_frame(pos.x, pos.y);
        auto rot = [&](V v) {
            return V{v.x, v.y * frame.w - v.z * frame.z, v.y * frame.z + v.z * frame.w};
        };
        V center = {pos.x, frame.x, frame.y}, base = {pos.x, pos.y, 0};
        eye = center + rot(eye - base);
        target = center + rot(target - base);
        up = rot(up);
    }
    V fwd = unit(target - eye), right = unit(cross(fwd, up));
    float scale = 1 / tanf(.5f * (bake ? 1.42f : 1.02f + .135f * zoom));
    View main = {eye, right, cross(right, fwd), fwd, scale * 9 / 16, scale};
    View mirror = main;
    if (!r->orbit && !r->rift) {
        float base = RaceLine_floor_z(l, d) - ice_drop(l, d, offset);
        V normal = unit({-t.x * t.z, -t.y * t.z, 1});
        auto flip = [&](V v) { return v - normal * (2 * dot(normal, v)); };
        V pivot = {p.x, p.y, base};
        mirror.eye = pivot + flip(eye - pivot);
        mirror.right = flip(main.right);
        mirror.up = flip(main.up);
        mirror.fwd = flip(fwd);
    }
    return {region, d, offset, mode, {main, mirror}};
}
vector<Shot> sweep(Course *r, const vector<Region> &layout, int steps, int lanes,
                   bool test) {
    vector<Shot> out;
    for (int i = 0; i < 64; ++i) {
        auto s = layout[i];
        Course_choose(r, s.lower);
        for (int j = 0; j < steps; ++j) {
            float part = test ? (j + .413f) / steps : float(j) / (steps - 1);
            float d = s.first + (s.last - s.first) * part;
            if (!test) {
                for (int k = 0; k < lanes; ++k) {
                    float x[] = {0, -18, 18, 0, -15, 15, 0};
                    int mode[] = {0, 0, 0, 2, 2, 2, 1};
                    float yaw[] = {0, -.21f, .21f, 0, .22f, -.22f, 0};
                    out.push_back(
                        camera(r, i, d, x[k], mode[k], yaw[k], 1.25f, 0, true));
                }
            } else {
                int k = (j + i * 7) % 6;
                float x[] = {0, -9, 11, -16, 16, 0};
                int mode[] = {0, 1, 2, 0, 1, 2};
                float yaw[] = {0, .1f, -.16f, .23f, -.2f, .04f};
                int region = lookup(r, layout, s.lower, d);
                out.push_back(camera(r, region, d, x[k], mode[k], yaw[k],
                                     k % 2 ? 1.22f : .35f, k == 3 ? 2.6f : 0.f, false));
            }
        }
    }
    Course_choose(r, true);
    return out;
}

vector<Shot> unusual(Course *r, const vector<Region> &layout) {
    vector<Shot> result;
    for (int i = 0; i < 64; i++) {
        Region s = layout[i];
        Course_choose(r, s.lower);
        float yaw[] = {3.141593f, -1.45f, 1.45f, -.55f, .66f, 0};
        float offset[] = {0, 14, -14, 19, -19, 0};
        float above[] = {0, 2, 0, 0, 5, 10};
        for (int j = 0; j < 6; j++) {
            float t = j == 0 ? .001f : (j == 5 ? .999f : (j + .22f) / 6);
            float d = s.first + (s.last - s.first) * t;
            int region = lookup(r, layout, s.lower, d);
            result.push_back(
                camera(r, region, d, offset[j], j % 3, yaw[j], 1.55f, above[j], false));
        }
    }
    Course_choose(r, true);
    return result;
}
