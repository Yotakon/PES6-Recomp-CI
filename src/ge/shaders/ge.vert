#version 450
layout(location = 0) in vec2 in_pos;
layout(location = 1) in vec2 in_uv;
layout(location = 2) in vec4 in_color;
layout(location = 0) out vec2 uv;
layout(location = 1) out vec4 col;

void main() {
    uv = in_uv;
    col = in_color;
    // Framebuffer logico 512x272 de la PSP -> NDC (y hacia abajo en Vulkan).
    gl_Position = vec4(in_pos.x / 256.0 - 1.0, in_pos.y / 136.0 - 1.0, 0.0, 1.0);
}
