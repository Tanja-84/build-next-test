// bloom.frag — свечение true color (M9.5): u_step 0 — яркое (выше порога) в половинный размер,
// 1 — размытие по X, 2 — по Y (Гаусс, 9 отсчётов). Источник — u_src (LINEAR).
precision highp float;
precision highp int;

uniform sampler2D u_src;
uniform int   u_step;
uniform vec2  u_texel;        // 1 / размер u_src
uniform float u_threshold;
out vec4 o_color;

void main()
{
    vec2 uv = gl_FragCoord.xy * u_texel * (u_step == 0 ? 2.0 : 1.0);
    if (u_step == 0) {
        vec3 c = texture(u_src, uv).rgb;
        o_color = vec4(max(c - vec3(u_threshold), 0.0), 1.0);
        return;
    }
    vec2 d = u_step == 1 ? vec2(u_texel.x, 0.0) : vec2(0.0, u_texel.y);
    const float w0 = 0.2270270270, w1 = 0.1945945946, w2 = 0.1216216216, w3 = 0.0540540541, w4 = 0.0162162162;
    vec3 c = texture(u_src, uv).rgb * w0;
    c += (texture(u_src, uv + d).rgb + texture(u_src, uv - d).rgb) * w1;
    c += (texture(u_src, uv + 2.0 * d).rgb + texture(u_src, uv - 2.0 * d).rgb) * w2;
    c += (texture(u_src, uv + 3.0 * d).rgb + texture(u_src, uv - 3.0 * d).rgb) * w3;
    c += (texture(u_src, uv + 4.0 * d).rgb + texture(u_src, uv - 4.0 * d).rgb) * w4;
    o_color = vec4(c, 1.0);
}
