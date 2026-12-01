// shadow.frag — атлас теней true color (M9.5): в глубину грани — расстояние до источника / радиус.
// Вершинный шейдер — world.vert с u_face ≥ 0 (та же геометрия, Z — из таблицы плоскостей).
precision highp float;
precision highp int;

uniform vec4 u_light;         // x, y, z/16, радиус
in vec2  v_xy;
in float v_z;

void main()
{
    vec3 v = vec3(v_xy, v_z / 16.0) - u_light.xyz;
    gl_FragDepth = clamp(length(v) / u_light.w, 0.0, 1.0);
}
