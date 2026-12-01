-- items.lua — предметы: здоровье, броня, ключи (ADR-0008, docs/scripting.md).
--
-- bn.item{ pic, pickup } — спрайт с тайлом pic на карте становится предметом. Игрок касается
-- его — движок зовёт pickup(p): вернуть true, если предмет взят (тогда он исчезает), и, по
-- желанию, сообщение и звук (по умолчанию bn.snd.PICKUP). Вспышку подбора даёт движок.
-- Патроны и оружие — в weapons.lua.

local function heal(pic, n, msg)
  bn.item {
    pic = pic,
    pickup = function(p)
      if p.health >= 100 then return false end
      p.health = bn.clamp(p.health + n, 0, 100)
      return true, msg
    end,
  }
end

heal(bn.pic.HEALTH, 25, bn.msg.HEALTH)
heal(bn.pic.MEDKIT, 50, bn.msg.MEDKIT)

bn.item {
  pic = bn.pic.ARMOR,
  pickup = function(p)
    if p.armor >= 100 then return false end
    p.armor = bn.clamp(p.armor + 50, 0, 100)
    return true, bn.msg.ARMOR
  end,
}

local function key(pic, k, msg)
  bn.item {
    pic = pic,
    pickup = function(p)
      p.keys = p.keys | k
      return true, msg, bn.snd.PICKUP_KEY
    end,
  }
end

key(bn.pic.KEY_RED, bn.key.RED, bn.msg.KEY_RED)
key(bn.pic.KEY_BLUE, bn.key.BLUE, bn.msg.KEY_BLUE)
