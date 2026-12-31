#version 450 core
// Fullscreen triangle at the far plane (NDC z = 1.0) so deferred rt_sky.frag
// fails GL_LEQUAL wherever opaque world geometry already wrote depth < 1.0.
out vec2 uv;

void main() {
    vec2 corner = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    uv = corner;
    gl_Position = vec4(corner * 2.0 - 1.0, 1.0, 1.0);
}
