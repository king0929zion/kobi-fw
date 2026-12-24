"""Generate independent lossless LZ streams. One image can be decoded without a dictionary."""
import re,sys
from pathlib import Path

def encode(b):
    out=bytearray()
    i=0
    while i<len(b):
        at=len(out)
        out.append(0)
        for bit in range(8):
            if i>=len(b): break
            n=2
            best=0
            if i+2<len(b):
                j=b.rfind(b[i:i+3],max(0,i-4096),i+2)
                if j>=0:
                    best=i-j
                    n=3
                    while n<18 and i+n<len(b) and b[j+n]==b[i+n]: n+=1
            if best:
                out[at]|=1<<bit
                out.extend(((best-1)|((n-3)<<12)).to_bytes(2,'little'))
                i+=n
            else:
                out.append(b[i])
                i+=1
    return len(out).to_bytes(2,'little')+out

def pack(src,dst):
    total=[0,0,0]
    def sub(m):
        data=bytes(int(x) for x in m[2].strip(',').split(','))
        blob=encode(data)
        total[0]+=1
        total[1]+=len(data)
        total[2]+=len(blob)
        return m[1]+','.join(map(str,blob))+'};'
    result=re.sub(r'(static const uint8_t (?:ic|wx)_\w+_map\[\]=\{)([0-9,]+)\};',sub,src.read_text())
    if total[0]!=src.read_text().count('_map[]={') or total[0]<800: raise ValueError(total)
    dst.write_text(result)
    print('Lossless icons: %d images, %d -> %d bytes'%tuple(total))
if __name__=='__main__': pack(*map(Path,sys.argv[1:]))
