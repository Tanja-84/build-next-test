// world.frag — GPU-бэкенд «Millennium», режим палитры (M9.2–M9.3, ADR-0010).
// Пиксель — индекс палитры (как кадр SW8): тексель тайла → таблица тени и перекраски
// (palookup) по формуле Build: shade + глубина·factor/4096. Формулы текстурных координат —
// те же, что в sw8_render.c (draw_wall_column, plane_tex, draw_sky_column) и sw8_masks.c
// (спрайты, решётки). Индекс 255 у решёток и спрайтов прозрачен; полупрозрачность — таблица
// transluc по индексу под пикселем (копия кадра перед каждым полупрозрачным предметом).
//
// Спрайт-«лицо» закрывается стеной так же, как в SW8 (sw8_masks.c, in_front_of): только если его
// центр не стоит перед стеной — по ту же сторону её прямой, что камера, и не дальше обоих концов.
// Пол и потолок закрывают спрайт, только если они чужого сектора и ближе (у SW8 — через окно
// портала). Так же — спрайты на полу и на стене (SW8 отсекает их тоже только окнами стен, поэтому
// спрайт может торчать сквозь свой потолок). Поэтому мир пишет во второй буфер (o_id), какая
// поверхность в пикселе: часть стены (номер + 1) или плоскость (сектор и глубина); шейдер
// спрайта читает его (u_id) и решает, как SW8. Спрайты рисуются сзади вперёд, как в SW8.
//
// M9.4 (ADR-0011): видимость — от SW8. Карта владельцев (u_own) говорит, какой вид и какой сектор
// закрасил пиксель у SW8. Стена, пол, потолок, небо вида v проходят, только если пиксель — вида v;
// фрагмент своего сектора всегда ближе чужого (глубина чужого сдвинута на 0,5): так перекрывающиеся
// секторы и окна порталов совпадают с SW8, а на границах, где растеризация GPU и SW8 расходятся на
// пиксель, дыры закрывает ближайшая поверхность вида. Решётки и спрайты — во всём поддереве вида
// (могут лечь поверх окна зеркала), дальше — правило SW8 по буферу поверхностей. Окно вложенного
// вида (u_test 2): поверхность окна в буфер поверхностей и глубины, вода — ещё и полупрозрачно.
precision highp float;
precision highp int;
precision highp sampler2D;

uniform sampler2D u_planes;   // RGBA32F, 8 texel на плоскость
uniform sampler2D u_parts;    // RGBA32F, 4 texel на часть стены
uniform sampler2D u_atlas;    // R8: тайлы (столбец тайла — X атласа)
uniform sampler2D u_tiles;    // RGBA32F: тайл → (x, y, wlog, hlog) в атласе
uniform sampler2D u_lookup;   // R8 256 × (32·перекрасок): строка pal·32 + shade
uniform sampler2D u_sprites;  // RGBA32F, 4 texel на спрайт
uniform sampler2D u_trans;    // R8 256 × 256: transluc[a][b] — строка a, столбец b
uniform sampler2D u_dst;      // R8: кадр до полупрозрачного предмета (индексы)
uniform highp usampler2D u_id; // RG32UI: поверхность в пикселе — (часть стены + 1, 0) или (2^31 | сектор плоскости, глубина·16 + 1)
uniform int   u_mode;
uniform int   u_pass;
uniform vec3  u_cam;
uniform vec2  u_dir;          // cos, sin угла взгляда
uniform vec4  u_proj;         // focal, focal_y, cx, horizon
uniform vec4  u_size;         // W, H, near, far
uniform float u_cam_turns;    // угол взгляда в оборотах (BAM / 2^32)
uniform highp usampler2D u_own; // RG32UI: владелец пикселя у SW8 — вид << 16 | (сектор + 1); первая строка отрезка (owner.vert)
uniform int   u_test;         // 1 — мир вида (u_vrange.x), 2 — окно вложенного вида (поддерево u_vrange)
uniform ivec2 u_vrange;       // вид и последний вид его поддерева
uniform float u_flip;         // −1 — отражённый вид
uniform int   u_water;        // окно — вода: transluc[под пикселем][плоскость]
uniform vec4  u_clip;
uniform float u_clip_cam;
// M9.5 true color: 0 — режим палитры (индекс в R8), 1 — цвет в линейном пространстве (HDR)
uniform int   u_tc;
uniform int   u_tc_exact;     // 1 — тень Build ступенями (сверка с SW8), 0 — без ступенек
uniform float u_emissive;     // множитель fullbright-цветов (240–254) — для свечения
uniform sampler2D u_palrgb;   // RGBA8 256×1: базовая палитра (sRGB)
// M9.5 свет (ADR-0013): источники и их списки по секторам
uniform sampler2D u_lights;   // 3 texel на источник: (x, y, z/16, радиус), (r, g, b, сектор), (ячейка атласа теней, −1 — без тени)
uniform sampler2D u_seclist;  // texel на сектор: (начало списка, число)
uniform sampler2D u_lidx;     // номера источников подряд (.x)
uniform int   u_lights_on;
uniform sampler2D u_shadow;   // M9.5 атлас теней: глубина = расстояние до источника / радиус; источник — блок 3×2 граней по 256
uniform int   u_fog_on;       // M9.5 цветной туман сектора (цвет — в таблице плоскостей, texel 5 пола)
uniform int   u_vox_reset;    // M9.6: 1 — проход сброса глубины под моделью (цвет не пишется)

in vec2  v_xy;
in float v_z;
in float v_f;
in float v_t;
// Точка поверхности в пикселе (ADR-0012): у стен и плоскостей — пересечение луча пикселя с
// поверхностью, как у SW8 (колонка, строка), а не интерполяция по треугольнику: треугольник
// стены, уходящий вплотную к камере за край кадра, при широком обзоре (106°) программный
// растеризатор (SwiftShader) интерполирует неверно. У спрайтов — интерполяция.
vec2  g_xy;
float g_z, g_f, g_t;
int   g_sec = -1;                // сектор поверхности (свет — по его списку)
vec3  g_n = vec3(0.0);           // нормаль (x, y, z/16), 0 — без Ламберта (спрайты)
bool  g_lit = false;             // небо не освещается
in vec2  v_uv;
flat in int v_id;
flat in int v_vox;               // M9.6: цвет | грань << 8 | AO углов << 11
float g_xshade = 0.0;            // M9.6: дробная часть добавки тени (AO) — только для гладкого true color
const int SPR = 6;               // texel на спрайт (gpu.c, SPRITE_TEXELS)
layout(location = 0) out vec4  o_color;
layout(location = 1) out uvec2 o_id;       // только в проходе мира (у кадра спрайтов этого буфера нет)

vec4 fetch(sampler2D s, int i) { return texelFetch(s, ivec2(i & 4095, i >> 12), 0); }

// «Ничьи» на границе текселя — как у SW8 (целые числа): U стены SW8 считает для колонки сразу —
// точная граница даёт следующий тексель (+TIE); координаты пола SW8 ведёт шагами с отброшенной
// дробью — значение чуть меньше точного (−TIE). V стены (M9.4, ADR-0012) повторяет шаги SW8 точно:
// от первой строки отрезка (из отрезков владельцев) недобор растёт на дробь шага за строку — без
// этого кадр 426×240 (фокус 160 строк) давал на стенах «в упор» целые полосы. Сверено --gpu-check: так совпадает
// больше всего пикселей (99,0 % в среднем по 42 видам).
const float TIE = 1.0 / 4096.0;

bool beyond_clip(vec2 p)
{
    float c = (u_clip.z - u_clip.x) * (p.y - u_clip.y) - (u_clip.w - u_clip.y) * (p.x - u_clip.x);
    return u_clip_cam > 0.0 ? c < 0.0 : c > 0.0;
}

// Владелец пикселя (ADR-0011). Возвращает сдвиг глубины: 0 — свой сектор, 0,5 — чужой.
float own_test(int sector, bool subtree)
{
    uint own = texelFetch(u_own, ivec2(gl_FragCoord.xy), 0).r;
    if (own == 0u) discard;
    int ov = int(own >> 16u), os = int(own & 0xffffu) - 1;
    if (subtree || u_test == 2) {
        if (ov < u_vrange.x || ov > u_vrange.y) discard;
        return 0.0;
    }
    if (ov != u_vrange.x) discard;
    if (os == sector) return 0.0;
    if (u_clip_cam != 0.0 && !beyond_clip(g_xy)) discard;   // чужое между камерой и порталом
    return 0.5;
}

int texel(int pic, int u, int v)
{
    vec4 t = fetch(u_tiles, pic);
    int wl = int(t.z), hl = int(t.w);
    u &= (1 << wl) - 1;
    v &= (1 << hl) - 1;
    return int(texelFetch(u_atlas, ivec2(int(t.x) + u, int(t.y) + v), 0).r * 255.0 + 0.5);
}

int lookup(int pal, int shade, int idx)
{
    shade = clamp(shade, 0, 31);
    return int(texelFetch(u_lookup, ivec2(idx, pal * 32 + shade), 0).r * 255.0 + 0.5);
}

// тень по глубине, как bn_sw8i_shade: shade + ((depth_q8 >> 8)·factor >> 12)
int depth_shade(int shade, float factor)
{
    int d = int(floor(max(g_f, 0.0)));
    return shade + ((d * int(factor)) >> 12);
}

// сырой индекс тайла (до тени): 255 — прозрачно
int raw(int pic, int u, int v) { return texel(pic, u, v); }

// полупрозрачность как masked_column: 1 — transluc[c][dst], 2 — transluc[dst][c]
int blend(int mode, int c)
{
    if (mode == 0) return c;
    int d = int(texelFetch(u_dst, ivec2(gl_FragCoord.xy), 0).r * 255.0 + 0.5);
    ivec2 at = mode == 1 ? ivec2(d, c) : ivec2(c, d);
    return int(texelFetch(u_trans, at, 0).r * 255.0 + 0.5);
}

// цвет палитры в пространстве кадра: линейный; в точном режиме — sRGB как есть (смешивание
// полупрозрачного тогда повторяет таблицу transluc палитры: ⅓·fg + ⅔·bg в sRGB)
vec3 pal_lin(int i)
{
    vec3 c = texelFetch(u_palrgb, ivec2(i, 0), 0).rgb;
    return u_tc_exact != 0 ? c : pow(c, vec3(2.2));
}

// M9.5: цвет true color. Тень s — та же, что у SW8 (shade + глубина·factor/4096), но непрерывная:
// цвет — между соседними строками таблицы теней палитры (сдвиг оттенка в тень и fullbright
// сохраняются, ступенек нет). Fullbright (240–254) — излучающий: ×u_emissive.
vec3 tc_color(int pal, float s, int c)
{
    s = clamp(s, 0.0, 31.0);
    int s0 = int(floor(s)), s1 = min(s0 + 1, 31);
    int i0 = lookup(pal, s0, c), i1 = lookup(pal, s1, c);
    vec3 rgb = mix(pal_lin(i0), pal_lin(i1), s - float(s0));
    if (i0 >= 240 && i0 < 255) rgb *= u_emissive;
    return rgb;
}

// Оси грани куба теней — как в world.vert
void face_axes(int k, out vec3 f, out vec3 r, out vec3 u)
{
    if (k == 0)      { f = vec3( 1, 0, 0); r = vec3(0,  1, 0); u = vec3(0, 0, 1); }
    else if (k == 1) { f = vec3(-1, 0, 0); r = vec3(0, -1, 0); u = vec3(0, 0, 1); }
    else if (k == 2) { f = vec3(0,  1, 0); r = vec3(-1, 0, 0); u = vec3(0, 0, 1); }
    else if (k == 3) { f = vec3(0, -1, 0); r = vec3( 1, 0, 0); u = vec3(0, 0, 1); }
    else if (k == 4) { f = vec3(0, 0,  1); r = vec3( 1, 0, 0); u = vec3(0, 1, 0); }
    else             { f = vec3(0, 0, -1); r = vec3( 1, 0, 0); u = vec3(0, -1, 0); }
}

// Доля света источника (ячейка атласа slot), не закрытого геометрией: грань куба по наибольшей
// оси, 4 отсчёта с весами (мягкий край). Против «самозатенения» точка сдвигается по нормали и
// к источнику на долю размера текселя грани на её расстоянии, больше — при скользящем свете.
float shadow_vis(int slot, vec3 L, float R, vec3 p)
{
    bool has_n = dot(g_n, g_n) > 0.0;
    vec3 v0 = p - L;
    float d0 = length(v0);
    vec3 a0 = abs(v0);
    float texel = 2.0 * max(max(a0.x, a0.y), a0.z) / 256.0;        // размер текселя грани здесь
    float c = has_n ? clamp(-dot(g_n, v0) / max(d0, 1.0), 0.05, 1.0) : 0.5;
    float slope = sqrt(1.0 - c * c) / c;                              // тангенс угла падения
    vec3 v = (has_n ? v0 + g_n * (texel * 1.0) : v0);
    float bias = 1.0 + texel * (has_n ? 0.75 + 1.5 * min(slope, 8.0) : 3.0);
    vec3 a = abs(v);
    int k = (a.x >= a.y && a.x >= a.z) ? (v.x > 0.0 ? 0 : 1) : (a.y >= a.z ? (v.y > 0.0 ? 2 : 3) : (v.z > 0.0 ? 4 : 5));
    vec3 f, r, u;
    face_axes(k, f, r, u);
    float w = dot(v, f);
    vec2 st = (vec2(dot(v, r), dot(v, u)) / w * 0.5 + 0.5) * 256.0 - 0.5;
    ivec2 base = ivec2((slot & 1) * 768 + (k - 3 * (k / 3)) * 256, (slot >> 1) * 512 + (k / 3) * 256);
    vec2 fl = floor(st), fr = st - fl;
    float d = (length(v) - bias) / R;
    float s = 0.0;
    for (int j = 0; j < 4; ++j) {
        ivec2 o = ivec2(j & 1, j >> 1);
        ivec2 tc = base + clamp(ivec2(fl) + o, ivec2(0), ivec2(255));
        float z = texelFetch(u_shadow, tc, 0).r;
        float wgt = (o.x == 1 ? fr.x : 1.0 - fr.x) * (o.y == 1 ? fr.y : 1.0 - fr.y);
        s += d <= z ? wgt : 0.0;
    }
    return s;
}

// Выход пикселя поверхности: палитра — индекс (с transluc), true color — цвет и альфа (⅓ или ⅔:
// transluc ≈ ⅓·fg + ⅔·bg, смешивает GL). factor — множитель тени по глубине (0 — без неё).
vec4 surface_out(int pal, int shade, float factor, int c, int mode)
{
    if (u_tc == 0) {
        int idx = lookup(pal, factor > 0.0 ? depth_shade(shade, factor) : shade, c);
        idx = blend(mode, idx);
        return vec4(float(idx) / 255.0, 0.0, 0.0, 1.0);
    }
    float s = u_tc_exact != 0 ? float(factor > 0.0 ? depth_shade(shade, factor) : shade)
                              : float(shade) + g_xshade + max(g_f, 0.0) * factor / 4096.0;
    float a = mode == 0 ? 1.0 : (mode == 1 ? 1.0 / 3.0 : 2.0 / 3.0);
    vec3 rgb = tc_color(pal, s, c);
    if (u_lights_on != 0 && g_lit && g_sec >= 0) {
        // свет источников сектора: albedo (цвет без тени) × цвет × (1 − (d/R)²)² × Ламберт
        vec3 p = vec3(g_xy, g_z / 16.0), sum = vec3(0.0);
        vec4 sl = fetch(u_seclist, g_sec);
        int o = int(sl.x), n = int(sl.y);
        for (int k = 0; k < 16; ++k) {
            if (k >= n) break;
            int li = int(fetch(u_lidx, o + k).x);
            vec4 la = fetch(u_lights, 3 * li), lb = fetch(u_lights, 3 * li + 1), lc = fetch(u_lights, 3 * li + 2);
            vec3 L = la.xyz - p;
            float d2 = dot(L, L), r2 = la.w * la.w;
            if (d2 >= r2) continue;
            float t = 1.0 - d2 / r2;
            float lam = dot(g_n, g_n) > 0.0 ? max(dot(g_n, L * inversesqrt(max(d2, 1.0))), 0.0) : 0.75;
            float sh = lc.x >= 0.0 ? shadow_vis(int(lc.x), la.xyz, la.w, p) : 1.0;
            sum += lb.rgb * (t * t * lam * sh);
        }
        rgb += pal_lin(lookup(pal, 0, c)) * sum;
    }
    if (u_fog_on != 0 && g_sec >= 0 && factor > 0.0) {
        // цветной туман сектора: к затемнению Build с расстоянием прибавляется цвет тумана той же долей
        vec3 fog = fetch(u_planes, 8 * (2 * g_sec + 1) + 5).rgb;
        rgb += fog * clamp(max(g_f, 0.0) * factor / (4096.0 * 31.0), 0.0, 1.0);
    }
    return vec4(rgb, a);
}

// небо — цилиндр (draw_sky_column): u — угол колонки, v — строка от горизонта; сырой тексель
int sky(int pic, float xpan)
{
    vec4 t = fetch(u_tiles, pic);
    float tw = exp2(t.z), th = exp2(t.w);
    float x = u_flip > 0.0 ? gl_FragCoord.x : u_size.x - gl_FragCoord.x; // центр пикселя в кадре вида
    float y = u_size.y - gl_FragCoord.y;                                // строки сверху
    float turns = u_cam_turns + atan(x - u_proj.z, u_proj.x) / 6.28318530718 + xpan / 65536.0;
    int u = int(floor(fract(turns) * 4.0 * tw));
    float v = th * 0.5 + (y - u_proj.w) * th / (2.4 * u_proj.y);
    int vi = int(clamp(floor(v), 0.0, th - 1.0));
    return texel(pic, u, vi);
}

// Луч пикселя (в кадре вида: у отражённого — X отражён): точка = камера + f·(d, uz), d — XY на
// единицу глубины, uz — Z (вниз) на единицу глубины.
void pixel_ray(out vec2 d, out float uz)
{
    float x = u_flip > 0.0 ? gl_FragCoord.x : u_size.x - gl_FragCoord.x;
    float y = u_size.y - gl_FragCoord.y;
    float r = (x - u_proj.z) / u_proj.x;
    uz = (y - u_proj.w) * 16.0 / u_proj.y;
    d = vec2(u_dir.x - r * u_dir.y, u_dir.y + r * u_dir.x);
}

// Плоскость p (z = z0 + A·(x − x0) + B·(y − y0)): точка луча на ней. false — луч вдоль плоскости.
bool hit_plane(int p)
{
    vec4 a = fetch(u_planes, 8 * p), b = fetch(u_planes, 8 * p + 1);
    vec2 d; float uz;
    pixel_ray(d, uz);
    float den = uz - a.x * d.x - a.y * d.y;
    float num = a.z + a.x * (u_cam.x - b.x) + a.y * (u_cam.y - b.y) - u_cam.z;
    if (abs(den) < 1e-6) return false;
    float f = num / den;
    if (f <= 0.0) return false;
    g_f = f; g_xy = u_cam.xy + f * d; g_z = u_cam.z + f * uz;
    return true;
}

// Стена a → b: точка луча на её прямой и параметр t вдоль стены. false — луч вдоль стены.
bool hit_wall(vec2 a, vec2 b)
{
    vec2 d; float uz;
    pixel_ray(d, uz);
    vec2 e = b - a;
    float den = e.x * d.y - e.y * d.x;
    if (abs(den) < 1e-6) return false;
    float f = (e.x * (u_cam.y - a.y) - e.y * (u_cam.x - a.x)) / -den;
    if (f <= 0.0) return false;
    g_f = f; g_xy = u_cam.xy + f * d; g_z = u_cam.z + f * uz;
    g_t = dot(g_xy - a, e) / dot(e, e);
    return true;
}

// Правило SW8 для спрайта (sw8_masks.c, in_front_of) по его центру: s1.z — глубина центра,
// s1.w — сектор, s2.zw — точка спрайта. Поверхность в пикселе — из буфера поверхностей (u_id).
void sprite_rule(vec4 s1, vec4 s2)
{
    uvec2 sid = texelFetch(u_id, ivec2(gl_FragCoord.xy), 0).xy;
    float fc = s1.z;
    if (sid.x >= 0x80000000u) {                           // впереди пол или потолок
        if (int(sid.x - 0x80000000u) != int(s1.w) && fc > float(sid.y - 1u) / 16.0) discard;
    } else if (sid.x > 0u) {                              // впереди стена
        vec4 e = fetch(u_parts, 5 * int(sid.x - 1u) + 4);
        vec2 a = e.xy, b = e.zw, sp = s2.zw;
        float cs = (b.x - a.x) * (u_cam.y - a.y) - (b.y - a.y) * (u_cam.x - a.x);
        float ps = (b.x - a.x) * (sp.y - a.y) - (b.y - a.y) * (sp.x - a.x);
        float f1 = dot(a - u_cam.xy, u_dir), f2 = dot(b - u_cam.xy, u_dir);
        bool front = (ps == 0.0 || sign(ps) == sign(cs)) && (fc <= f1 || fc <= f2);
        if (!front) discard;
    }
}

// M9.6 (ADR-0014): тень грани вокселя (строки) — как bn_vox_face_shade: X — 2, Y — 4, верх 0, низ 6
int vox_face_shade(int f) { return f < 2 ? 2 : (f < 4 ? 4 : (f == 4 ? 0 : 6)); }

void main()
{
    vec4 col;
    float bias = 0.0;
    g_xy = v_xy; g_z = v_z; g_f = v_f; g_t = v_t;
    if (u_mode == 0) {
        hit_plane(v_id);
        vec4 pa = fetch(u_planes, 8 * v_id);                 // dz/dx, dz/dy (Z-единицы на единицу XY)
        g_sec = v_id >> 1;
        g_n = normalize((v_id & 1) == 1 ? vec3(pa.x / 16.0, pa.y / 16.0, -1.0) : vec3(-pa.x / 16.0, -pa.y / 16.0, 1.0));
        g_lit = true;
    } else if (u_mode == 1) {
        vec4 e = fetch(u_parts, 5 * v_id + 4);
        hit_wall(e.xy, e.zw);
        g_sec = int(fetch(u_parts, 5 * v_id).z);
        vec2 d = e.zw - e.xy;
        g_n = normalize(vec3(-d.y, d.x, 0.0) + vec3(0.0, 0.0, 1e-9));
        g_lit = true;
    } else {
        g_sec = int(fetch(u_sprites, SPR * v_id + 1).w);
        g_lit = true;
    }
    if (u_mode == 0) {
        bias = own_test(v_id >> 1, false);
        vec4 p1 = fetch(u_planes, 8 * v_id + 1);   // x0, y0
        vec4 p2 = fetch(u_planes, 8 * v_id + 2);   // picnum, shade, pal, stat
        vec4 p3 = fetch(u_planes, 8 * v_id + 3);   // xpan, ypan, factor, портал
        vec4 p4 = fetch(u_planes, 8 * v_id + 4);   // ось U (выравнивание по стене), растяжение
        int pic = int(p2.x), shade = int(p2.y), pal = int(p2.z), stat = int(p2.w);
        int wmode = u_water != 0 ? 2 : 0;
        if ((stat & 1) != 0) {
            g_lit = false;
            col = surface_out(pal, shade, 0.0, sky(pic, p3.x), wmode);
        } else {
            vec2 w = g_xy;
            if ((stat & 64) != 0) {                // BN_PLANE_ALIGN: оси от первой стены
                w -= p1.xy;
                w = vec2(w.x * p4.x + w.y * p4.y, (w.y * p4.x - w.x * p4.y) * p4.z);
            }
            float sc = (stat & 8) != 0 ? 8.0 : 16.0;   // BN_PLANE_DOUBLE
            vec2 t = w / sc;
            if ((stat & 4) != 0) t = t.yx;         // SWAPXY
            if ((stat & 16) != 0) t.x = -t.x;      // XFLIP
            if ((stat & 32) != 0) t.y = -t.y;      // YFLIP
            t += vec2(p3.x, p3.y) / 256.0;
            col = surface_out(pal, shade, p3.z, texel(pic, int(floor(t.x - TIE)), int(floor(t.y - TIE))), wmode);
        }
    } else if (u_mode == 1) {
        vec4 t0 = fetch(u_parts, 5 * v_id);        // верх, низ, сектор, вид
        bias = own_test(int(t0.z), int(t0.w) == 3);
        vec4 t1 = fetch(u_parts, 5 * v_id + 1);    // picnum, shade, pal, cstat
        vec4 t2 = fetch(u_parts, 5 * v_id + 2);    // xrepeat (своей стены), yrepeat, xpan, ypan
        vec4 t3 = fetch(u_parts, 5 * v_id + 3);    // zalign, factor, небо (1), плоскость неба
        int pic = int(t1.x), shade = int(t1.y), pal = int(t1.z), cstat = int(t1.w);
        if (t3.z > 0.5) {
            vec4 s2 = fetch(u_planes, 8 * int(t3.w) + 2), s3 = fetch(u_planes, 8 * int(t3.w) + 3);
            g_lit = false;
            col = surface_out(int(s2.z), int(s2.y), 0.0, sky(int(s2.x), s3.x), 0);
        } else {
            vec4 ti = fetch(u_tiles, pic);
            float th = exp2(ti.w);
            int u = int(floor((g_t * t2.x * 8.0 * 256.0 + t2.z) / 256.0 + TIE));
            if ((cstat & 8) != 0) u = -u - 1;      // BN_WALL_XFLIP: ~u
            float v = (g_z - t3.x) * t2.y / 1024.0 + t2.w * th / 65536.0;
            float vt = TIE;
            if (int(t0.w) != 3) {
                // V как у SW8 (draw_wall_column): на первой строке отрезка y0 (из отрезков владельцев) —
                // прямо, дальше шагом dv с отброшенной дробью: к строке y недобор (y − y0)·φ (Q16).
                // Z строки — по формуле строки (точнее, чем интерполяция по треугольнику).
                float yrow = u_size.y - gl_FragCoord.y;                   // y + 0,5 от верха
                uvec2 ow = texelFetch(u_own, ivec2(gl_FragCoord.xy), 0).rg;
                float zq = g_f * 16.0 * 65536.0 / u_proj.y;                // Z на строку, Q16 (точно)
                float dq = zq * t2.y / 1024.0;                             // шаг V, Q16 (точно)
                float phi = dq - floor(floor(zq) * t2.y / 1024.0);         // недобор шага SW8
                v = (u_cam.z + (yrow - u_proj.w) * zq / 65536.0 - t3.x) * t2.y / 1024.0 + t2.w * th / 65536.0;
                vt = (floor(yrow) - float(ow.g)) * phi / 65536.0;
            }
            if ((cstat & 256) != 0) { v = -v; vt = -vt; }   // BN_WALL_YFLIP
            int c = raw(pic, u, int(floor(v - vt)));
            if (int(t0.w) == 3) {                  // решётка: 255 прозрачен, полупрозрачность по cstat
                if (c == 255) discard;
                int mode = (cstat & 128) == 0 ? 0 : ((cstat & 512) != 0 ? 2 : 1);
                col = surface_out(pal, shade, t3.y, c, mode);
            } else {
                col = surface_out(pal, shade, t3.y, c, 0);
            }
        }
    } else if (u_mode == 3) {
        // M9.6 (ADR-0014): грань модели вокселей. Отсечение — как у спрайта-«лица» (пол и потолок своего
        // сектора — по точке грани, правило SW8 — по центру спрайта); тень — спрайта и глубины центра +
        // грани + AO углов (билинейно, ×2 строки, с округлением — как bn_vox_ao_shade у SW8)
        vec4 s0 = fetch(u_sprites, SPR * v_id), s1 = fetch(u_sprites, SPR * v_id + 1);
        vec4 s2 = fetch(u_sprites, SPR * v_id + 2), s5 = fetch(u_sprites, SPR * v_id + 5);
        own_test(-1, true);
        if (v_z < s2.x || v_z >= s2.y) discard;
        sprite_rule(s1, s2);
        float depth = clamp(v_f / u_size.w, 0.0, 1.0) * 0.5;
        if (u_vox_reset != 0) { gl_FragDepth = 1.0; o_color = vec4(0.0); o_id = uvec2(0u); return; }
        int c = v_vox & 255, face = (v_vox >> 8) & 7, ao = (v_vox >> 11) & 255;
        float a = mix(mix(float(ao & 3), float((ao >> 2) & 3), v_uv.x), mix(float((ao >> 4) & 3), float((ao >> 6) & 3), v_uv.x), v_uv.y);
        float aos = (3.0 - a) * 2.0;
        int aoi = int(floor(aos + 0.5));
        g_xshade = aos - float(aoi);
        vec3 nm = vec3(0.0);
        nm[face >> 1] = (face & 1) == 0 ? 1.0 : -1.0;
        g_n = vec3(nm.x * s5.x - nm.y * s5.y, nm.x * s5.y + nm.y * s5.x, -nm.z);
        g_f = s1.z;                                               // тень по глубине центра, как у спрайтов
        o_color = surface_out(int(s0.z), int(s0.y) + vox_face_shade(face) + aoi, s0.w, c, int(s1.y));
        o_id = uvec2(0u);
        gl_FragDepth = depth;
        return;
    } else {
        // спрайт (sw8_masks.c): тексели — от CPU с учётом отражений, лицо — зажим, пол — вне тайла пусто
        vec4 s0 = fetch(u_sprites, SPR * v_id);      // picnum (кадр), shade, pal, factor
        vec4 s1 = fetch(u_sprites, SPR * v_id + 1);  // вид (0 — лицо, 1 — стена, 2 — пол), прозрачность, глубина лица
        vec4 s2 = fetch(u_sprites, SPR * v_id + 2);  // лицо: Z потолка и пола своего сектора
        int pic = int(s0.x), kind = int(s1.x);
        own_test(-1, true);
        if (kind == 0 && (v_z < s2.x || v_z >= s2.y)) discard;   // лицо: пол и потолок своего сектора
        sprite_rule(s1, s2);
        vec4 ti = fetch(u_tiles, pic);
        float tw = exp2(ti.z), th = exp2(ti.w);
        if (kind == 2 && (v_uv.x < 0.0 || v_uv.y < 0.0 || v_uv.x >= tw || v_uv.y >= th)) discard;
        int u = int(clamp(floor(v_uv.x), 0.0, tw - 1.0)), v = int(clamp(floor(v_uv.y), 0.0, th - 1.0));
        int c = raw(pic, u, v);
        if (c == 255) discard;
        col = surface_out(int(s0.z), int(s0.y), s0.w, c, int(s1.y));
        // лицо — одна глубина на весь спрайт (как сравнение SW8 по центру); стена и пол —
        // своя глубина, чуть ближе к камере: наклейка на стене или полу не мерцает
        float f = kind == 0 ? s1.z : v_f;
        gl_FragDepth = clamp((f - 0.5 - f / 512.0) / u_size.w, 0.0, 1.0) * 0.5;
        o_color = col;
        o_id = uvec2(0u);
        return;
    }
    o_color = col;
    o_id = u_mode == 1 ? uvec2(uint(v_id + 1), 0u) : uvec2(0x80000000u | uint(v_id >> 1), uint(max(g_f, 0.0) * 16.0) + 1u);
    gl_FragDepth = clamp(g_f / u_size.w, 0.0, 1.0) * 0.5 + bias;
}
