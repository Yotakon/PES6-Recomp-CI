#version 450
layout(location = 0) out vec2 uv;

void main() {
    // Triangulo que cubre la pantalla; uv (0,0) arriba a la izquierda.
    vec2 p = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
    uv = p;
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
