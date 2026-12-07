#include "kobi_core.h"
#include "cJSON.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>

wx_kind_t wx_kind(int code, bool is_day)
{
    if (code == 0 || code == 1) return is_day ? (code == 0 ? WX_SUN : WX_PART) : WX_NIGHT;
    if (code == 2) return is_day ? WX_PART : WX_NIGHT;
    if (code == 3) return WX_CLOUD;
    if (code == 45 || code == 48) return WX_FOG;
    if ((code >= 71 && code <= 77) || code == 85 || code == 86) return WX_SNOW;
    if (code >= 95) return WX_THUNDER;
    if ((code >= 51 && code <= 67) || (code >= 80 && code <= 82)) return WX_RAIN;
    return WX_CLOUD;
}

const char *wx_text(int code)
{
    switch (code) {
    case 0: return "晴"; case 1: return "晴间多云"; case 2: return "多云"; case 3: return "阴";
    case 45: case 48: return "雾";
    case 51: case 53: case 55: return "毛毛雨"; case 56: case 57: return "冻毛毛雨";
    case 61: return "小雨"; case 63: return "中雨"; case 65: return "大雨"; case 66: case 67: return "冻雨";
    case 71: return "小雪"; case 73: return "中雪"; case 75: return "大雪"; case 77: return "雪粒";
    case 80: return "阵雨"; case 81: return "阵雨"; case 82: return "强阵雨";
    case 85: case 86: return "阵雪";
    case 95: return "雷阵雨"; case 96: case 99: return "雷阵雨伴冰雹";
    default: return "未知";
    }
}

const char *wx_icon_name(wx_kind_t k)
{
    switch (k) {
    case WX_SUN: return "sun"; case WX_PART: return "part"; case WX_NIGHT: return "night";
    case WX_RAIN: case WX_THUNDER: return "rain"; case WX_SNOW: return "snow";
    default: return "cloud";
    }
}

/* "2026-12-06T14:30" -> 日期 20261206、小时 14 */
static bool parse_iso(const char *s, int *ymd, int *hour)
{
    int y, m, d, h = 0, mi = 0;
    if (!s) return false;
    int n = sscanf(s, "%d-%d-%dT%d:%d", &y, &m, &d, &h, &mi);
    if (n < 3) return false;
    if (ymd) *ymd = y * 10000 + m * 100 + d;
    if (hour) *hour = h;
    return true;
}
static int weekday_of(int ymd)
{
    int y = ymd / 10000, m = ymd / 100 % 100, d = ymd % 100;
    static const int t[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (m < 3) y -= 1;
    return (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;
}
static double num(cJSON *a, int i) { cJSON *x = cJSON_GetArrayItem(a, i); return cJSON_IsNumber(x) ? x->valuedouble : NAN; }

bool wx_parse_forecast(const char *json, wx_data_t *out)
{
    memset(out, 0, sizeof(*out));
    cJSON *root = cJSON_Parse(json);
    if (!root) return false;
    bool ok = false;
    cJSON *cur = cJSON_GetObjectItem(root, "current");
    cJSON *hourly = cJSON_GetObjectItem(root, "hourly");
    cJSON *daily = cJSON_GetObjectItem(root, "daily");
    if (!cur || !hourly || !daily) goto done;
    cJSON *ct = cJSON_GetObjectItem(cur, "temperature_2m"), *cc = cJSON_GetObjectItem(cur, "weather_code"),
          *cd = cJSON_GetObjectItem(cur, "is_day"), *ctime = cJSON_GetObjectItem(cur, "time");
    if (!cJSON_IsNumber(ct) || !cJSON_IsNumber(cc)) goto done;
    out->temp = (float)ct->valuedouble; out->code = cc->valueint; out->is_day = cJSON_IsNumber(cd) ? cd->valueint != 0 : true;
    int cur_ymd = 0, cur_h = 0;
    parse_iso(cJSON_IsString(ctime) ? ctime->valuestring : NULL, &cur_ymd, &cur_h);
    out->cur_hour = cur_h;
    out->simulated = cJSON_IsTrue(cJSON_GetObjectItem(root, "kobi_simulated"));
    /* 逐小时：从当前小时开始取 24 个 */
    cJSON *ht = cJSON_GetObjectItem(hourly, "time"), *htemp = cJSON_GetObjectItem(hourly, "temperature_2m"),
          *hc = cJSON_GetObjectItem(hourly, "weather_code"), *hd = cJSON_GetObjectItem(hourly, "is_day"),
          *hp = cJSON_GetObjectItem(hourly, "precipitation_probability");
    int nh = cJSON_GetArraySize(ht);
    float tmin = out->temp, tmax = out->temp;
    for (int i = 0; i < nh && out->n_hours < 24; i++) {
        int ymd, h;
        if (!parse_iso(cJSON_GetArrayItem(ht, i)->valuestring, &ymd, &h)) continue;
        double t = num(htemp, i);
        if (isnan(t)) continue;
        if (ymd == cur_ymd) { if (t < tmin) tmin = (float)t; if (t > tmax) tmax = (float)t; }
        if (ymd < cur_ymd || (ymd == cur_ymd && h < cur_h)) continue;
        wx_hour_t *o = &out->hours[out->n_hours++];
        o->hour = h; o->temp = (float)t; o->code = (int)num(hc, i);
        o->is_day = hd ? num(hd, i) != 0 : (h >= 6 && h < 18);
        double pp = hp ? num(hp, i) : NAN; o->prob = isnan(pp) ? -1 : (int)pp;
    }
    cJSON *dt = cJSON_GetObjectItem(daily, "time"), *dc = cJSON_GetObjectItem(daily, "weather_code"),
          *dmax = cJSON_GetObjectItem(daily, "temperature_2m_max"), *dmin = cJSON_GetObjectItem(daily, "temperature_2m_min");
    int nd = cJSON_GetArraySize(dt);
    for (int i = 0; i < nd && out->n_days < 3; i++) {
        int ymd;
        if (!parse_iso(cJSON_GetArrayItem(dt, i)->valuestring, &ymd, NULL)) continue;
        wx_day_t *o = &out->days[out->n_days++];
        o->wday = weekday_of(ymd); o->code = (int)num(dc, i);
        o->tmax = (float)num(dmax, i); o->tmin = (float)num(dmin, i);
        if (ymd == cur_ymd) { if (o->tmax > tmax) tmax = o->tmax; if (o->tmin < tmin) tmin = o->tmin; }
    }
    out->today_min = tmin; out->today_max = tmax;
    /* 今天的 3 天条目也包含逐小时和当前温度 */
    if (out->n_days) { out->days[0].tmin = tmin; out->days[0].tmax = tmax; }
    ok = out->n_hours > 0 && out->n_days > 0;
done:
    cJSON_Delete(root);
    return ok;
}

int wx_parse_geocode(const char *json, wx_place_t *out, int max)
{
    cJSON *root = cJSON_Parse(json);
    if (!root) return -1;
    cJSON *res = cJSON_GetObjectItem(root, "results");
    int n = 0;
    cJSON *it;
    cJSON_ArrayForEach(it, res) {
        if (n >= max) break;
        cJSON *nm = cJSON_GetObjectItem(it, "name"), *la = cJSON_GetObjectItem(it, "latitude"), *lo = cJSON_GetObjectItem(it, "longitude");
        if (!cJSON_IsString(nm) || !cJSON_IsNumber(la) || !cJSON_IsNumber(lo)) continue;
        wx_place_t *p = &out[n++];
        memset(p, 0, sizeof(*p));
        snprintf(p->name, sizeof p->name, "%s", nm->valuestring);
        cJSON *a1 = cJSON_GetObjectItem(it, "admin1"), *c = cJSON_GetObjectItem(it, "country");
        if (cJSON_IsString(a1)) snprintf(p->admin, sizeof p->admin, "%s", a1->valuestring);
        if (cJSON_IsString(c)) snprintf(p->country, sizeof p->country, "%s", c->valuestring);
        p->lat = (float)la->valuedouble; p->lon = (float)lo->valuedouble;
    }
    cJSON_Delete(root);
    return n;
}

void wx_build_forecast_url(char *out, size_t cap, float lat, float lon)
{
    snprintf(out, cap, "https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
             "&current=temperature_2m,weather_code,is_day&hourly=temperature_2m,weather_code,is_day,precipitation_probability"
             "&daily=weather_code,temperature_2m_max,temperature_2m_min&timezone=auto&forecast_days=3", lat, lon);
}

void wx_build_geocode_url(char *out, size_t cap, const char *name)
{
    char enc[160]; size_t j = 0;
    static const char hex[] = "0123456789ABCDEF";
    for (const unsigned char *p = (const unsigned char *)name; *p && j + 4 < sizeof enc; p++) {
        if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '-' || *p == '_' || *p == '.') enc[j++] = (char)*p;
        else { enc[j++] = '%'; enc[j++] = hex[*p >> 4]; enc[j++] = hex[*p & 15]; }
    }
    enc[j] = 0;
    snprintf(out, cap, "https://geocoding-api.open-meteo.com/v1/search?name=%s&count=8&language=zh&format=json", enc);
}

bool wx_cache_valid(time_t fetched_at, time_t now)
{
    return fetched_at > 0 && now >= fetched_at && now - fetched_at < 30 * 60;
}
