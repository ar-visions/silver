#version 450
layout(push_constant) uniform Camera {
    mat4 view;
    vec4 lens;
    ivec2 size;
    uint groups, first;
    uvec4 ends;
} cam;
layout(std430,binding=0) readonly buffer Points { vec4 point[]; };
layout(std430,binding=1) readonly buffer Indices { uint ids[]; };
layout(std430,binding=2) readonly buffer Seeds { uint faces[]; };

void main() {
    uint i = uint(gl_VertexIndex);
    uint face = faces[cam.first + i / 3];
    vec4 v = point[ids[face * 3 + i % 3]];
    mat4 proj = mat4(vec4(cam.lens.x,0,0,0), vec4(0,cam.lens.y,0,0),
                     vec4(0,0,cam.lens.z,-1), vec4(0,0,cam.lens.w,0));
    gl_Position = proj * cam.view * v;
}
