/*
 * edrobot.h — «робот-пользователь» редактора (приёмка M7): строит карту ref в пустом мире
 * только через события интерфейса bn_edui — указатель, клавиши, панель свойств, — как это
 * сделал бы человек мышью и клавиатурой. Включённая запись (bn_edui_record) даёт журнал
 * действий, который потом проигрывается в редакторе на native и в браузере.
 *
 * Порядок (как в test_edit: rebuild_slice): контуры секторов от больших к меньшим (SPACE по
 * углам, замыкание — на первом углу); колонны — внутренний сектор и CTRL+DELETE; свойства
 * секторов (SHIFT+TAB) и стен (TAB у стены, крупный масштаб); спрайты (S, TAB); старт (P,
 * SHIFT+P). Перед каждым TAB робот проверяет, что под курсором именно нужный объект.
 */
#ifndef BN_EDROBOT_H
#define BN_EDROBOT_H

#include <stddef.h>
#include <stdint.h>
#include "editor/bn_edui.h"

/* Построить ref. 0 — успех; иначе −1 и причина в err. */
int bn_edrobot_build(bn_edui *ui, const bn_world *ref, char *err, size_t errlen);

/* Карты совпадают без учёта порядка: стены по рёбрам (поля, порталы, свойства их секторов),
 * спрайты по полям, старт. 1 — да; иначе 0 и первое различие в msg. */
int bn_edrobot_same_map(const bn_world *a, const bn_world *b, char *msg, size_t msglen);

#endif /* BN_EDROBOT_H */
