#version 450
layout(push_constant) uniform Camera {
    mat4 view;
    vec4 lens;
} cam;
layout(std430,binding=0) readonly buffer Points { vec4 point[]; };
layout(std430,binding=1) readonly buffer Indices { uint ids[]; };
layout(location=0) flat out uint face;

void main() {
    // Both draw paths address the original triangle corners.
    uint corner = uint(gl_VertexIndex);
    vec4 p = cam.view * point[ids[corner]];
    gl_Position = vec4(p.xy*cam.lens.xy, p.z*cam.lens.z+cam.lens.w, -p.z);
    face = corner/3+1;
}
