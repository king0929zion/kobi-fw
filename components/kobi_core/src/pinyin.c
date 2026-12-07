/* 拼音输入法：移植原型 ui.js 的 pySplit / pySentence / pyCands，词库换成 GB2312 全字 + 1.4 万常用词（pinyin_data.c） */
#include "kobi_core.h"
#include <string.h>
#include <stdio.h>

extern const char PY_CHARS[], PY_WORDS[];
extern const size_t PY_CHARS_LEN, PY_WORDS_LEN;

/* 在 PY_CHARS（按拼音排序）里找音节，返回汉字串起点和字节长度 */
static const char *syl_chars(const char *s, int len, int *out_len)
{
    const char *p = PY_CHARS, *end = PY_CHARS + PY_CHARS_LEN;
    while (p < end) {
        const char *tab = memchr(p, '\t', (size_t)(end - p));
        if (!tab) break;
        const char *nl = memchr(tab, '\n', (size_t)(end - tab));
        if (!nl) nl = end;
        int kl = (int)(tab - p);
        if (kl == len && !memcmp(p, s, (size_t)len)) { *out_len = (int)(nl - tab - 1); return tab + 1; }
        p = nl + 1;
    }
    return NULL;
}
bool py_is_syllable(const char *s, int len) { int l; return len > 0 && len <= 6 && syl_chars(s, len, &l) != NULL; }

/* 精确词查找：返回按词频第一个匹配；nth 跳过前几个 */
static const char *word_exact(const char *key, int klen, int nth, int *wl)
{
    const char *p = PY_WORDS, *end = PY_WORDS + PY_WORDS_LEN;
    while (p < end) {
        const char *tab = memchr(p, '\t', (size_t)(end - p));
        if (!tab) break;
        const char *nl = memchr(tab, '\n', (size_t)(end - tab));
        if (!nl) nl = end;
        if ((int)(tab - p) == klen && !memcmp(p, key, (size_t)klen)) {
            if (nth-- == 0) { *wl = (int)(nl - tab - 1); return tab + 1; }
        }
        p = nl + 1;
    }
    return NULL;
}

#define MAXSYL 16
static int split(const char *s, int *pos, int *len)
{
    int n = 0, i = 0, L = (int)strlen(s);
    while (i < L && n < MAXSYL) {
        int m = 0;
        for (int l = L - i < 6 ? L - i : 6; l > 0; l--) if (py_is_syllable(s + i, l)) { m = l; break; }
        if (!m) { pos[n] = i; len[n] = L - i; n++; break; }
        pos[n] = i; len[n] = m; n++; i += m;
    }
    return n;
}

void py_split_display(const char *buf, char *out, size_t cap)
{
    int pos[MAXSYL], len[MAXSYL], n = split(buf, pos, len);
    size_t o = 0;
    for (int i = 0; i < n && o + 2 < cap; i++) {
        if (i && o + 1 < cap) out[o++] = '\'';
        for (int k = 0; k < len[i] && o + 1 < cap; k++) out[o++] = buf[pos[i] + k];
    }
    out[o] = 0;
}

static int add(py_cand_t *out, int n, int max, const char *t, int tl, int consume)
{
    if (n >= max || tl <= 0 || tl >= (int)sizeof out[0].text) return n;
    for (int i = 0; i < n; i++) if ((int)strlen(out[i].text) == tl && !memcmp(out[i].text, t, (size_t)tl)) return n;
    memcpy(out[n].text, t, (size_t)tl); out[n].text[tl] = 0; out[n].consume = consume;
    return n + 1;
}
static int utf8_len1(const char *p) { unsigned char c = (unsigned char)*p; return c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : 4; }

/* 动态规划组句：词组得分 l*l*2，单字 1（与原型一致） */
static bool sentence(const char *buf, const int *pos, const int *len, int n, char *out, size_t cap)
{
    struct { int score; int prev; const char *w; int wl; bool ok; } dp[MAXSYL + 1];
    memset(dp, 0, sizeof dp);
    dp[0].ok = true;
    for (int i = 0; i < n; i++) {
        if (!dp[i].ok) continue;
        for (int l = (n - i < 5 ? n - i : 5); l >= 1; l--) {
            char key[64]; int kl = 0;
            for (int k = i; k < i + l; k++) { if (kl + len[k] >= (int)sizeof key) break; memcpy(key + kl, buf + pos[k], (size_t)len[k]); kl += len[k]; }
            const char *w = NULL; int wl = 0, sc = 0;
            if (l >= 2 && (w = word_exact(key, kl, 0, &wl))) sc = l * l * 2;
            else if (l == 1) { int cl; const char *c = syl_chars(key, kl, &cl); if (c && cl) { w = c; wl = utf8_len1(c); sc = 1; } }
            if (!w) continue;
            int ns = dp[i].score + sc;
            if (!dp[i + l].ok || dp[i + l].score < ns) { dp[i + l].ok = true; dp[i + l].score = ns; dp[i + l].prev = i; dp[i + l].w = w; dp[i + l].wl = wl; }
        }
    }
    if (!dp[n].ok) return false;
    /* 回溯 */
    int idx[MAXSYL + 1], m = 0;
    for (int j = n; j > 0; j = dp[j].prev) idx[m++] = j;
    size_t o = 0;
    for (int k = m - 1; k >= 0; k--) {
        int j = idx[k];
        if (o + (size_t)dp[j].wl + 1 > cap) return false;
        memcpy(out + o, dp[j].w, (size_t)dp[j].wl); o += (size_t)dp[j].wl;
    }
    out[o] = 0;
    return true;
}

int py_candidates(const char *buf, py_cand_t *out, int max)
{
    int n = 0, L = (int)strlen(buf);
    if (!L) return 0;
    int pos[MAXSYL], len[MAXSYL], ns = split(buf, pos, len);
    bool all = true;
    for (int i = 0; i < ns; i++) if (!py_is_syllable(buf + pos[i], len[i])) all = false;
    int wl; const char *w;
    /* 1 整句 */
    if (ns >= 2 && all && !word_exact(buf, L, 0, &wl)) {
        char s[40];
        if (sentence(buf, pos, len, ns, s, sizeof s)) n = add(out, n, max, s, (int)strlen(s), L);
    }
    /* 2 完整词（同音词按词频列出前几个） */
    for (int k = 0; k < 6 && (w = word_exact(buf, L, k, &wl)); k++) n = add(out, n, max, w, wl, L);
    /* 3 前缀词 */
    if (L >= 3) {
        const char *p = PY_WORDS, *end = PY_WORDS + PY_WORDS_LEN; int got = 0;
        while (p < end && got < 6 && n < max) {
            const char *tab = memchr(p, '\t', (size_t)(end - p)); if (!tab) break;
            const char *nl = memchr(tab, '\n', (size_t)(end - tab)); if (!nl) nl = end;
            if ((int)(tab - p) > L && !memcmp(p, buf, (size_t)L)) { int b = n; n = add(out, n, max, tab + 1, (int)(nl - tab - 1), L); got += n > b; }
            p = nl + 1;
        }
    }
    /* 4 前几个音节组成的词 */
    for (int k = ns; k >= 2; k--) {
        char key[64]; int kl = 0;
        for (int i = 0; i < k; i++) { memcpy(key + kl, buf + pos[i], (size_t)len[i]); kl += len[i]; }
        if (kl == L) continue;
        for (int j = 0; j < 3 && (w = word_exact(key, kl, j, &wl)); j++) n = add(out, n, max, w, wl, kl);
    }
    /* 5 首音节单字；不是完整音节时取以它开头的各音节前两个字 */
    int fl = len[0], cl;
    const char *cs = syl_chars(buf, fl, &cl);
    if (cs) {
        for (int i = 0; i < cl && n < max; i += utf8_len1(cs + i)) n = add(out, n, max, cs + i, utf8_len1(cs + i), fl);
    } else {
        const char *p = PY_CHARS, *end = PY_CHARS + PY_CHARS_LEN;
        while (p < end && n < max) {
            const char *tab = memchr(p, '\t', (size_t)(end - p)); if (!tab) break;
            const char *nl = memchr(tab, '\n', (size_t)(end - tab)); if (!nl) nl = end;
            if ((int)(tab - p) >= fl && !memcmp(p, buf, (size_t)fl)) {
                const char *c = tab + 1;
                for (int k = 0; k < 2 && c < nl; k++) { int l = utf8_len1(c); n = add(out, n, max, c, l, fl); c += l; }
            }
            p = nl + 1;
        }
    }
    return n;
}
