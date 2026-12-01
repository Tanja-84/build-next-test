-- weapons.lua — оружие игрока и его патроны (ADR-0008, docs/scripting.md).
--
-- bn.weapon{...} описывает оружие; номер слота — порядок описания (0, 1, 2 — клавиши 1, 2, 3).
-- Общее делает движок: прицел (угол и наклон взгляда, вертикальный автоприцел), расход
-- патрона, перезарядку `interval`, шум выстрела (будит врагов). Хук fire(p, ang, slope)
-- решает, что вылетает: p — вид игрока, ang — угол взгляда (BAM), slope — наклон прицела
-- (Z на 16384 единиц пути). Выстрел идёт из ствола: bn.shoot — луч, bn.projectile — снаряд
-- (скорость Q8 за тик).

local function per_tick(u) return u * 256 // 60 end   -- единиц в секунду → Q8 за тик

-- Направление взгляда: единичный вектор Q14 (как в движке: синус Q30 >> 16).
local function dir(ang) return bn.sar(bn.cos(ang), 16), bn.sar(bn.sin(ang), 16) end

local PISTOL = bn.weapon {
  name = "PISTOL", interval = 18, max_ammo = 200, start = 48,   -- 3,3 выстрела в секунду
  view = bn.pic.VIEW_PISTOL, view_fire = bn.pic.VIEW_PISTOL_FIRE, fire_time = 4,
  fire = function(p, ang, slope)
    local a = bn.ang(ang + bn.rand(-2, 2) * 0x400000)            -- разброс ±2 «шага» по 0,35°
    bn.sound(p, bn.snd.PISTOL)
    local jitter = bn.rand(-48, 48)
    local damage = bn.rand(9, 14)
    bn.shoot(p, a, slope + jitter, damage)
  end,
}

local LAUNCHER = bn.weapon {
  name = "LAUNCHER", interval = 48, max_ammo = 30,
  view = bn.pic.VIEW_LAUNCHER, view_fire = bn.pic.VIEW_LAUNCHER_FIRE, fire_time = 5,
  fire = function(p, ang, slope)
    local speed = per_tick(1400)
    local cx, cy = dir(ang)
    bn.sound(p, bn.snd.LAUNCHER)
    bn.projectile(p, bn.proj.ROCKET, bn.div(cx * speed, 16384), bn.div(cy * speed, 16384), bn.div(slope * speed, 16384))
  end,
}

local GRENADES = bn.weapon {
  name = "GRENADES", interval = 42, max_ammo = 20,
  view = bn.pic.VIEW_GRENADE, view_fire = bn.pic.VIEW_GRENADE_THROW, fire_time = 22, hide_empty = true,
  fire = function(p, ang, slope)
    local speed = per_tick(720)
    local cx, cy = dir(ang)
    bn.sound(p, bn.snd.THROW)
    -- бросок: плюс скорость игрока и чуть вверх
    bn.projectile(p, bn.proj.GRENADE, bn.div(cx * speed, 16384) + p.vx, bn.div(cy * speed, 16384) + p.vy,
                  bn.div(slope * speed, 16384) - per_tick(280 * 16))
  end,
}

-- Патроны: не берутся, если запас полон; bn.set_ammo сам ограничивает запас max_ammo.
local function ammo(pic, slot, n, msg, gives_weapon)
  bn.item {
    pic = pic,
    pickup = function(p)
      if bn.ammo(p, slot) >= bn.max_ammo(slot) then return false end
      bn.set_ammo(p, slot, bn.ammo(p, slot) + n)
      if gives_weapon then p.weapons = p.weapons | (1 << slot) end
      return true, msg
    end,
  }
end

-- Само оружие: всегда берётся; новое — сразу в руки (с короткой паузой перед выстрелом).
local function weapon(pic, slot, n, msg)
  bn.item {
    pic = pic,
    pickup = function(p)
      local fresh = (p.weapons & (1 << slot)) == 0
      p.weapons = p.weapons | (1 << slot)
      bn.set_ammo(p, slot, bn.ammo(p, slot) + n)
      if fresh then
        p.weapon = slot
        p.fire_timer = 20
      end
      return true, msg, bn.snd.PICKUP_WEAPON
    end,
  }
end

ammo(bn.pic.AMMO_PISTOL, PISTOL, 20, bn.msg.AMMO_PISTOL)
ammo(bn.pic.AMMO_ROCKETS, LAUNCHER, 5, bn.msg.AMMO_ROCKETS)
ammo(bn.pic.AMMO_GRENADES, GRENADES, 3, bn.msg.AMMO_GRENADES, true)   -- гранаты — сами себе оружие
weapon(bn.pic.WEAPON_LAUNCHER, LAUNCHER, 6, bn.msg.LAUNCHER)
weapon(bn.pic.WEAPON_GRENADES, GRENADES, 5, bn.msg.GRENADES)
