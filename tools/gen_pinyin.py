#!/usr/bin/env python3
# 生成拼音输入法词库（components/kobi_core/src/pinyin_data.c）
# 单字：GB2312 全部 6763 字，按 jieba 词频累计的字频排序，多音字列入每个读音；
# 词组：jieba 词典中由 GB2312 字组成的 2–4 字高频词（前 N 个），键为无声调全拼。
# 依赖：pip install pypinyin jieba（仅生成时需要；固件只用生成的 C 数组）
import os, sys, collections, jieba
from pypinyin import pinyin, lazy_pinyin, Style
ROOT=os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
NWORDS=int(os.environ.get('NWORDS','14000'))
gb=[]
for hi in range(0xB0,0xF8):
    for lo in range(0xA1,0xFF):
        try: gb.append(bytes([hi,lo]).decode('gb2312'))
        except: pass
gbset=set(gb)
dictf=os.path.join(os.path.dirname(jieba.__file__),'dict.txt')
cf=collections.Counter(); words=[]
for line in open(dictf,encoding='utf8'):
    p=line.split()
    if len(p)<2: continue
    w,f=p[0],int(p[1])
    if not all(c in gbset for c in w): continue
    for c in w: cf[c]+=f
    if 2<=len(w)<=4: words.append((f,w))
syl=collections.defaultdict(list)
for i,c in enumerate(gb):
    rs=pinyin(c,style=Style.NORMAL,heteronym=True)[0]
    seen=set()
    for r in rs:
        r=r.replace('ü','v')
        if not r.isalpha() or not r.isascii() or r in seen: continue
        seen.add(r); syl[r].append(c)
for k in syl: syl[k].sort(key=lambda c:(-cf[c],gb.index(c)))
words.sort(reverse=True)
seenw=set(); wl=[]
for f,w in words:
    if w in seenw: continue
    key=''.join(lazy_pinyin(w)).replace('ü','v')
    if not key.isascii() or not key.isalpha(): continue
    seenw.add(w); wl.append((key,w,f))
    if len(wl)>=NWORDS: break
def cstr(s): return '"'+s.replace('\\','\\\\').replace('"','\\"').replace('\t','\\t').replace('\n','\\n')+'"'
out=['/* 由 tools/gen_pinyin.py 生成，勿手改。单字 %d 个读音组，词组 %d 条 */'%(len(syl),len(wl)),'#include <stddef.h>',
     '/* 每行「拼音\\t汉字串」，按拼音排序；汉字按字频降序 */','const char PY_CHARS[] =']
for k in sorted(syl): out.append('  '+cstr(k+'\t'+''.join(syl[k])+'\n'))
out.append(';')
out.append('/* 每行「全拼\\t词」，按词频降序 */')
out.append('const char PY_WORDS[] =')
for k,w,f in wl: out.append('  '+cstr(k+'\t'+w+'\n'))
out.append(';')
out.append('const size_t PY_CHARS_LEN = sizeof(PY_CHARS) - 1, PY_WORDS_LEN = sizeof(PY_WORDS) - 1;')
open(os.path.join(ROOT,'components/kobi_core/src/pinyin_data.c'),'w',encoding='utf8').write('\n'.join(out)+'\n')
print('syllables',len(syl),'words',len(wl),'chars covered',len({c for v in syl.values() for c in v}))
