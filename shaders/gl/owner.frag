// owner.frag — владелец отрезка и его первая строка в карту владельцев (RG32UI), M9.4, ADR-0011.
precision highp float;
precision highp int;

flat in uint v_owner;
flat in uint v_y0;
layout(location = 0) out uvec2 o_owner;

void main()
{
    o_owner = uvec2(v_owner, v_y0);
}
