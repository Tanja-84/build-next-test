// post.frag — кадр true color (M9.5): HDR (линейный цвет) + свечение → тон → sRGB. Тон мягкий: до 0,8 цвет не
// меняется (облик палитры сохраняется), выше — плавно к 1 (fullbright и свет не «выгорают»
// пятнами). u_exact — сверка с SW8: кадр уже в sRGB, без тона.
precision highp float;
precision highp int;

uniform sampler2D u_hdr;
uniform int u_exact;
uniform sampler2D u_inv;      // точный режим: R8 1024×32 — ближайший цвет палитры ячейки 5 бит (как transluc)
uniform sampler2D u_palrgb;   // RGBA8 256×1
uniform sampler2D u_bloom;    // свечение (половинный размер, размыто), LINEAR
uniform float u_bloom_k;      // доля свечения (0 — нет)
uniform vec2  u_size;
out vec4 o_color;

vec3 tone(vec3 x)
{
    vec3 k = max(x - 0.8, 0.0);
    return min(x, vec3(0.8)) + 0.2 * (1.0 - exp(-k / 0.2));
}

void main()
{
    vec4 h = texelFetch(u_hdr, ivec2(gl_FragCoord.xy), 0);
    vec3 c = h.rgb;
    if (u_exact != 0) {                       // точный режим: кадр уже в sRGB
        c = clamp(c, 0.0, 1.0);
        if (h.a < 0.999) {                    // смешанный пиксель — округлить, как таблица transluc
            ivec3 q = ivec3(floor(c * 255.0 + 0.02)) >> 3;
            int idx = int(texelFetch(u_inv, ivec2(q.r * 32 + q.g, q.b), 0).r * 255.0 + 0.5);
            c = texelFetch(u_palrgb, ivec2(idx, 0), 0).rgb;
        }
        o_color = vec4(c, 1.0);
        return;
    }
    if (u_bloom_k > 0.0) c += texture(u_bloom, gl_FragCoord.xy / u_size).rgb * u_bloom_k;
    o_color = vec4(pow(clamp(tone(c), 0.0, 1.0), vec3(1.0 / 2.2)), 1.0);
}
