#!/usr/bin/env node
/* r4.2 交互还原：在 node 里跑原型的真实代码（逐字取自 原型/kobi-os/src：core.js 弹簧 + Ticker、nav.js Desk、services.js NC.anim/dragOpen），
 * 给定触摸样本序列，输出原型的进度轨迹（每 16 ms 一帧）。DOM 只打桩，不影响进度数值。
 * 用法：node proto_trace.js <原型 src 目录> <场景 JSON>    场景：{kind:'desk'|'nc_open'|'nc_close', target, samples:[[t,x,y]...], release:t, frames:N}
 * 速度估计与原型一致：桌面 Kobi 拖动走 ui.js onDrag（EMA .7/.3、松手前 90 ms 无移动归零），顶边下拉走 main.js（EMA .7/.3、不归零），NC 上滑走 onDrag。 */
const fs = require('fs'), path = require('path');
const [, , SRC, SCEN] = process.argv;
const rd = f => fs.readFileSync(path.join(SRC, f), 'utf8');
const cut = (s, a, b) => { const i = s.indexOf(a), j = s.indexOf(b, i + 1); if (i < 0 || j < 0) throw new Error('原型源码结构变了：' + a); return s.slice(i, j); };
const core = rd('core.js'), nav = rd('nav.js'), svc = rd('services.js');
const springSrc = cut(core, '/* ---------- 弹簧物理', '/* 由弹簧方程生成');
const deskSrc = cut(nav, 'const DESK_VARIANTS', '/* animate(1) 在 dragBack');
const ncSrc = cut(svc, 'const NC={', ' open(){');
const sc = JSON.parse(fs.readFileSync(SCEN, 'utf8'));
// ---- 桩 ----
const styl = () => ({ style: {}, querySelector: () => null, classList: { add() {}, toggle() {} } });
const location = { search: '' };
const URLSearchParams_ = URLSearchParams;
let KOBI = { x: 0, y: 0, s: 1, on: true, ox: { t: 0 }, oy: { t: 0 }, stretchX: 1, stretchY: 1, extraRot: 0, sx: 1, kick() {}, el: { style: {} } };
const DeskKobi = { interrupt() {}, enabled: false };
const Nav = { stack: [{ id: 'desktop', el: styl() }], top() { return this.stack[this.stack.length - 1] }, mount(e) { e.el = styl(); return e.el }, unmount(e) { if (e) e.el = null } };
const Trans = { clean() {} }; const Stage = { mark() {} }; const syncSystem = () => {}; const Banner = { hide() {} }; const Notif = { list: [] };
let now = 0; let ticker;
const body = springSrc.replace(/requestAnimationFrame\(loop\)/g, '0') + '\n' + deskSrc + '\n' + ncSrc + 'open(){} };\n' +
  'return {Spring,Ticker,Desk,NC,SPR};';
const M = new Function('KOBI', 'DeskKobi', 'Nav', 'Trans', 'Stage', 'syncSystem', 'Banner', 'Notif', 'location', 'URLSearchParams', 'requestAnimationFrame', body)
  (KOBI, DeskKobi, Nav, Trans, Stage, syncSystem, Banner, Notif, location, URLSearchParams_, () => 0);
const { Ticker, Desk, NC } = M; NC.refresh = () => {};   // 只刷新卡片 DOM，与进度无关
const tick = dt => { for (const s of [...Ticker.springs]) s.step(dt); };
// ---- 驱动 ----
const out = [];
const S = sc.samples; const x0 = S[0][1], y0 = S[0][2];
let v = { x: 0, y: 0 }, last = { x: x0, y: y0, t: S[0][0] };
const stale = sc.kind !== 'nc_open';
const pOf = () => sc.kind === 'desk' ? (Desk.t ? Desk.p : -1) : NC.p;
if (sc.kind === 'nc_close') { NC.el = styl(); NC.p = 1; NC.isOpen = true; }
if (sc.kind === 'nc_open') { NC.el = styl(); }
let started = false;
let t = S[0][0]; const FR = 16;
const evAt = new Map(S.slice(1).map(s => [s[0], s]));
for (let k = 1; k < S.length; k++) {
  const [ts, x, y] = S[k]; const dt = Math.max(1, ts - last.t);
  v = { x: .7 * v.x + .3 * (x - last.x) / dt, y: .7 * v.y + .3 * (y - last.y) / dt }; last = { x, y, t: ts };
  const dx = x - x0, dy = y - y0;
  if (sc.kind === 'desk') Desk.drag(dx, dy);
  else if (sc.kind === 'nc_open') { if (!started) { if (dy > 8 && dy > Math.abs(dx)) { started = true; NC.dragOpen('start') } } if (started) NC.dragOpen('move', dy); }
  else { if (!started) { if (Math.hypot(dx, dy) >= 7) { started = true; NC.base = NC.p; } } if (started) { NC.p = Math.max(0, Math.min(1, 1 + dy / 240)); } }
  out.push({ t: ts, p: pOf(), phase: 'drag' });
}
if (stale && sc.release - last.t > 90) v = { x: 0, y: 0 };
if (sc.kind === 'desk') Desk.release(v.x, v.y);
else if (sc.kind === 'nc_open') NC.dragOpen('end', 0, v.y);
else { const close = NC.p < .75 || v.y < -.35; NC.anim(close ? 0 : 1, v.y * 1000 / 240); }
out.push({ t: sc.release, p: pOf(), phase: 'release', v });
for (let f = 1; f <= sc.frames; f++) { tick(FR / 1000); out.push({ t: sc.release + f * FR, p: pOf(), phase: 'anim' }); }
process.stdout.write(JSON.stringify(out));
