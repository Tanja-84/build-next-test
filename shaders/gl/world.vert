// world.vert — GPU-бэкенд «Millennium» (M9, ADR-0010): полы, потолки, стены, решётки, спрайты.
// Общее подмножество GLSL ES 3.00 / GLSL 3.30, строку #version добавляет код.
//
// Z вершины полов и стен считается здесь из таблицы плоскостей (8 texel на плоскость): двери и
// лифты меняют таблицу, а не сетку. Спрайты (режим 2) приходят с готовыми точками мира (их
// строит CPU каждый кадр — как SW8). Проекция — как у SW8: горизонтальный фокус W/2 (90°),
// вертикальный — с пикселем 1:1,2, наклон взгляда — сдвиг горизонта (Y-shearing).
// Координаты камеры: f — вперёд, r — вправо, u — вниз (Z/16), как в bn_vis.
//
// M9.4 (ADR-0011): кадр рисуется по видам SW8 (основной, зеркала, порталы). У каждого вида своя
// камера; отражённый вид — с отражённой по X проекцией (u_flip); у вида через стену-портал стена
// целиком по сторону камеры от прямой портала не видна (как bn_vis_set_clip_line у SW8).
// Окна TROR и стен-порталов рисуются как обычные плоскости и стены: где SW8 открыл вид, пиксели
// принадлежат ему и фрагменты родителя отбрасываются (world.frag). Решётки — только по списку
// вида (u_only), спрайты — тоже по списку вида (строит CPU).
precision highp float;
precision highp int;
precision highp sampler2D;

uniform sampler2D u_planes;   // RGBA32F: плоскость p — texel 8p…8p+7
uniform sampler2D u_parts;    // RGBA32F: часть стены k — texel 5k…5k+4
uniform int   u_mode;         // 0 — полы и потолки, 1 — части стен, 2 — спрайты
uniform int   u_pass;         // 0 — непрозрачное, 1 — полупрозрачное (по одному, сзади вперёд)
uniform vec3  u_cam;          // x, y, z камеры (Z — в Z-единицах)
uniform vec2  u_dir;          // cos, sin угла взгляда
uniform vec4  u_proj;         // focal, focal_y, cx, horizon (пиксели)
uniform vec4  u_size;         // W, H, near, far
uniform float u_flip;         // 1 — обычный вид, −1 — отражённый по X (зеркало)
uniform int   u_only;         // ≥ 0 — рисовать только эту плоскость (часть стены), −1 — все
uniform vec4  u_clip;         // прямая отсечения вида через стену-портал: a.xy, b.xy
uniform float u_clip_cam;     // сторона камеры: ±1, 0 — отсечения нет

layout(location = 0) in vec2  a_xy;      // точка (мир)
layout(location = 1) in int   a_id;      // плоскость / часть стены / спрайт
layout(location = 2) in vec2  a_other;   // режим 1: другой конец стены
layout(location = 3) in int   a_corner;  // режим 1: бит 0 — конец стены, бит 1 — низ
layout(location = 4) in float a_z;       // режим 2: Z точки спрайта
layout(location = 5) in vec2  a_uv;      // режим 2: тексели (с учётом отражений)

out vec2  v_xy;
out float v_z;
out float v_f;
out float v_t;
out vec2  v_uv;
flat out int v_id;

vec4 fetch(sampler2D s, int i) { return texelFetch(s, ivec2(i & 4095, i >> 12), 0); }

// как bn_vis_beyond_clip: точка по ту сторону прямой портала, что и вид (не со стороны камеры)
bool beyond_clip(vec2 p)
{
    float c = (u_clip.z - u_clip.x) * (p.y - u_clip.y) - (u_clip.w - u_clip.y) * (p.x - u_clip.x);
    return u_clip_cam > 0.0 ? c < 0.0 : c > 0.0;
}

float plane_z(int p, vec2 xy)
{
    vec4 a = fetch(u_planes, 8 * p), b = fetch(u_planes, 8 * p + 1);
    return a.z + a.x * (xy.x - b.x) + a.y * (xy.y - b.y);
}

void main()
{
    v_id = a_id;
    v_t = 0.0;
    v_uv = a_uv;
    float z;
    bool vis = true;
    if (u_mode == 0) {
        z = plane_z(a_id, a_xy);
        // плоскость видна только со своей стороны: пол — сверху, потолок — снизу
        float zc = plane_z(a_id, u_cam.xy);
        bool is_floor = (a_id & 1) == 1;
        vis = is_floor ? zc > u_cam.z : zc < u_cam.z;
    } else if (u_mode == 1) {
        vec4 t0 = fetch(u_parts, 5 * a_id);              // верх, низ, сектор, вид
        int top = int(t0.x), bot = int(t0.y), sec = int(t0.z), kind = int(t0.w);
        float zc = plane_z(2 * sec, a_xy), zf = plane_z(2 * sec + 1, a_xy);
        float zt = clamp(plane_z(top, a_xy), zc, zf);
        float zb = clamp(plane_z(bot, a_xy), zc, zf);
        if (kind == 2) {                                  // низ ступени — не выше низа верхней
            float nc = clamp(plane_z(2 * (top >> 1), a_xy), zc, zf);
            zt = clamp(plane_z(top, a_xy), nc, zf);
        }
        z = (a_corner & 2) != 0 ? zb : zt;
        v_t = float(a_corner & 1);
        // стена видна только с лицевой стороны (камера справа от направления стены)
        vec2 a = (a_corner & 1) == 0 ? a_xy : a_other, b = (a_corner & 1) == 0 ? a_other : a_xy;
        float cross = (b.y - a.y) * (a.x - u_cam.x) - (b.x - a.x) * (a.y - u_cam.y);
        if (cross < 0.0) vis = false;
        // полупрозрачная решётка — только в своём проходе (сзади вперёд, по одной)
        bool trans = (int(fetch(u_parts, 5 * a_id + 1).w) & 128) != 0;
        if (u_pass == 0 && kind == 3 && trans) vis = false;
        if (kind == 3 && u_only < 0) vis = false;           // решётки — только по списку вида SW8
        if (u_clip_cam != 0.0 && !beyond_clip(a_xy) && !beyond_clip(a_other)) vis = false;
    } else {
        z = a_z;                                          // спрайт: точки — от CPU
    }
    if (u_mode != 2 && u_only >= 0 && a_id != u_only) vis = false;
    v_xy = a_xy;
    v_z = z;
    float dx = a_xy.x - u_cam.x, dy = a_xy.y - u_cam.y;
    float f = dx * u_dir.x + dy * u_dir.y;
    float r = dy * u_dir.x - dx * u_dir.y;
    float u = (z - u_cam.z) / 16.0;
    v_f = f;
    float W = u_size.x, H = u_size.y, n = u_size.z, fa = u_size.w;
    vec4 clip;
    clip.x = (r * (2.0 * u_proj.x / W) + f * (2.0 * u_proj.z / W - 1.0)) * u_flip;
    clip.y = -u * (2.0 * u_proj.y / H) + f * (1.0 - 2.0 * u_proj.w / H);
    clip.z = f * (fa + n) / (fa - n) - 2.0 * fa * n / (fa - n);
    clip.w = f;
    gl_Position = vis ? clip : vec4(0.0, 0.0, 2.0, 1.0);   // невидимое — за дальней плоскостью
}
