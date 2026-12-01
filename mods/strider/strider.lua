-- strider.lua — мод «Шагоход»: новый враг без пересборки движка (M6, ADR-0008, docs/scripting.md).
--
-- Тайлы 1000..1027 — пакет strider.bntiles, который tools/spritebake делает из strider.obj
-- (шаг A и B, выстрел — по 8 направлений; боль; три кадра падения). Спрайт с тайлом 1000 на
-- карте — шагоход. Поведение отличается от встроенных врагов: держит дистанцию, обходит
-- игрока боком и бьёт очередью из трёх сгустков плазмы.

local T = 1000
local WALK_A, WALK_B, FIRE, PAIN, DIE = T, T + 8, T + 16, T + 24, T + 25
local S = bn.state
local SEEN, CW = 2, 8                 -- биты a.flags: цель видна; обход по часовой

local function per_tick(u) return u * 256 // 60 end

-- один сгусток очереди: в игрока, с разбросом
local function shot(a, p)
  local px, py, pz, peye = bn.player(p)
  local dx, dy = px - a.x, py - a.y
  local dist = bn.isqrt(dx * dx + dy * dy) + 1
  local speed = per_tick(1100)
  local spread = bn.rand(-60, 60)
  bn.sound(a, bn.snd.DRONE_SHOT)
  bn.projectile(a, bn.proj.PLASMA, bn.muldiv(dx, speed, dist) + spread, bn.muldiv(dy, speed, dist) - spread,
                bn.muldiv(peye - bn.eye(a), speed, dist))
end

local function think(a)
  if a.cooldown > 0 then a.cooldown = a.cooldown - 1 end
  if a.state == S.PAIN then
    a.pic = PAIN
    a.timer = a.timer - 1
    if a.timer <= 0 then a.state = S.CHASE end
    return
  end
  local p = bn.target(a)
  if p < 0 then return end
  a.target = p
  local tx, ty = bn.player(p)
  local mx, my = a.x, a.y
  if ((bn.tick() + a.id) & 3) == 0 then
    if bn.sees(a, p) then
      a.unseen = 0
      a.gx, a.gy = tx, ty
      a.flags = a.flags | SEEN
    else
      a.flags = a.flags & ~SEEN
    end
  end
  local seen = (a.flags & SEEN) ~= 0
  if not seen then
    a.unseen = a.unseen + 1
    if a.unseen > 900 then a.state = S.SLEEP; a.pic = WALK_A; return end
  end
  local dx, dy
  if seen then dx, dy = tx - mx, ty - my else dx, dy = a.gx - mx, a.gy - my end
  local dist = bn.isqrt(dx * dx + dy * dy)
  local face = bn.atan2(dy, dx)

  -- очередь: три выстрела за полсекунды
  if a.state == S.ATTACK then
    a.ang = face
    a.pic = FIRE
    a.timer = a.timer - 1
    if seen and (a.timer == 24 or a.timer == 16 or a.timer == 8) then shot(a, p) end
    if a.timer <= 0 then
      a.state = S.CHASE
      a.cooldown = bn.rand(70, 130)
    end
    bn.fall(a)
    return
  end
  if seen and a.cooldown == 0 and dist < 9000 then
    a.state = S.ATTACK
    a.timer = 30
    return
  end

  -- движение: издали — к цели, вблизи — боком по кругу (слишком близко — ещё и назад)
  local mang, want = face, false
  local cw = (a.flags & CW) ~= 0
  if seen and dist < 3200 then
    if dist < 1800 then mang = bn.ang(face + (cw and 0x60000000 or 0xA0000000))
    else mang = bn.ang(face + (cw and 0x40000000 or 0xC0000000)) end
    want = true
  elseif dist > 200 then
    want = true
  end
  if want and bn.move(a, mang, 300) then a.flags = a.flags ~ CW end   -- упёрся — в другую сторону
  bn.fall(a)
  a.ang = seen and face or mang
  a.pic = (want and ((bn.tick() // 12) & 1) ~= 0) and WALK_B or WALK_A
end

bn.actor {
  name = "strider",
  pic = WALK_A,
  health = 90, radius = 112, height = 768 * 16, rep = 48,
  frames = { die = DIE, die_count = 3 },
  sounds = { die = bn.snd.DRONE_DIE },
  think = think,
  wake = function(a)
    a.cooldown = bn.rand(30, 60)
    bn.sound(a, bn.snd.DRONE_ALERT)
  end,
  pain = function(a, damage)                   -- пули его не останавливают, взрывы — иногда
    if damage >= 15 and bn.rand(0, 9) < 4 then
      a.state = S.PAIN
      a.timer = 8
      bn.sound(a, bn.snd.TROOPER_PAIN)
    end
  end,
  die = function(a) bn.drop(a, bn.pic.MEDKIT) end,
}
