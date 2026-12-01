/* bn_app.h — диагностика приложения: тики, TPS, FPS, камера (для тестов и web-оболочки). */
#ifndef BN_APP_H
#define BN_APP_H

#include <stdint.h>

typedef struct {
    uint32_t tick;        /* выполнено шагов симуляции */
    uint32_t tps;         /* шагов за последнюю секунду (округлено) */
    uint32_t fps;         /* кадров за последнюю секунду (округлено) */
    uint32_t frames;      /* всего кадров */
    uint32_t dropped;     /* шагов, отброшенных защитой от «спирали смерти» */
    uint64_t sim_hash;    /* хэш состояния симуляции */
    int64_t  sim_q16;     /* время симуляции последнего кадра: (tick << 16) + alpha */
    uint64_t clock_ns;    /* время часов того же кадра (монотонное) */
    int32_t  view;        /* 0 — 3D, 1 — карта, 2 — тестовый кадр */
    uint32_t render_us;   /* среднее время 3D-кадра SW8 за прошлую секунду, мкс */
    int32_t  cam_x, cam_y, cam_sector;   /* свободная камера (M2) */
} bn_app_stats;

void bn_app_get_stats(bn_app_stats *out);

/* Игра двух ботов на карте traps (как test_replay): свёртка хэшей по тикам. */
uint64_t bn_app_replay_traps(uint32_t ticks);
/* Приёмка M5: бот проходит «вертикальный срез» (как test_slice). *done — дошёл до выхода
 * живым, *ticks — сколько тиков. Возвращает свёртку хэшей по тикам. */
uint64_t bn_app_slice_walkthrough(uint32_t max_ticks, int32_t *done, uint32_t *ticks);
/* M8: экскурсия бота по карте порталов; свёртка = BN_TOUR_PORTALS_FNV (tests/unit/test_portal.c). */
uint64_t bn_app_portals_tour(uint32_t max_ticks, int32_t *done, uint32_t *ticks);
/* M9.2: GPU «Millennium» против SW8 на тестовых картах (PSNR). 0 — все виды не хуже порога.
 * fw×fh — размер кадра сверки (0 — кадр приложения). */
int      bn_app_gpu_check(int32_t fw, int32_t fh, int32_t *min_psnr_x100, int32_t *nviews);
/* M6: горячая перезагрузка сценариев и тайлов (как F5; только в режиме разработки). */
void     bn_app_reload(void);
/* M7, редактор: −1 — не редактор; 0 — макрос ещё играет; 1 — готово. *hash — хэш
 * редактируемой карты, *bad — строк макроса с ошибками + проблем проверки карты. */
int32_t  bn_app_edit_state(uint64_t *hash, int32_t *bad, uint32_t *refusals);
/* Бот проходит редактируемую карту (её копию) маршрутом «вертикального среза». */
uint64_t bn_app_edit_walkthrough(uint32_t max_ticks, int32_t *done, uint32_t *ticks);

#endif /* BN_APP_H */
