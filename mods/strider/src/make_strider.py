#!/usr/bin/env python3
"""make_strider.py — low-poly модель «шагохода» для мода strider (своя, из коробок).

Пишет strider.obj и strider.mtl рядом с модом (каталог выше). Позы — объекты OBJ:
walk_a, walk_b (шаг), fire (выстрел со вспышкой), pain (откинулся), die1..die3 (падение).
Система — как ждёт tools/spritebake: Y вверх, начало координат на полу, смотрит в −Z,
правый бок — +X (там пушка). Числа пишутся с 4 знаками: файл одинаков при каждом запуске.

    python3 mods/strider/src/make_strider.py
"""
import math
import os

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.dirname(HERE)


class Obj:
    def __init__(self):
        self.lines = ["# strider.obj — сгенерировано make_strider.py, не править вручную",
                      "mtllib strider.mtl"]
        self.nv = 0

    def obj(self, name):
        self.lines.append("o " + name)

    def box(self, mat, c, size, rx=0.0, rz=0.0, pivot=None):
        """Коробка: центр c, размеры size, поворот вокруг X (наклон вперёд/назад) и Z (вбок)
        вокруг pivot (по умолчанию — центр)."""
        cx, cy, cz = c
        sx, sy, sz = (s / 2 for s in size)
        px, py, pz = pivot if pivot else c
        pts = []
        for (dx, dy, dz) in [(-1, -1, -1), (1, -1, -1), (1, 1, -1), (-1, 1, -1),
                             (-1, -1, 1), (1, -1, 1), (1, 1, 1), (-1, 1, 1)]:
            x, y, z = cx + dx * sx - px, cy + dy * sy - py, cz + dz * sz - pz
            a = math.radians(rx)
            y, z = y * math.cos(a) - z * math.sin(a), y * math.sin(a) + z * math.cos(a)
            b = math.radians(rz)
            x, y = x * math.cos(b) - y * math.sin(b), x * math.sin(b) + y * math.cos(b)
            pts.append((x + px, y + py, z + pz))
        self.lines.append("usemtl " + mat)
        for p in pts:
            self.lines.append("v %.4f %.4f %.4f" % p)
        for f in ["1 2 3 4", "5 6 7 8", "1 2 6 5", "3 4 8 7", "1 4 8 5", "2 3 7 6"]:
            self.lines.append("f " + " ".join(str(int(i) - 9) for i in f.split()))
        self.nv += 8


def leg(o, side, step, bend=0.0, drop=0.0):
    """Нога: бедро и голень с ботинком. side — −1 левая, +1 правая; step — вынос стопы по Z."""
    x = 4.2 * side
    hip_y = 15.0 - drop
    knee = (x, hip_y - 5.5, step * 0.5 - 1.5 - bend)
    foot = (x, 1.0, step)
    o.box("joint", (x, hip_y, 0.0), (2.6, 2.6, 2.6))
    o.box("legs", ((x + knee[0]) / 2, (hip_y + knee[1]) / 2, (0 + knee[2]) / 2), (2.2, 6.5, 2.4),
          rx=math.degrees(math.atan2(knee[2], hip_y - knee[1])) * -1)
    o.box("joint", knee, (2.4, 2.4, 2.4))
    o.box("legs", ((knee[0] + foot[0]) / 2, (knee[1] + 2.0) / 2, (knee[2] + foot[2]) / 2), (2.0, knee[1] - 2.0, 2.0),
          rx=math.degrees(math.atan2(foot[2] - knee[2], knee[1] - 2.0)))
    o.box("legs", (x, 1.0, foot[2] - 0.8), (3.0, 2.0, 5.0))


def body(o, tilt=0.0, drop=0.0, flash=False, recoil=0.0):
    """Корпус с бронёй, «глазом» спереди, антенной и пушкой на правом боку."""
    piv = (0.0, 15.0 - drop, 0.0)
    y = 20.0 - drop
    o.box("hull", (0.0, y, 0.0), (9.0, 8.0, 8.0), rx=tilt, pivot=piv)
    o.box("armor", (0.0, y + 4.6, -0.5), (8.0, 1.6, 7.0), rx=tilt, pivot=piv)
    o.box("armor", (-5.0, y + 0.5, 0.0), (1.4, 6.0, 7.0), rx=tilt, pivot=piv)
    o.box("eye", (-1.5, y + 1.5, -4.2), (3.0, 1.6, 0.6), rx=tilt, pivot=piv)
    o.box("hull", (-3.0, y + 7.0, 2.0), (0.6, 4.0, 0.6), rx=tilt, pivot=piv)
    # пушка: кронштейн и ствол вперёд (−Z)
    o.box("joint", (5.4, y + 0.5, 0.0), (1.8, 2.4, 2.4), rx=tilt, pivot=piv)
    o.box("gun", (7.0, y + 0.5, -2.5 + recoil), (2.6, 2.6, 9.0), rx=tilt, pivot=piv)
    o.box("gun", (7.0, y + 0.5, -7.4 + recoil), (1.6, 1.6, 1.6), rx=tilt, pivot=piv)
    if flash:
        o.box("flash", (7.0, y + 0.5, -9.6), (3.4, 3.4, 2.4), rx=tilt, pivot=piv)


def main():
    o = Obj()
    o.obj("walk_a")
    leg(o, -1, -4.0)
    leg(o, 1, 3.0, bend=1.0)
    body(o)
    o.obj("walk_b")
    leg(o, -1, 3.0, bend=1.0)
    leg(o, 1, -4.0)
    body(o)
    o.obj("fire")
    leg(o, -1, -1.5)
    leg(o, 1, 1.5)
    body(o, flash=True, recoil=1.2)
    o.obj("pain")
    leg(o, -1, 0.5)
    leg(o, 1, 0.5)
    body(o, tilt=18.0)
    o.obj("die1")
    leg(o, -1, 1.0, drop=2.0)
    leg(o, 1, 1.0, drop=2.0)
    body(o, tilt=30.0, drop=2.0)
    o.obj("die2")
    leg(o, -1, 2.5, bend=2.0, drop=6.0)
    leg(o, 1, 2.0, bend=2.0, drop=6.0)
    body(o, tilt=55.0, drop=8.0)
    o.obj("die3")
    o.box("legs", (-4.0, 1.0, 3.0), (2.2, 2.0, 9.0))
    o.box("legs", (4.0, 1.0, 2.0), (2.2, 2.0, 9.0))
    o.box("joint", (-4.0, 2.2, -1.0), (2.6, 2.4, 2.6))
    o.box("hull", (0.0, 3.5, -3.0), (9.0, 5.0, 8.0), rx=-10.0)
    o.box("armor", (0.0, 6.4, -3.5), (8.0, 1.4, 6.5), rx=-10.0)
    o.box("gun", (6.5, 2.0, -6.0), (2.6, 2.6, 9.0), rz=20.0)
    with open(os.path.join(OUT, "strider.obj"), "w", newline="\n") as f:
        f.write("\n".join(o.lines) + "\n")
    with open(os.path.join(OUT, "strider.mtl"), "w", newline="\n") as f:
        f.write("""# strider.mtl — материалы шагохода (bn_ramp — рампа палитры Build-Next)
newmtl hull
Kd 0.40 0.44 0.47
bn_ramp STEEL
newmtl armor
Kd 0.62 0.55 0.30
bn_ramp KHAKI
newmtl legs
Kd 0.33 0.33 0.35
bn_ramp METAL
newmtl joint
Kd 0.85 0.45 0.12
bn_ramp ORANGE
newmtl gun
Kd 0.28 0.28 0.30
bn_ramp GRAY
newmtl eye
Kd 0.20 1.00 0.90
Ke 0.2 1 0.9
newmtl flash
Kd 1.00 0.80 0.30
Ke 1 0.8 0.3
""")
    print("strider.obj: %d vertices" % o.nv)


if __name__ == "__main__":
    main()
