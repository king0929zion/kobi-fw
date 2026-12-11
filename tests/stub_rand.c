/* 主机测试桩：只链接 kapi_crypto.c（不链 kapi.c）的测试（test_core / test_r3）需要的随机源 */
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
void kapi_rand(uint8_t *b, size_t n) { for (size_t i = 0; i < n; i++) b[i] = (uint8_t)rand(); }
