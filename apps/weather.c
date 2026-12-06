/* apps/weather.c - IP location (ipwho.is) + current weather (Open-Meteo). No libc. */
#include "weather.h"
#include "feed.h"

#define LOCATE_URL  "https://ipwho.is/?fields=success,city,latitude,longitude"
#define WEATHER_URL "https://api.open-meteo.com/v1/forecast?latitude="

/* ---------------------------------------------------------------------
 * helpers
 * --------------------------------------------------------------------- */

static int str_len(const char *s) { int n = 0; while (s[n]) n++; return n; }
static int is_digit(int c) { return c >= '0' && c <= '9'; }
static int is_ws(int c)    { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

static const char *mem_find(const char *h, const char *end, const char *needle)
{
    int n = str_len(needle), i;
    for (; h + n <= end; h++) {
        if (*h != needle[0]) continue;
        for (i = 1; i < n && h[i] == needle[i]; i++) ;
        if (i == n) return h;
    }
    return 0;
}

/* After "key": and any spaces, return the position of the value, or 0.
 * The key must be followed by its closing quote, so "current" does not match
 * "current_units" (which comes first in an Open-Meteo reply). */
static const char *jfind(const char *p, const char *end, const char *key)
{
    char pat[40];
    int n = 0, k;

    if (str_len(key) > 30) return 0;
    pat[n++] = '"';
    for (k = 0; key[k]; k++) pat[n++] = key[k];
    pat[n++] = '"';
    pat[n] = 0;

    while (p < end) {
        const char *q = mem_find(p, end, pat);
        if (!q) return 0;
        q += n;
        while (q < end && is_ws(*q)) q++;
        if (q < end && *q == ':') {
            q++;
            while (q < end && is_ws(*q)) q++;
            return q < end ? q : 0;
        }
        p = q;
    }
    return 0;
}

/* number -> tenths, rounded: "-1.34" -> -13, "12.56" -> 126 */
static int parse_tenths(const char *p, const char *end, int *out)
{
    int neg = 0, ip = 0, d1 = 0, d2 = 0, any = 0, v;

    if (p < end && *p == '-') { neg = 1; p++; }
    else if (p < end && *p == '+') p++;
    while (p < end && is_digit(*p)) { ip = ip * 10 + (*p - '0'); p++; any = 1; if (ip > 100000) break; }
    if (p < end && *p == '.') {
        p++;
        if (p < end && is_digit(*p)) { d1 = *p - '0'; p++; }
        if (p < end && is_digit(*p)) { d2 = *p - '0'; p++; }
    }
    if (!any) return 0;
    v = ip * 10 + d1;
    if (d2 >= 5) v++;
    *out = neg ? -v : v;
    return 1;
}

static int parse_int(const char *p, const char *end, int *out)
{
    int t;
    if (!parse_tenths(p, end, &t)) return 0;
    *out = t / 10;
    return 1;
}

/* copy a coordinate like -12.3456789 as "-12.34" (sign, digits, at most 2 decimals) */
static int copy_coord(const char *p, const char *end, char *out, int max)
{
    int n = 0, dec = -1, digits = 0;

    if (p < end && *p == '-') { if (n < max - 1) out[n++] = '-'; p++; }
    while (p < end) {
        if (is_digit(*p)) {
            if (dec >= 0) { if (dec >= 2) { p++; continue; } dec++; }
            if (n < max - 1) out[n++] = *p;
            digits++;
        } else if (*p == '.' && dec < 0) {
            if (n < max - 1) out[n++] = '.';
            dec = 0;
        } else {
            break;
        }
        p++;
    }
    out[n] = 0;
    return digits > 0;
}

static void str_set(char *d, const char *s, int max)
{
    int i = 0;
    while (s[i] && i < max - 1) { d[i] = s[i]; i++; }
    d[i] = 0;
}

static int put_str(char *out, int n, int max, const char *s)
{
    while (*s && n < max - 1) out[n++] = *s++;
    out[n] = 0;
    return n;
}

/* ---------------------------------------------------------------------
 * parsing
 * --------------------------------------------------------------------- */

int weather_parse_location(const char *json, int len, weather_t *w)
{
    const char *end = json + len, *v;

    v = jfind(json, end, "success");
    if (v && *v == 'f') return WEATHER_ERR_LOCATION;             /* {"success":false,...} */

    v = jfind(json, end, "latitude");
    if (!v || !copy_coord(v, end, w->lat, sizeof w->lat)) return WEATHER_ERR_LOCATION;
    v = jfind(json, end, "longitude");
    if (!v || !copy_coord(v, end, w->lon, sizeof w->lon)) return WEATHER_ERR_LOCATION;

    str_set(w->city, "Unknown", sizeof w->city);
    v = jfind(json, end, "city");
    if (v && *v == '"') {
        const char *e = v + 1;
        while (e < end && *e != '"') { if (*e == '\\' && e + 1 < end) e++; e++; }
        if (e > v + 1) feed_clean(v + 1, (int)(e - (v + 1)), w->city, sizeof w->city, 0);
    }
    w->have_loc = 1;
    return 0;
}

int weather_parse_current(const char *json, int len, weather_t *w)
{
    const char *end = json + len, *c, *ce, *v;
    int temp, code, day = 1, wind = 0;

    c = jfind(json, end, "current");
    if (!c || *c != '{') return WEATHER_ERR_PARSE;
    ce = mem_find(c, end, "}");
    if (!ce) ce = end;

    v = jfind(c, ce, "temperature_2m");
    if (!v || !parse_tenths(v, ce, &temp)) return WEATHER_ERR_PARSE;
    v = jfind(c, ce, "weather_code");
    if (!v || !parse_int(v, ce, &code)) return WEATHER_ERR_PARSE;
    v = jfind(c, ce, "is_day");
    if (v) parse_int(v, ce, &day);
    v = jfind(c, ce, "wind_speed_10m");
    if (v) parse_tenths(v, ce, &wind);

    w->temp_c10 = temp;
    w->code = code;
    w->is_day = day != 0;
    w->wind_ms10 = wind;
    w->valid = 1;
    return 0;
}

/* ---------------------------------------------------------------------
 * network
 * --------------------------------------------------------------------- */

static int map_err(int feed_err)
{
    if (feed_err == FEED_ERR_HTTP) return WEATHER_ERR_HTTP;
    return WEATHER_ERR_NET;
}

int weather_locate(weather_t *w)
{
    char *body;
    int len, r;

    r = feed_http_fetch(LOCATE_URL, &body, &len);
    if (r != 0) return map_err(r);
    return weather_parse_location(body, len, w);
}

void weather_set_location(weather_t *w, const char *city, const char *lat, const char *lon)
{
    str_set(w->city, city, sizeof w->city);
    copy_coord(lat, lat + str_len(lat), w->lat, sizeof w->lat);
    copy_coord(lon, lon + str_len(lon), w->lon, sizeof w->lon);
    w->have_loc = (w->lat[0] && w->lon[0]);
}

int weather_fetch(weather_t *w)
{
    char url[160], *body;
    int n = 0, len, r;

    if (!w->have_loc) return WEATHER_ERR_LOCATION;

    n = put_str(url, n, sizeof url, WEATHER_URL);
    n = put_str(url, n, sizeof url, w->lat);
    n = put_str(url, n, sizeof url, "&longitude=");
    n = put_str(url, n, sizeof url, w->lon);
    n = put_str(url, n, sizeof url,
                "&current=temperature_2m,weather_code,is_day,wind_speed_10m&wind_speed_unit=ms");

    r = feed_http_fetch(url, &body, &len);
    if (r != 0) return map_err(r);
    return weather_parse_current(body, len, w);
}

int weather_update(weather_t *w)
{
    int r;

    if (!w->have_loc) {
        r = weather_locate(w);
        if (r != 0) return r;
    }
    return weather_fetch(w);
}

/* ---------------------------------------------------------------------
 * helpers for display
 * --------------------------------------------------------------------- */

const char *weather_error_str(int err)
{
    switch (err) {
    case WEATHER_ERR_NET:      return "No connection";
    case WEATHER_ERR_HTTP:     return "Server error";
    case WEATHER_ERR_PARSE:    return "Unexpected reply";
    case WEATHER_ERR_LOCATION: return "Location unknown";
    default:                   return "Unknown error";
    }
}

const char *weather_code_text(int c)
{
    switch (c) {
    case 0:  return "Clear sky";
    case 1:  return "Mainly clear";
    case 2:  return "Partly cloudy";
    case 3:  return "Overcast";
    case 45: case 48: return "Fog";
    case 51: case 53: case 55: return "Drizzle";
    case 56: case 57: return "Freezing drizzle";
    case 61: return "Light rain";
    case 63: return "Rain";
    case 65: return "Heavy rain";
    case 66: case 67: return "Freezing rain";
    case 71: return "Light snow";
    case 73: return "Snow";
    case 75: return "Heavy snow";
    case 77: return "Snow grains";
    case 80: return "Light showers";
    case 81: return "Showers";
    case 82: return "Heavy showers";
    case 85: case 86: return "Snow showers";
    case 95: return "Thunderstorm";
    case 96: case 99: return "Thunder and hail";
    default: return "Unknown";
    }
}

int weather_kind(int c)
{
    if (c == 0 || c == 1)                         return WK_SUNNY;
    if (c == 2 || c == 3)                         return WK_CLOUDY;
    if (c == 45 || c == 48)                       return WK_FOG;
    if ((c >= 51 && c <= 67) || (c >= 80 && c <= 82)) return WK_RAIN;
    if ((c >= 71 && c <= 77) || c == 85 || c == 86)   return WK_SNOW;
    if (c >= 95 && c <= 99)                       return WK_THUNDER;
    return WK_CLOUDY;
}

void weather_temp_str(int c10, char *out)
{
    int n = 0, a = c10 < 0 ? -c10 : c10, ip = a / 10, t[6], k = 0;

    if (c10 < 0) out[n++] = '-';
    if (ip == 0) t[k++] = 0;
    while (ip > 0 && k < 5) { t[k++] = ip % 10; ip /= 10; }
    while (k > 0) out[n++] = (char)('0' + t[--k]);
    out[n++] = '.';
    out[n++] = (char)('0' + a % 10);
    out[n] = 0;
}

int weather_round(int c10)
{
    return c10 >= 0 ? (c10 + 5) / 10 : -((-c10 + 5) / 10);
}

/* ---------------------------------------------------------------------
 * shell command: weather | weather <lat> <lon>
 * --------------------------------------------------------------------- */

void weather_cmd(const char *args, void (*out)(const char *s))
{
    static weather_t w;
    char line[96], tmp[12];
    const char *p = args;
    int n, r;

    w.have_loc = 0;
    w.valid = 0;

    while (*p == ' ') p++;
    if (*p) {                                          /* manual coordinates */
        char lat[16], lon[16];
        int a = 0, b = 0;

        while (*p && *p != ' ' && a < 15) lat[a++] = *p++;
        lat[a] = 0;
        while (*p == ' ') p++;
        while (*p && *p != ' ' && b < 15) lon[b++] = *p++;
        lon[b] = 0;
        weather_set_location(&w, "Manual", lat, lon);
        if (!w.have_loc) {
            out("Usage: weather [lat lon]   e.g. weather 60.17 24.94\n");
            return;
        }
    } else {
        out("Locating via IP (ipwho.is)...\n");
        r = weather_locate(&w);
        if (r != 0) {
            n = put_str(line, 0, sizeof line, "weather: ");
            n = put_str(line, n, sizeof line, weather_error_str(r));
            put_str(line, n, sizeof line, " (location)\n");
            out(line);
            return;
        }
    }

    n = put_str(line, 0, sizeof line, "Location: ");
    n = put_str(line, n, sizeof line, w.city);
    n = put_str(line, n, sizeof line, " (");
    n = put_str(line, n, sizeof line, w.lat);
    n = put_str(line, n, sizeof line, ", ");
    n = put_str(line, n, sizeof line, w.lon);
    put_str(line, n, sizeof line, ")\n");
    out(line);

    out("Fetching Open-Meteo...\n");
    r = weather_fetch(&w);
    if (r != 0) {
        n = put_str(line, 0, sizeof line, "weather: ");
        n = put_str(line, n, sizeof line, weather_error_str(r));
        put_str(line, n, sizeof line, "\n");
        out(line);
        return;
    }

    weather_temp_str(w.temp_c10, tmp);
    n = put_str(line, 0, sizeof line, tmp);
    n = put_str(line, n, sizeof line, " C, ");
    n = put_str(line, n, sizeof line, weather_code_text(w.code));
    n = put_str(line, n, sizeof line, w.is_day ? " (day), wind " : " (night), wind ");
    weather_temp_str(w.wind_ms10, tmp);
    n = put_str(line, n, sizeof line, tmp);
    put_str(line, n, sizeof line, " m/s\n");
    out(line);
}