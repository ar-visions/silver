#version 450
layout(location=0) flat in uint face;
layout(location=0) out uint id;

void main() {
    id = face;
}
