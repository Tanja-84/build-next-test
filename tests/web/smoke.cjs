#!/usr/bin/env node
/*
 * smoke.cjs — приёмочный тест web-сборки (M0–M8) в настоящем браузере.
 *
 *   node tests/web/smoke.cjs <build-dir> [seconds=5] [screenshot.png]
 *
 * Поднимает статический HTTP-сервер для <build-dir>, открывает build_next.html в
 * Chromium (Playwright) и проверяет:
 *   - (M2–M4) в 3D-виде клавиша W двигает игрока вперёд; печатается время 3D-кадра
 *     SW8 (кадр 426×240 по умолчанию, ADR-0012; bn_debug_render_us);
 *   - (M4) 10 минут игры двух ботов на карте traps дают ту же свёртку хэшей по тикам,
 *     что native (REPLAY_TRAPS_FNV = BN_REPLAY_TRAPS_FNV в tests/unit/test_replay.c);
 *   - (M5) бот проходит «вертикальный срез» до выхода живым, свёртка хэшей — та же, что
 *     native (SLICE_FNV = BN_SLICE_FNV в tests/unit/test_slice.c);
 *   - (M6) мод ?mod=strider: оболочка скачивает файлы мода, движок (тот же, без пересборки)
 *     загружает сценарий и тайлы, на карте мода — 3 шагохода; горячая перезагрузка (F5,
 *     ?dev=1) перечитывает сценарии, игра продолжается;
 *   - (M7) редактор ?edit=new&macro=slice.journal: «вертикальный срез» собирается в пустой
 *     карте журналом действий интерфейса (edmacro) — та же карта, что native
 *     (EDMACRO_WORLD_FNV = BN_EDMACRO_WORLD_FNV в tests/unit/test_edui.c), без отказов и
 *     ошибок проверки; бот её проходит; Ctrl+S сохраняет в IndexedDB, ?edit=1 загружает её
 *     обратно; Ctrl+E скачивает BNMAP; F9 — игра на этой карте;
 *   - (M8) экскурсия бота по карте порталов (здание с TROR, неевклидовы коридоры, вода) —
 *     та же свёртка, что native (TOUR_PORTALS_FNV = BN_TOUR_PORTALS_FNV в
 *     tests/unit/test_portal.c); в окне ?map=portals&walk=1&takeover=1 бот через будку попадает
 *     в зал L, нажатие W передаёт управление игроку (бот больше не ведёт);
 *   - (M9) GPU-бэкенд «Millennium» (WebGL2) против SW8 на тестовых картах: PSNR не ниже
 *     GPU_PSNR_MIN = BN_GPU_PSNR_MIN в src/platform/main_loop.c; с M9.4 — и виды с зеркалами,
 *     порталами, «спиралью» (перекрывающиеся секторы), и маршрут бота через порталы (решает движок);
 *   - страница без ошибок JS и WebGL;
 *   - темп симуляции ровно 60 тиков/с: по логам движка (каждое секундное окно) и по
 *     приросту времени симуляции с дробной частью тика за время часов того же кадра.
 *     Счётчик тиков меняется только раз в кадр, поэтому при низком FPS (на CI-раннере с
 *     SwiftShader 20–30 fps) замер «тики / performance.now()» квантуется на ±1 кадр.
 *     Это ошибка замера, а не движка, поэтому основной критерий без квантования;
 *   - защита от «спирали смерти» не сработала (dropped == 0).
 * Нужен пакет playwright с установленным Chromium (npx playwright install chromium).
 */
'use strict';
const http = require('http');
const fs = require('fs');
const path = require('path');
const { chromium } = require('playwright');

const dir = path.resolve(process.argv[2] || 'build/web-release');
const seconds = Number(process.argv[3] || 5);
const shot = process.argv[4];
const TYPES = { '.html': 'text/html', '.js': 'text/javascript', '.wasm': 'application/wasm', '.map': 'application/json' };

function serve() {
  return new Promise(resolve => {
    const srv = http.createServer((req, res) => {
      const rel = decodeURIComponent(new URL(req.url, 'http://x').pathname).replace(/^\/+/, '');
      const file = path.join(dir, rel || 'build_next.html');
      if (!file.startsWith(dir) || !fs.existsSync(file)) { res.writeHead(404); res.end(); return; }
      res.writeHead(200, {
        'Content-Type': TYPES[path.extname(file)] || 'application/octet-stream',
        // Заголовки для будущих сборок с потоками (spec v2 §5.4); M0 работает и без них
        'Cross-Origin-Opener-Policy': 'same-origin',
        'Cross-Origin-Embedder-Policy': 'require-corp'
      });
      fs.createReadStream(file).pipe(res);
    });
    srv.listen(0, '127.0.0.1', () => resolve(srv));
  });
}

/* Эталон replay M4 — тот же, что BN_REPLAY_TRAPS_FNV в tests/unit/test_replay.c. */
const REPLAY_TRAPS_FNV = '0x553d8a1b24a4db70';
/* Эталон приёмки M5 — тот же, что BN_SLICE_FNV в tests/unit/test_slice.c. */
const SLICE_FNV = '0x7c515728a8aac23a';
/* Эталон приёмки M7 — тот же, что BN_EDMACRO_WORLD_FNV в tests/unit/test_edui.c. */
const EDMACRO_WORLD_FNV = '0x256c9077bcb75b71';
/* Эталон приёмки M8 — тот же, что BN_TOUR_PORTALS_FNV в tests/unit/test_portal.c. */
const TOUR_PORTALS_FNV = '0x5800bd2712cbea15';
/* M9.2: GPU «Millennium» против SW8 — порог проверяет сам движок (BN_GPU_PSNR_MIN, BN_GPU_SAME_MIN в
   main_loop.c); здесь — тот же порог PSNR для сообщения. */
const GPU_PSNR_MIN = 35;

(async () => {
  const srv = await serve();
  /* проверки движения и темпа — на testbed (взгляд на восток), игра по умолчанию — slice */
  const url = `http://127.0.0.1:${srv.address().port}/build_next.html?map=testbed`;
  const browser = await chromium.launch({ args: ['--use-gl=angle', '--use-angle=swiftshader', '--enable-unsafe-swiftshader'] });
  const page = await browser.newPage({ viewport: { width: 1024, height: 860 } });
  const errors = [], logs = [];
  page.on('pageerror', e => errors.push('pageerror: ' + e.message));
  page.on('console', m => { const t = m.text(); logs.push(t); if (m.type() === 'error') errors.push('console: ' + t); });

  await page.goto(url);
  await page.waitForFunction(() => typeof Module !== 'undefined' && Module._bn_debug_tick && Module._bn_debug_tick() > 0, null, { timeout: 30000 });
  const t0 = await page.evaluate(() => ({ tick: Module._bn_debug_tick(), now: performance.now(),
                                           sim: Module._bn_debug_sim_ticks(), clk: Module._bn_debug_clock_seconds() }));
  await page.waitForTimeout(seconds * 1000);
  const t1 = await page.evaluate(() => ({ tick: Module._bn_debug_tick(), now: performance.now(),
                                           sim: Module._bn_debug_sim_ticks(), clk: Module._bn_debug_clock_seconds(),
                                           tps: Module._bn_debug_tps(), fps: Module._bn_debug_fps(),
                                           dropped: Module._bn_debug_dropped() }));
  /* Ввод (M2): W полсекунды — свободная камера должна сдвинуться вперёд в 3D-виде. */
  const view = await page.evaluate(() => Module._bn_debug_view());
  const c0 = await page.evaluate(() => [Module._bn_debug_cam(0), Module._bn_debug_cam(1), Module._bn_debug_cam(2)]);
  await page.focus('#canvas');
  await page.keyboard.down('KeyW');
  await page.waitForTimeout(500);
  await page.keyboard.up('KeyW');
  await page.waitForTimeout(100);
  const c1 = await page.evaluate(() => [Module._bn_debug_cam(0), Module._bn_debug_cam(1), Module._bn_debug_cam(2)]);
  const renderUs = await page.evaluate(() => Module._bn_debug_render_us());
  /* Приёмка M4 в браузере: 10 минут игры двух ботов на карте traps (36 000 тиков) — та же
   * свёртка хэшей по тикам, что в native и под node (tests/unit/test_replay.c). Replay занимает
   * главный поток (в CI — до ~0,3 с), поэтому посекундные отчёты темпа берём только до него. */
  const logsBeforeReplay = logs.length;
  const replay = await page.evaluate(() => {
    const t0 = performance.now();
    Module._bn_debug_replay_run(36000);
    const hi = Module._bn_debug_replay_hi() >>> 0, lo = Module._bn_debug_replay_lo() >>> 0;
    return { hex: '0x' + hi.toString(16).padStart(8, '0') + lo.toString(16).padStart(8, '0'), ms: performance.now() - t0 };
  });
  /* Приёмка M5: бот проходит «вертикальный срез» (до 6 минут игры) */
  const slice = await page.evaluate(() => {
    const t0 = performance.now();
    Module._bn_debug_slice_run(21600);
    const hi = Module._bn_debug_slice_hi() >>> 0, lo = Module._bn_debug_slice_lo() >>> 0;
    return { hex: '0x' + hi.toString(16).padStart(8, '0') + lo.toString(16).padStart(8, '0'), ms: performance.now() - t0,
             done: Module._bn_debug_slice_done(), ticks: Module._bn_debug_slice_ticks() };
  });
  /* Приёмка M8: экскурсия бота по карте порталов — тот же хэш, что на native */
  const tour = await page.evaluate(() => {
    const t0 = performance.now();
    Module._bn_debug_portals_run(21600);
    const hi = Module._bn_debug_portals_hi() >>> 0, lo = Module._bn_debug_portals_lo() >>> 0;
    return { hex: '0x' + hi.toString(16).padStart(8, '0') + lo.toString(16).padStart(8, '0'), ms: performance.now() - t0,
             done: Module._bn_debug_portals_done(), ticks: Module._bn_debug_portals_ticks() };
  });
  /* Приёмка M9.2: GPU «Millennium» (WebGL2) против SW8 на тестовых картах по PSNR */
  const gpu = await page.evaluate(() => {
    const t0 = performance.now();
    const rc = Module._bn_debug_gpu_check();
    return { rc, psnr: Module._bn_debug_gpu_min_psnr() / 100, views: Module._bn_debug_gpu_views(), ms: performance.now() - t0 };
  });
  if (shot) await page.screenshot({ path: shot });
  /* M8 в окне: ?map=portals&walk=1&takeover=1 — бот входит в будку и оказывается в зале L
     (сектор 22/23); нажатие W — управление игроку: бот больше не ведёт, без клавиш игрок стоит */
  const ptPage = await browser.newPage({ viewport: { width: 1024, height: 860 } });
  const ptLogs = [];
  ptPage.on('pageerror', e => errors.push('portals pageerror: ' + e.message));
  ptPage.on('console', m => { ptLogs.push(m.text()); if (m.type() === 'error') errors.push('portals console: ' + m.text()); });
  await ptPage.goto(`http://127.0.0.1:${srv.address().port}/build_next.html?map=portals&walk=1&takeover=1`);
  await ptPage.waitForFunction(() => typeof Module !== 'undefined' && Module._bn_debug_tick && Module._bn_debug_tick() > 240, null, { timeout: 30000 });
  const ptSector = await ptPage.evaluate(() => Module._bn_debug_cam(2));
  const posOf = () => ptPage.evaluate(() => [Module._bn_debug_cam(0), Module._bn_debug_cam(1), Module._bn_debug_tick()]);
  await ptPage.keyboard.down('w');
  await ptPage.waitForTimeout(400);
  await ptPage.keyboard.up('w');
  await ptPage.waitForTimeout(300);
  const take0 = await posOf();
  await ptPage.waitForTimeout(1000);
  const take1 = await posOf();
  const took = ptLogs.find(l => l.startsWith('[bn] takeover:')) || null;
  await ptPage.close();
  /* Приёмка M6: мод — новый враг без пересборки движка */
  const modPage = await browser.newPage({ viewport: { width: 1024, height: 860 } });
  const modLogs = [];
  modPage.on('pageerror', e => errors.push('mod pageerror: ' + e.message));
  modPage.on('console', m => { const t = m.text(); modLogs.push(t); if (m.type() === 'error') errors.push('mod console: ' + t); });
  await modPage.goto(`http://127.0.0.1:${srv.address().port}/build_next.html?mod=strider&dev=1`);
  await modPage.waitForFunction(() => typeof Module !== 'undefined' && Module._bn_debug_tick && Module._bn_debug_tick() > 30, null, { timeout: 30000 });
  /* горячая перезагрузка (F5 в режиме разработки): сценарии мода заново из виртуальной ФС */
  await modPage.evaluate(() => Module._bn_debug_reload());
  await modPage.waitForTimeout(300);
  /* Приёмка M7: «срез» собирается в редакторе в браузере по журналу действий */
  const edLogs = [];
  const edCtx = await browser.newContext({ viewport: { width: 1024, height: 860 }, acceptDownloads: true });
  const edPage = await edCtx.newPage();
  edPage.on('pageerror', e => errors.push('editor pageerror: ' + e.message));
  edPage.on('console', m => { const t = m.text(); edLogs.push(t); if (m.type() === 'error') errors.push('editor console: ' + t); });
  const edBase = `http://127.0.0.1:${srv.address().port}/build_next.html`;
  await edPage.goto(edBase + '?edit=new&macro=slice.journal');
  await edPage.waitForFunction(() => typeof Module !== 'undefined' && Module._bn_debug_edit_state && Module._bn_debug_edit_state() === 1, null, { timeout: 60000 });
  const editState = () => edPage.evaluate(() => {
    Module._bn_debug_edit_state();
    const hi = Module._bn_debug_edit_hash_hi() >>> 0, lo = Module._bn_debug_edit_hash_lo() >>> 0;
    return { hex: '0x' + hi.toString(16).padStart(8, '0') + lo.toString(16).padStart(8, '0'),
             bad: Module._bn_debug_edit_bad(), refusals: Module._bn_debug_edit_refusals() };
  });
  const ed = await editState();
  ed.walk = await edPage.evaluate(() => ({ done: Module._bn_debug_edit_walk(21600), ticks: Module._bn_debug_edit_walk_ticks() }));
  await edPage.focus('#canvas');
  const saved = edPage.evaluate(() => new Promise(r => { Module.onEditorSaved = r; }));
  await edPage.keyboard.press('Control+s');
  ed.saved = await Promise.race([saved, new Promise(r => setTimeout(() => r('timeout'), 10000))]);
  const download = edPage.waitForEvent('download', { timeout: 10000 }).catch(() => null);
  await edPage.keyboard.press('Control+e');
  const dl = await download;
  ed.download = dl ? dl.suggestedFilename() : null;
  await edPage.goto(edBase + '?edit=1');
  await edPage.waitForFunction(() => typeof Module !== 'undefined' && Module._bn_debug_edit_state && Module._bn_debug_edit_state() === 1, null, { timeout: 60000 });
  ed.reloaded = (await editState()).hex;
  await edPage.focus('#canvas');
  await edPage.keyboard.press('F9');
  await edPage.waitForTimeout(1000);
  ed.playTicks = await edPage.evaluate(() => Module._bn_debug_tick());
  await browser.close();
  srv.close();

  const elapsed = (t1.now - t0.now) / 1000;
  const measured = (t1.tick - t0.tick) / elapsed;              /* справочно: квантуется кадрами */
  const precise = (t1.sim - t0.sim) / (t1.clk - t0.clk);      /* без квантования */
  const engineTps = logs.slice(0, logsBeforeReplay).filter(l => /^\[bn\] t=\d+s/.test(l)).map(l => Number(/tps=(\d+)/.exec(l)[1]));
  console.log(logs.filter(l => l.startsWith('[bn]')).join('\n'));
  console.log(`measured: ${(t1.tick - t0.tick)} ticks in ${elapsed.toFixed(3)} s = ${measured.toFixed(2)} tps (frame-quantized); ` +
              `precise ${precise.toFixed(3)} tps; engine tps=${t1.tps} fps=${t1.fps} dropped=${t1.dropped}`);

  console.log(`view=${view} camera ${c0} -> ${c1}; 3D render ${(renderUs / 1000).toFixed(2)} ms/frame (SW8 426x240)`);
  console.log(`replay traps 36000 ticks x 2 bots: ${replay.hex} in ${replay.ms.toFixed(0)} ms (expected ${REPLAY_TRAPS_FNV})`);
  console.log(`slice walkthrough: done ${slice.done} in ${slice.ticks} ticks, ${slice.hex} in ${slice.ms.toFixed(0)} ms (expected ${SLICE_FNV})`);
  console.log(`portals tour: done ${tour.done} in ${tour.ticks} ticks, ${tour.hex} in ${tour.ms.toFixed(0)} ms (expected ${TOUR_PORTALS_FNV}); ` +
              `in the window after the booth: sector ${ptSector}`);
  console.log(`takeover: ${took}; then without keys ${take0} -> ${take1}`);
  console.log(`gpu check (WebGL2): ${gpu.views} views, PSNR min ${gpu.psnr.toFixed(1)} dB (threshold ${GPU_PSNR_MIN}) in ${gpu.ms.toFixed(0)} ms`);
  console.log(modLogs.filter(l => /^\[(bn|shell)\] (mod|enemies|F5)/.test(l)).join('\n'));
  console.log(edLogs.filter(l => /^\[(bn|shell)\] editor/.test(l)).join('\n'));
  console.log(`editor: slice from the journal ${ed.hex} (expected ${EDMACRO_WORLD_FNV}), bad ${ed.bad}, refusals ${ed.refusals}; ` +
              `walkthrough done ${ed.walk.done} in ${ed.walk.ticks} ticks; IndexedDB save ${ed.saved}, reload ${ed.reloaded}; ` +
              `export ${ed.download}; F9 play ticks ${ed.playTicks}`);
  const fail = [];
  if (!modLogs.some(l => l.includes('[bn] enemies: 15 total, trooper 7, drone 5, strider 3'))) fail.push('mod strider was not loaded in the browser');
  if (!modLogs.some(l => l.includes('[bn] F5: scripts reloaded (game continues)'))) fail.push('hot reload of mod scripts failed in the browser');
  if (slice.done !== 1) fail.push('slice walkthrough did not reach the exit');
  if (ed.hex !== EDMACRO_WORLD_FNV) fail.push(`editor: map from the journal ${ed.hex} != ${EDMACRO_WORLD_FNV} (native)`);
  if (ed.bad !== 0 || ed.refusals !== 0) fail.push(`editor: ${ed.bad} bad line(s) or check problem(s), ${ed.refusals} refusal(s)`);
  if (ed.walk.done !== 1) fail.push('editor: the bot did not pass the map built in the editor');
  if (ed.saved !== true) fail.push(`editor: IndexedDB save failed (${ed.saved})`);
  if (ed.reloaded !== ed.hex) fail.push(`editor: map reloaded from IndexedDB differs: ${ed.reloaded}`);
  if (!ed.download || !/\.bnmap$/.test(ed.download)) fail.push('editor: export did not download a .bnmap');
  if (!(ed.playTicks > 0)) fail.push('editor: F9 did not start the game');
  if (tour.done !== 1) fail.push('portals tour: the bot did not finish the route');
  if (tour.hex !== TOUR_PORTALS_FNV) fail.push(`portals tour hash ${tour.hex} != ${TOUR_PORTALS_FNV} (native)`);
  if (ptSector !== 22 && ptSector !== 23) fail.push(`portals window: the bot is not in the hall behind the booth (sector ${ptSector})`);
  if (!took || !took.includes('key')) fail.push('takeover: a key press did not give control to the player');
  if (gpu.rc !== 0 || gpu.views < 30 || gpu.psnr < GPU_PSNR_MIN) fail.push(`gpu check: rc ${gpu.rc}, ${gpu.views} views, min PSNR ${gpu.psnr} dB`);
  if (take0[0] !== take1[0] || take0[1] !== take1[1] || !(take1[2] > take0[2] + 30))
    fail.push(`takeover: the player moved without keys (${take0} -> ${take1}) or the game stopped`);
  if (slice.hex !== SLICE_FNV) fail.push(`slice hash ${slice.hex} != ${SLICE_FNV} (native)`);
  if (replay.hex !== REPLAY_TRAPS_FNV) fail.push(`replay hash ${replay.hex} != ${REPLAY_TRAPS_FNV} (native)`);
  if (view === 0 && !(c1[0] > c0[0] + 100)) fail.push(`camera did not move forward on W: ${c0} -> ${c1}`);
  if (view === 0 && renderUs === 0) fail.push('3D render time not reported');
  if (errors.length) fail.push('errors:\n  ' + errors.join('\n  '));
  if (Math.abs(precise - 60) > 0.05) fail.push(`precise tps ${precise.toFixed(3)} != 60`);
  /* грубая независимая проверка по performance.now(): допуск — два кадра тиков на интервал */
  const quant = 2 * 60 / Math.max(t1.fps, 1) / elapsed;
  if (Math.abs(measured - 60) > 0.5 + quant) fail.push(`measured tps ${measured.toFixed(2)} != 60 (±${(0.5 + quant).toFixed(2)})`);
  if (engineTps.length < seconds - 1 || engineTps.some(v => v !== 60)) fail.push(`engine per-second tps not all 60: [${engineTps}]`);
  if (t1.dropped !== 0) fail.push(`dropped ticks: ${t1.dropped}`);
  if (fail.length) { console.error('SMOKE FAIL\n' + fail.join('\n')); process.exit(1); }
  console.log('SMOKE PASS');
})().catch(e => { console.error(e); process.exit(1); });
