/* apps/weather.h - weather API for Yellowfin
 *
 *   static weather_t w;
 *   if (weather_update(&w) == 0)           // IP -> location (ipwho.is), then Open-Meteo
 *       draw(w.city, w.temp_c10, w.code);
 *
 * No libc, no malloc, no floats: temperatures are integers in tenths of a degree.
 * Uses feed_http_fetch() from feed.c for HTTPS, redirects and chunked bodies.
 */
#ifndef WEATHER_H
#define WEATHER_H

enum {
    WEATHER_ERR_NET      = -1,     /* no connection / request failed */
    WEATHER_ERR_HTTP     = -2,     /* server answered something other than 200 */
    WEATHER_ERR_PARSE    = -3,     /* reply was not what we expected */
    WEATHER_ERR_LOCATION = -4      /* IP lookup failed or gave no coordinates */
};

/* what picture / icon to show */
enum { WK_SUNNY, WK_CLOUDY, WK_FOG, WK_RAIN, WK_SNOW, WK_THUNDER };

typedef struct weather {
    int  have_loc;                 /* 1 once city/lat/lon are set */
    char city[40];
    char lat[16], lon[16];         /* decimal degrees as text, 2 decimals, e.g. "60.17" */
    int  valid;                    /* 1 after a successful weather_fetch */
    int  temp_c10;                 /* tenths of a degree Celsius: -13 means -1.3 */
    int  code;                     /* WMO weather code (0 clear ... 95+ thunderstorm) */
    int  is_day;                   /* 1 day, 0 night */
    int  wind_ms10;                /* tenths of m/s: 32 means 3.2 m/s */
} weather_t;

/* IP -> city + coordinates. Returns 0 or WEATHER_ERR_*. */
int  weather_locate(weather_t *w);

/* Skip the IP lookup and use fixed coordinates (e.g. from a settings file). */
void weather_set_location(weather_t *w, const char *city, const char *lat, const char *lon);

/* Current weather for w->lat / w->lon. Returns 0 or WEATHER_ERR_*. */
int  weather_fetch(weather_t *w);

/* Locate if no location is known yet, then fetch. */
int  weather_update(weather_t *w);

/* ---- helpers for the widget ---- */
const char *weather_error_str(int err);
const char *weather_code_text(int code);      /* "Light snow", "Thunderstorm", ... */
int         weather_kind(int code);           /* WK_* */
void        weather_temp_str(int c10, char *out);   /* -13 -> "-1.3" (out >= 8 bytes) */
int         weather_round(int c10);           /* -13 -> -1, 126 -> 13 */

/* ---- parsers (public so they can be tested without a network) ---- */
int  weather_parse_location(const char *json, int len, weather_t *w);   /* 0 or WEATHER_ERR_* */
int  weather_parse_current(const char *json, int len, weather_t *w);    /* 0 or WEATHER_ERR_* */

/* Shell command body: `weather` (IP location) or `weather <lat> <lon>`.
 * `out` prints a string as-is (e.g. kputs). */
void weather_cmd(const char *args, void (*out)(const char *s));

#endif