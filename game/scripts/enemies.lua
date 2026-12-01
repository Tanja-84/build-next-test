-- enemies.lua — враги «вертикального среза»: пехотинец и дрон (ADR-0008, docs/scripting.md).
--
-- Сценарий решает, движок выполняет. Хук получает таблицу-вид актёра `a`: поля state, timer,
-- cooldown, unseen, wander, wander_ang, gx, gy, flags, target, health, pic, ang можно менять
-- (движок заберёт их после вызова); x, y, z, sector, id — только читать (их меняют службы
-- движка: bn.move, bn.fall, bn.hover). Своего состояния у сценария нет: всё, что нужно помнить,
-- — в полях актёра.
--
-- Только целые числа: деление — `//` (вниз) или bn.div (к нулю, как в C), сдвиг вправо со
-- знаком — bn.sar, углы — 32-битные BAM (bn.ang обрезает до 32 бит).

local S = bn.state                 -- SLEEP, CHASE, ATTACK, PAIN, DYING
local SEEN = 2                     -- бит a.flags: цель видна (бит 1 — «на земле» — ставит движок)
local SLEEP_AFTER = 900            -- тиков без цели → снова спать (15 с)
local ATTACK_RANGE = 7000

local function per_tick(u) return u * 256 // 60 end   -- единиц в секунду → Q8 за тик

-- Выстрел: пехотинец — луч с разбросом (дальше — промахи чаще), дрон — сгусток плазмы.
local function attack(a, p, def)
  local px, py, pz, peye, pheight = bn.player(p)
  local ex, ey, ez = a.x, a.y, bn.eye(a)
  local dx, dy = px - ex, py - ey
  local dist = bn.isqrt(dx * dx + dy * dy) + 1
  if def.weapon == "hitscan" then
    local tz = pz - pheight * 5 // 8
    local spread = 3 + dist // 1024
    local ang = bn.ang(bn.atan2(dy, dx) + bn.rand(-spread, spread) * 0x800000)
    local vz = bn.i32(bn.muldiv(tz - ez, 16384, dist)) + bn.rand(-spread, spread) * 64
    bn.sound(a, def.sounds.shot)
    bn.shoot(a, ang, vz, bn.rand(def.damage[1], def.damage[2]))
  else
    local speed = per_tick(def.shot_speed)
    local vx, vy = bn.muldiv(dx, speed, dist), bn.muldiv(dy, speed, dist)
    local vz = bn.muldiv(peye - ez, speed, dist)
    bn.sound(a, def.sounds.shot)
    bn.projectile(a, def.projectile, vx, vy, vz)
  end
end

-- «Мозг» бодрствующего врага: видеть, преследовать, атаковать, обходить, засыпать.
local function think(a, def)
  if a.cooldown > 0 then a.cooldown = a.cooldown - 1 end
  if a.state == S.PAIN then
    a.pic = def.frames.pain
    a.timer = a.timer - 1
    if a.timer <= 0 then a.state = S.CHASE end
    return
  end
  local p = bn.target(a)
  if p < 0 then return end
  a.target = p
  local tx, ty = bn.player(p)
  local mx, my = a.x, a.y
  -- видимость — раз в 4 тика (у каждого врага свой сдвиг)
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
    if a.unseen > SLEEP_AFTER then
      a.state = S.SLEEP                -- движок переносит спящего в список «спящих»
      a.pic = def.frames.idle
      return
    end
  end
  local dx, dy
  if seen then dx, dy = tx - mx, ty - my else dx, dy = a.gx - mx, a.gy - my end
  local dist = bn.isqrt(dx * dx + dy * dy)

  if a.state == S.ATTACK then
    a.ang = bn.atan2(ty - my, tx - mx)
    a.pic = def.frames.fire
    a.timer = a.timer - 1
    if a.timer == 8 and seen then attack(a, p, def) end
    if a.timer <= 0 then
      a.state = S.CHASE
      a.cooldown = bn.rand(def.cooldown[1], def.cooldown[2])
    end
    return
  end
  if seen and a.cooldown == 0 and dist < ATTACK_RANGE and bn.rand(0, 24) == 0 then
    a.state = S.ATTACK
    a.timer = 16
    return
  end

  -- движение: к цели; вплотную — стоп (дрон держит дистанцию); упёрся — обход в сторону
  local want = false
  local mang = bn.atan2(dy, dx)
  if a.wander > 0 then
    a.wander = a.wander - 1
    mang = bn.ang(a.wander_ang)
    want = true
  elseif def.flies then
    if dist > 1400 or (not seen and dist > 64) then want = true
    elseif seen and dist < 800 then mang = bn.ang(mang + 0x80000000); want = true end
  elseif dist > (seen and 600 or 64) then
    want = true
  end
  if want then
    local hit = bn.move(a, mang, def.speed)
    if hit and a.wander == 0 then
      a.wander = bn.rand(20, 45)
      local side = (bn.rand(0, 1) ~= 0) and 0x40000000 or 0xC0000000
      local jitter = bn.rand(-16, 16) * 0x1000000
      a.wander_ang = bn.i32(mang + side + jitter)
    end
    if not seen and dist < 96 then
      a.gx = mx + bn.rand(-600, 600)
      a.gy = my + bn.rand(-600, 600)
    end
  end
  if def.flies then bn.hover(a, p) else bn.fall(a) end
  a.ang = seen and bn.atan2(ty - my, tx - mx) or mang
  if def.flies then
    a.pic = def.frames.idle
  elseif want and ((bn.tick() // 10) & 1) ~= 0 then
    a.pic = def.frames.walk_b
  else
    a.pic = def.frames.walk_a
  end
end

-- Общие хуки: проснулся, больно, погиб.
local function wake(a, def)
  a.cooldown = bn.rand(20, 60)
  bn.sound(a, def.sounds.alert)
end

local function pain(a, def, damage)
  if damage >= 6 and bn.rand(0, 9) < 6 then
    a.state = S.PAIN
    a.timer = 10
    bn.sound(a, def.sounds.pain)
  end
end

local function die(a, def)
  if def.drop and bn.rand(0, 1) ~= 0 then bn.drop(a, def.drop) end
end

-- Описание врага: данные + хуки. Движок вызывает think, wake, pain, die.
local function enemy(def)
  def.think = function(a) think(a, def) end
  def.wake = function(a) wake(a, def) end
  def.pain = function(a, damage) pain(a, def, damage) end
  def.die = function(a) die(a, def) end
  bn.actor(def)
end

enemy {
  name = "trooper",
  pic = bn.pic.TROOPER_WALK_A,           -- спрайт с этим тайлом на карте — пехотинец
  health = 30, radius = 80, height = 640 * 16, speed = 420, rep = 40,
  weapon = "hitscan", damage = { 5, 9 }, cooldown = { 50, 110 },
  frames = { idle = bn.pic.TROOPER_WALK_A, walk_a = bn.pic.TROOPER_WALK_A, walk_b = bn.pic.TROOPER_WALK_B,
             fire = bn.pic.TROOPER_FIRE, pain = bn.pic.TROOPER_PAIN, die = bn.pic.TROOPER_DIE, die_count = 4 },
  sounds = { alert = bn.snd.TROOPER_ALERT, pain = bn.snd.TROOPER_PAIN, die = bn.snd.TROOPER_DIE, shot = bn.snd.TROOPER_SHOT },
  drop = bn.pic.AMMO_PISTOL,             -- иногда роняет патроны
}

enemy {
  name = "drone",
  pic = bn.pic.DRONE,
  health = 24, radius = 80, height = 384 * 16, speed = 520, rep = 24,
  flies = true, lift = 320 * 16,         -- на карте — над полом на 320
  weapon = "projectile", projectile = bn.proj.PLASMA, shot_speed = 900, cooldown = { 70, 140 },
  frames = { idle = bn.pic.DRONE, fire = bn.pic.DRONE_FIRE, pain = bn.pic.DRONE, die = bn.pic.DRONE_DIE, die_count = 3 },
  falls = true,                          -- гибнет: падает и взрывается
  sounds = { alert = bn.snd.DRONE_ALERT, pain = bn.snd.TROOPER_PAIN, die = bn.snd.DRONE_DIE, shot = bn.snd.DRONE_SHOT },
}
