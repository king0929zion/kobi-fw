// 模拟器天气注入：直接执行原型 pages-apps.js 里的 weatherFor（原型「模拟数据」生成器），冻结在原型参考截图的时刻 2026-12-06 14:36，
// 转成 open-meteo 返回格式（固件解析同一条路径），并加 "kobi_simulated": true，让固件在页面上标注「模拟数据」。
// 用法：node sim/gen_wx_fixture.js [城市] > sim/fixtures/wx_proto_shanghai.json
const TAU = Math.PI * 2;
function createRng(seed){let a=seed>>>0;return()=>{a=(a+0x6d2b79f5)>>>0;let t=Math.imul(a^(a>>>15),1|a);t=(t+Math.imul(t^(t>>>7),61|t))^t;return((t^(t>>>14))>>>0)/4294967296}}
const RealDate = Date;
Date = class extends RealDate { constructor(...a) { if (a.length) super(...a); else super(2026, 11, 6, 14, 36, 0); } };
const src = require('fs').readFileSync('/workspace/work/kobi-os/src/pages-apps.js', 'utf8');
eval(src.match(/function weatherFor[\s\S]*?hourly,days}}/)[0]);
const W = weatherFor(process.argv[2] || '上海');
const CODE = { sun: 0, part: 2, cloud: 3, rain: 61, night: 0 };
const pad = n => String(n).padStart(2, '0');
const time = [], temp = [], code = [], isday = [];
W.hourly.forEach((h, i) => { const day = 6 + (i > 0 && h.h < W.hourly[0].h ? 1 : 0); time.push(`2026-12-${pad(day)}T${pad(h.h)}:00`); temp.push(h.t); code.push(CODE[h.kind]); isday.push(h.kind === 'night' ? 0 : 1); });
const out = {
  kobi_simulated: true,
  current: { time: '2026-12-06T14:30', temperature_2m: W.now.t, weather_code: CODE[W.now.kind], is_day: W.now.kind === 'night' ? 0 : 1 },
  hourly: { time, temperature_2m: temp, weather_code: code, is_day: isday },
  daily: { time: ['2026-12-06', '2026-12-07', '2026-12-08'], weather_code: W.days.map(d => CODE[d.kind]), temperature_2m_max: W.days.map(d => d.hi), temperature_2m_min: W.days.map(d => d.lo) },
};
console.log(JSON.stringify(out));
