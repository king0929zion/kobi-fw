#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
/* Source comes from the build-time packer, not user data. */
static inline bool icon_unpack(const uint8_t *p, uint8_t *dst, size_t len)
{
    size_t left=p[0]+256u*p[1], i=0;
    p+=2;
    while (left && i<len) {
        unsigned flags=*p++; left--;
        for (unsigned mask=1; mask<256 && i<len; mask<<=1) {
            if (flags&mask) {
                if (left<2) return false;
                unsigned code=p[0]+256u*p[1], back=(code&4095)+1, n=3+(code>>12);
                p+=2; left-=2;
                if (back>i || n>len-i) return false;
                while (n--) { dst[i]=dst[i-back]; i++; }
            } else {
                if (!left) return false;
                dst[i++]=*p++; left--;
            }
        }
    }
    return i==len && !left;
}
