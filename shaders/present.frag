// present.frag — вывод SW8-кадра: индекс (R8) → цвет палитры (RGBA8 256×1),
// растяжение до 4:3 с полями, опциональные сканлайны. Спецификация v2 §4.3, ADR-0005.
precision highp float;

uniform sampler2D u_index;    // R8, размер SW8-кадра, NEAREST
uniform sampler2D u_palette;  // RGBA8 256x1
uniform vec2  u_src;          // размер кадра SW8, например (640, 400)
uniform vec4  u_dst;          // прямоугольник вывода (x, y, w, h) в пикселях окна
uniform float u_scan;         // 0..1 — сила «сканлайнов»
uniform sampler2D u_base;     // M9: кадр GPU «Millennium» (R8, строки снизу вверх)
uniform int   u_over;         // 1 — u_index — слой HUD поверх u_base: индекс 255 прозрачен
uniform int   u_base_rgb;     // M9.5: u_base — кадр true color (RGBA8 sRGB, любой размер, строки снизу вверх)
uniform vec4  u_flash;        // вспышка (урон, бонус, вода) для кадра true color: цвет и доля
out vec4 o_color;

void main()
{
    vec2 uv = (gl_FragCoord.xy - u_dst.xy) / u_dst.zw;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThanEqual(uv, vec2(1.0)))) {
        o_color = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }
    vec2 src = vec2(uv.x, 1.0 - uv.y) * u_src;              // строка 0 буфера — верх экрана
    int  idx = int(texelFetch(u_index, ivec2(src), 0).r * 255.0 + 0.5);
    vec3 c;
    if (u_over == 1 && idx == 255 && u_base_rgb == 1) {
        c = texture(u_base, uv).rgb;                         // NEAREST: пиксели кадра GPU
        c = mix(c, u_flash.rgb, u_flash.a);
    } else {
        if (u_over == 1 && idx == 255) idx = int(texelFetch(u_base, ivec2(uv * u_src), 0).r * 255.0 + 0.5);
        c = texelFetch(u_palette, ivec2(idx, 0), 0).rgb;
    }
    c *= 1.0 - u_scan * 0.25 * step(0.5, fract(src.y));     // затемнение нижней половины строки
    o_color = vec4(c, 1.0);
}
