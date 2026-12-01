/*
 * bn_pics.h — номера тайлов (picnum): контракт между картами, игрой (src/sim) и рендером.
 *
 * Карты ссылаются на тайлы по номеру, игра узнаёт по номеру тип объекта (враг, предмет,
 * эффектор) и выбирает кадры анимации, рендер рисует тайл с этим номером. Поэтому номера
 * закреплены: новые — только в конец, старые не переиспользуются (HANDBOOK §7.1).
 *
 * До своего художественного набора (M6, контент-пайплайн) все тайлы генерируются
 * процедурно (render/sw8/sw8_tiles.c). Тайл с флагом ROT5 и следующие 4 — кадры
 * «8 направлений» (анфас … спина), номер блока — первый из пяти.
 */
#ifndef BN_PICS_H
#define BN_PICS_H

enum {
    /* M2–M3: текстуры и спрайты тестового набора */
    BN_PIC_BRICK = 0, BN_PIC_FLOOR_TILE = 1, BN_PIC_CEIL_PANEL = 2, BN_PIC_MOSS = 3,
    BN_PIC_SKY = 4,                 /* панорама 256×128 */
    BN_PIC_CONCRETE = 5, BN_PIC_PLANKS = 6, BN_PIC_METAL = 7, BN_PIC_TEST_F = 8,
    BN_PIC_GRATE = 9,               /* решётка: маскированная стена с дырами */
    BN_PIC_GLASS = 10,              /* стекло: для прозрачной маскированной стены */
    BN_PIC_MIRROR = 11,             /* зеркало (BN_TILE_MIRROR) */
    BN_PIC_POSTER = 12,             /* плакат: спрайт-стена */
    BN_PIC_RUG = 13,                /* коврик: спрайт-пол */
    BN_PIC_LAMP = 14,               /* фонарь 32×64, светящаяся лампа (M5: разбивается выстрелом) */
    BN_PIC_BARREL = 15,             /* бочка 32×64 */
    BN_PIC_SENTRY = 16,             /* «часовой»: 16..20 — 5 кадров на 8 направлений (ROT5) */
    BN_PIC_TREE = 21,               /* дерево 64×128 */
    BN_PIC_CROSSHAIR = 22,          /* прицел 16×16 (HUD) */
    BN_PIC_VIEWSCREEN = 23,         /* экран 128×128: сюда рисует камера (M3) */
    BN_PIC_HUD_PANEL = 24,          /* панель HUD 128×32 */

    /* M5: маркеры и интерактивный мир (docs/formats/TAGS.md) */
    BN_PIC_EFFECTOR = 25,           /* маркер эффектора (lotag — тип SE); в игре невидим */
    BN_PIC_LOCATOR = 26,            /* маркер точки маршрута поезда; в игре невидим */
    BN_PIC_SWITCH_OFF = 27,         /* выключатель на стене: выкл. / вкл. (номер + 1) */
    BN_PIC_SWITCH_ON = 28,
    BN_PIC_DOOR = 29,               /* дверная панель */
    BN_PIC_DOOR_RED = 30,           /* дверь под красный ключ */
    BN_PIC_DOOR_BLUE = 31,          /* дверь под синий ключ */
    BN_PIC_CRACK = 32,              /* треснувшая стена (SE 13: подрыв) */
    BN_PIC_RUBBLE = 33,             /* разрушенная стена после подрыва */
    BN_PIC_WATER = 34,              /* поверхность воды */
    BN_PIC_CONVEYOR = 35,           /* лента конвейера */
    BN_PIC_TELEPAD = 36,            /* площадка телепорта */
    BN_PIC_EXIT = 37,               /* табличка и кнопка выхода */
    BN_PIC_LAMP_BROKEN = 38,        /* разбитый фонарь */
    BN_PIC_HAZARD = 39,             /* жёлто-чёрные полосы (края лифтов) */

    /* M5: враги (ROT5 — блок из 5 кадров) */
    BN_PIC_TROOPER_WALK_A = 40,     /* «пехотинец»: шаг, фаза A (ROT5) */
    BN_PIC_TROOPER_WALK_B = 45,     /* шаг, фаза B (ROT5) */
    BN_PIC_TROOPER_FIRE = 50,       /* выстрел (ROT5) */
    BN_PIC_TROOPER_PAIN = 55,       /* боль (один кадр) */
    BN_PIC_TROOPER_DIE = 56,        /* смерть: 56..59 */
    BN_PIC_DRONE = 60,              /* «дрон»: полёт (ROT5) */
    BN_PIC_DRONE_FIRE = 65,         /* выстрел (ROT5) */
    BN_PIC_DRONE_DIE = 70,          /* смерть: 70..72 */

    /* M5: снаряды и эффекты */
    BN_PIC_PUFF = 73,               /* искры от пули */
    BN_PIC_ROCKET = 74,
    BN_PIC_PLASMA = 75,             /* сгусток дрона */
    BN_PIC_GRENADE = 76,
    BN_PIC_EXPLOSION = 77,          /* взрыв: 77..80 */
    BN_PIC_DEBRIS = 81,             /* обломок */

    /* M5: предметы */
    BN_PIC_HEALTH = 82,             /* аптечка малая */
    BN_PIC_MEDKIT = 83,             /* аптечка большая */
    BN_PIC_ARMOR = 84,
    BN_PIC_AMMO_PISTOL = 85,
    BN_PIC_AMMO_ROCKETS = 86,
    BN_PIC_AMMO_GRENADES = 87,
    BN_PIC_WEAPON_LAUNCHER = 88,    /* ракетница */
    BN_PIC_WEAPON_GRENADES = 89,    /* ящик гранат (даёт оружие) */
    BN_PIC_KEY_RED = 90,
    BN_PIC_KEY_BLUE = 91,

    /* M5: оружие в руках (HUD): покой и выстрел */
    BN_PIC_VIEW_PISTOL = 92,
    BN_PIC_VIEW_PISTOL_FIRE = 93,
    BN_PIC_VIEW_LAUNCHER = 94,
    BN_PIC_VIEW_LAUNCHER_FIRE = 95,
    BN_PIC_VIEW_GRENADE = 96,
    BN_PIC_VIEW_GRENADE_THROW = 97,

    BN_PIC_COUNT = 98
};

#endif /* BN_PICS_H */
