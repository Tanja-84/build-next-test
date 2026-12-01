// owner.vert — карта владельцев пикселей из отрезков SW8 (M9.4, ADR-0011): владелец и первая строка
// отрезка (по ней world.frag повторяет шаги V стены у SW8).
// SW8 отдаёт владельцев отрезками колонок: x, y0..y1 (строка 0 — верх), владелец (вид << 16 |
// сектор + 1). Отрезок — прямоугольник [x, x+1] × [y0, y1+1] в пикселях: GPU закрашивает ровно
// пиксели, чьи центры внутри, без «ничьих» на краях. Данные — текстура RGBA32UI, вершина берёт
// свой отрезок по gl_VertexID (6 вершин на отрезок, без вершинных буферов).
precision highp float;
precision highp int;
precision highp usampler2D;

uniform usampler2D u_runs;
uniform vec2 u_size;          // W, H

flat out uint v_owner;
flat out uint v_y0;

void main()
{
    int i = gl_VertexID / 6, k = gl_VertexID - 6 * i;
    uvec4 r = texelFetch(u_runs, ivec2(i & 4095, i >> 12), 0);
    // углы: бит 0 — правый край, бит 1 — нижний; треугольники 0 1 2 и 2 1 3
    int c = k < 3 ? k : (k == 3 ? 2 : (k == 4 ? 1 : 3));
    float x = float(r.x) + float(c & 1);
    float y = (c & 2) != 0 ? float(r.z) + 1.0 : float(r.y);
    gl_Position = vec4(x / u_size.x * 2.0 - 1.0, 1.0 - y / u_size.y * 2.0, 0.0, 1.0);
    v_owner = r.w;
    v_y0 = r.y;
}
