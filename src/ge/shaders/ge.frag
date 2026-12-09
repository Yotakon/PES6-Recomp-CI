#version 450
layout(location = 0) in vec2 uv;
layout(location = 1) in vec4 col;
layout(binding = 0) uniform sampler2D tex;
layout(push_constant) uniform PC {
    uint flags;       // bit0 textura, bit1 test alfa
    uint tex_func;    // 0 modulate,1 decal,2 blend,3 replace,4 add
    uint atest_func;  // 0 never,1 always,2 eq,3 ne,4 lt,5 le,6 gt,7 ge
    uint atest_ref;
    vec4 env;
} pc;
layout(location = 0) out vec4 outc;

void main() {
    vec4 c = col;
    if ((pc.flags & 1u) != 0u) {
        vec4 t = texture(tex, uv);
        // El raster CPU descarta los texeles con alfa 0 (mascara de fuente y
        // sprites); los clears sin textura con alfa 0 si se escriben. Sin esto,
        // los cuadros de glifo salen como barras solidas.
        if (t.a <= 0.0) discard;
        if (pc.tex_func == 0u) {
            c = c * t;
        } else if (pc.tex_func == 1u) {
            c = vec4(mix(c.rgb, t.rgb, t.a), c.a);
        } else if (pc.tex_func == 2u) {
            c = vec4(mix(c.rgb, pc.env.rgb, t.rgb), c.a * t.a);
        } else if (pc.tex_func == 3u) {
            c = t;
        } else {
            c = vec4(c.rgb + t.rgb, c.a * t.a);
        }
    }
    // NO se descarta por alfa 0: el GE escribe el pixel y el blend decide. El
    // raster CPU de referencia (que coincide con PPSSPP) tambien lo escribe;
    // descartarlo aqui dejaba sin sobrescribir el fondo en las transiciones
    // (texto fantasma / desdibujado).
    if ((pc.flags & 2u) != 0u) {
        uint a = uint(clamp(c.a, 0.0, 1.0) * 255.0 + 0.5);
        bool pass = true;
        if (pc.atest_func == 0u) pass = false;
        else if (pc.atest_func == 2u) pass = (a == pc.atest_ref);
        else if (pc.atest_func == 3u) pass = (a != pc.atest_ref);
        else if (pc.atest_func == 4u) pass = (a < pc.atest_ref);
        else if (pc.atest_func == 5u) pass = (a <= pc.atest_ref);
        else if (pc.atest_func == 6u) pass = (a > pc.atest_ref);
        else if (pc.atest_func == 7u) pass = (a >= pc.atest_ref);
        if (!pass) discard;
    }
    outc = c;
}
