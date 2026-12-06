// 从原型 engine.js（逐字移植自 kobi-pin.html）计算眼睛避让偏移表 DECALAGES 和各皮肤轮廓半径，输出 C 表。
const fs=require('fs'),vm=require('vm');
const src=fs.readFileSync('/workspace/work/kobi-os/src/engine.js','utf8');
const ctx={Math,Map,Array,JSON,Number,Object,console};vm.createContext(ctx);
vm.runInContext(src+';this.SHAPES=SHAPES;this.EXPRESSIONS=EXPRESSIONS;this.decalageDesYeux=decalageDesYeux;',ctx);
const {SHAPES,EXPRESSIONS,decalageDesYeux}=ctx;
let o='/* 自动生成：tools/gen_kobi_tables.js，来源 kobi-pin.html bloub 引擎（原型 src/engine.js） */\n#include "kobi_engine.h"\n';
o+=`const char *const KOBI_SHAPE_IDS[KOBI_SHAPE_N]={${SHAPES.map(s=>JSON.stringify(s.id)).join(',')}};\n`;
o+=`const float KOBI_SHAPE_RADII[KOBI_SHAPE_N][64]={\n${SHAPES.map(s=>' {'+s.radii.map(r=>r.toFixed(5)).join(',')+'}').join(',\n')}};\n`;
o+=`const char *const KOBI_EXPR_IDS[KOBI_EXPR_N]={${EXPRESSIONS.map(e=>JSON.stringify(e.id)).join(',')}};\n`;
o+=`const kobi_expr_t KOBI_EXPRS[KOBI_EXPR_N]={\n${EXPRESSIONS.map(e=>` {{${e.gaze.yaw},${e.gaze.pitch},${e.gaze.roll}},${e.split},{{${e.eyes.map(q=>`${q.w},${q.h},${q.tilt??0},${q.open}`).join('},{')}}}}`).join(',\n')}};\n`;
// 偏移：[shape][expr+1]，下标 0 为 null 表情
o+=`const float KOBI_EYE_OFF[KOBI_SHAPE_N][KOBI_EXPR_N+1][2]={\n`;
o+=SHAPES.map(s=>{const row=[null,...EXPRESSIONS].map(e=>{const d=decalageDesYeux(s.radii,'idle',e?e.id:null);return `{${d.x},${d.y}}`});return ' {'+row.join(',')+'}'}).join(',\n')+'};\n';
fs.writeFileSync(process.argv[2],o);
console.log(SHAPES.length,EXPRESSIONS.length);
