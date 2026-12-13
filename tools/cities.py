"""python tools/cities.py CN.txt >components/kobi_core/src/city_cn.inc
GeoNames CN.zip, opencc-python-reimplemented, pypinyin. No build-time download.
"""
import re,sys,json
from opencc import OpenCC
from pypinyin import lazy_pinyin
cc=OpenCC('t2s')
prov=['','安徽','浙江','江西','江苏','吉林','青海','福建','黑龙江','河南','河北','湖南','湖北','新疆','西藏','甘肃','广西','','贵州','辽宁','内蒙古','宁夏','北京','上海','山西','山东','陕西','','天津','云南','广东','海南','四川','重庆']
cities={}
seats={}
rows=[]
for line in open(sys.argv[1], encoding='utf8'):
    x=line.rstrip('\n').split('\t')
    f=x[7]
    if f not in ('ADM2','ADM3','PPLA','PPLA2','PPLC','PPLA3') or not x[10].isdigit():continue
    p=prov[int(x[10])]
    xy=tuple(round(float(t)*100) for t in x[4:6])
    if f.startswith('P'):
        if x[11] and (f!='PPLA3' or x[12]):seats[(p,x[11],x[12] if f=='PPLA3' else '')]=xy
        continue
    names=[cc.convert(n) for n in x[3].split(',') if re.fullmatch('[一-龥]{2,15}',n)]
    ns=[n for n in names if n.endswith(('区','县','市','州','旗','盟'))]
    if not names:continue
    n=(ns or names)[-1]
    n={'望城县':'望城区','宁乡县':'宁乡市','株洲县':'渌口区','襄樊市':'襄阳市','思茅市':'普洱市','撤销':'','莱芜市':'莱芜区'}.get(n,n)
    if not n or n=='市辖区':continue
    if f=='ADM2':cities[p,x[11]]=n
    rows.append((f,p,x[11],x[12],n,xy))
result=[]
def add(n,admin,xy):
    py=''.join(lazy_pinyin(n[:-1] if len(n)>2 and n[-1] in '区县市旗盟' else n)).replace('ü','v')
    py={'重庆市':'chongqing','长沙市':'changsha','长春市':'changchun','朝阳县':'chaoyang','朝阳区':'chaoyang','朝阳市':'chaoyang','厦门市':'xiamen','六安市':'luan','长治市':'changzhi','乐山市':'leshan','蚌埠市':'bengbu'}.get(n,py)
    result.append((n,py,admin,*xy))
for p,lat,lon in [('北京',3990,11641),('上海',3123,12147),('重庆',2956,10655),('天津',3912,11720),('香港',2232,11417),('澳门',2220,11355),('台北',2504,12156)]:
    add(p+('市' if p not in ['香港','澳门'] else ''),p,(lat,lon))
for f,p,c,d,n,xy in sorted(rows):
    city=cities.get((p,c),'') if f=='ADM3' else ''
    if city==p+'市':city=''
    if n==p+'市' and p in ['北京','天津','上海','重庆']:continue
    coord=seats.get((p,c,d if f=='ADM3' else ''),xy)
    if max(abs(a-b) for a,b in zip(xy,coord))>150:coord=xy
    add(n,p+(' '+city if city else ''),coord)
print('/* GeoNames https://download.geonames.org/export/dump/CN.zip CC BY 4.0 https://creativecommons.org/licenses/by/4.0/ — simplified, rounded and indexed by tools/cities.py */')
for item in dict.fromkeys(result):
    print('{'+json.dumps(item,ensure_ascii=False,separators=(',',':'))[1:-1]+'},')
