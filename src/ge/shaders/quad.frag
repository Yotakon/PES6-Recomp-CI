#version 450
layout(location = 0) in vec2 uv;
layout(binding = 0) uniform sampler2D tex;
layout(location = 0) out vec4 color;

void main() {
    // Presentacion opaca: el alfa del framebuffer no se muestra en la PSP.
    color = vec4(texture(tex, uv).rgb, 1.0);
}
