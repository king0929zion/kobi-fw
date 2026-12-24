from pathlib import Path
import subprocess,sys,tempfile
with tempfile.TemporaryDirectory() as temp:
    d=Path(temp)
    orig=Path('components/kobi_ui/assets/icons_gen.c').resolve()
    subprocess.run([sys.executable,'tools/pack_icons.py',orig,d/'packed.c'],check=True)
    (d/'test.c').write_text(f"""
#include <assert.h>
#include <stdio.h>
#include "icon_unpack.h"
#include "{orig}"
#define ICONS PACKED
#define WX PWX
#define icon_ent_t picon_t
#define wx_ent_t pwx_t
#define kobi_icon_a8 packed_a8
#define kobi_wx_argb packed_argb
"""+''.join('#define '+line.split()[3].split('[')[0]+' p_'+line.split()[3].split('[')[0]+'\n' for line in orig.read_text().splitlines() if line.startswith('static const uint8_t '))+"""
#include "packed.c"
int main(void){
    unsigned char buf[65536];
    #define CHECK(a,b,mult) for (unsigned i=0;i<sizeof(a)/sizeof(a[0]);i++){size_t n=a[i].s*a[i].s*mult; assert(n<=sizeof buf && icon_unpack(b[i].map,buf,n) && !memcmp(buf,a[i].map,n));}
    #undef ICONS
    #undef WX
    CHECK(ICONS,PACKED,1)
    CHECK(WX,PWX,4)
    puts("All decoded icon pixels match");
}""")
    subprocess.run(['gcc','-Icomponents/kobi_ui/include','-Icomponents/kobi_ui/src',d/'test.c','-o',d/'test'],check=True)
    subprocess.run([d/'test'],check=True)
