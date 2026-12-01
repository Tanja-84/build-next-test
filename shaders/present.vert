// present.vert — полноэкранный треугольник без вершинных буферов.
// Строку #version добавляет bn_gl.h: "300 es" для WebGL2, "330 core" для native.
precision highp float;

void main()
{
    // gl_VertexID 0,1,2 → (-1,-1), (3,-1), (-1,3): один треугольник накрывает экран
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
