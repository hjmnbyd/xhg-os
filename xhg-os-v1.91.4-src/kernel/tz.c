/* tz.c — v1.89.77 时区模块实现（精选表 + 四条夏令时规则）
 * 纪元换算用 Hinnant civil 算法（days_from_civil / civil_from_days），
 * 与 sched.c rtc_wall_secs 的 days_from_civil 各自独立、互不依赖。 */
#include "tz.h"

/* 夏令时规则代号：
 * 1=EU：三月最后一个周日 01:00 UTC → 十月最后一个周日 01:00 UTC
 * 2=US：三月第二个周日 02:00当地标准 → 十一月第一个周日 02:00当地（夏令）
 * 3=AU：十月第一个周日 02:00当地标准 → 次年四月第一个周日 03:00当地（夏令，跨年）
 * 4=NZ：九月最后一个周日 02:00当地标准 → 次年四月第一个周日 03:00当地（跨年） */
const tz_entry tz_table[] = {
    { "Beijing",     480, 0 },   /* 默认：中国标准时间 UTC+8，无夏令时 */
    { "Tokyo",       540, 0 },
    { "Sydney",      600, 3 },
    { "Adelaide",    570, 3 },   /* +9:30 半时区样例 */
    { "Auckland",    720, 4 },
    { "Nukualofa",   780, 0 },   /* +13 */
    { "Kiritimati",  840, 0 },   /* +14 */
    { "Bangkok",     420, 0 },
    { "Dhaka",       360, 0 },
    { "Delhi",       330, 0 },   /* +5:30 半时区样例 */
    { "Karachi",     300, 0 },
    { "Dubai",       240, 0 },
    { "Moscow",      180, 0 },
    { "Johannesburg",120, 0 },
    { "Paris",        60, 1 },
    { "London",        0, 1 },
    { "Sao Paulo",  -180, 0 },
    { "New York",   -300, 2 },
    { "Chicago",    -360, 2 },
    { "Denver",     -420, 2 },
    { "L.A.",       -480, 2 },
    { "Anchorage",  -540, 2 },
    { "Honolulu",   -600, 0 },
    { "Pago Pago",  -660, 0 },
    { "Eniwetok",   -720, 0 },   /* -12 */
    { "Caracas",    -240, 0 },
};
const int tz_count = (int)(sizeof(tz_table) / sizeof(tz_table[0]));
int tz_current = 0;                  /* 默认北京 */

/* ---- 公历 ↔ 天数（1970-01-01 = 0），Hinnant 算法 ---- */
static long days_from_civil(long y, unsigned m, unsigned d) {
    y -= m <= 2;
    long era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153u * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (long)doe - 719468;
}
static void civil_from_days(long z, long *y, unsigned *m, unsigned *d) {
    z += 719468;
    long era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long yy = (long)yoe + era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1;
    *m = mp + (mp < 10 ? 3 : -9);
    *y = yy + (*m <= 2);
}
/* 某月第 n 个周日（n=1..5）或最后一个周日（n=0）的日号；无则回 0 */
static unsigned sunday_of_month(long y, unsigned m, unsigned n) {
    unsigned dim;
    if (m == 2) dim = ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0) ? 29 : 28;
    else dim = (m == 4 || m == 6 || m == 9 || m == 11) ? 30 : 31;
    long first = days_from_civil(y, m, 1);
    unsigned wd = (unsigned)((first + 4) % 7);   /* 0=周日（1970-01-01 周四） */
    unsigned d;
    if (n == 0) {                                /* 最后一个周日 */
        unsigned last_wd = (unsigned)((first + dim - 1 + 4) % 7);
        d = dim - last_wd;
    } else {
        d = 1u + ((7u * n) - wd) % 7u;           /* 第 n 个周日 */
    }
    if (d > dim) return 0;
    return d;
}
/* 给定规则与 UTC 纪元秒，判是否处于夏令时（±1 小时边界误差可忽略） */
static int dst_active(unsigned char rule, unsigned long long utc) {
    long y; unsigned m, d;
    civil_from_days((long)(utc / 86400ULL), &y, &m, &d);
    long off = tz_table[tz_current].off;
    long s = 0, e = 0;
    switch (rule) {
    case 1: {   /* EU */
        unsigned sd = sunday_of_month(y, 3, 0), ed = sunday_of_month(y, 10, 0);
        if (!sd || !ed) return 0;
        s = days_from_civil(y, 3, sd) * 86400L + 3600L;
        e = days_from_civil(y, 10, ed) * 86400L + 3600L;
        return (long)utc >= s && (long)utc < e;
    }
    case 2: {   /* US */
        unsigned sd = sunday_of_month(y, 3, 2), ed = sunday_of_month(y, 11, 1);
        if (!sd || !ed) return 0;
        s = days_from_civil(y, 3, sd) * 86400L + 7200L - off * 60L;
        e = days_from_civil(y, 11, ed) * 86400L + 7200L - (off + 60L) * 60L;
        return (long)utc >= s && (long)utc < e;
    }
    case 3: {   /* AU：跨年，十月 → 次年四月 */
        unsigned sd = sunday_of_month(y, 10, 1), ed = sunday_of_month(y, 4, 1);
        if (!sd || !ed) return 0;
        s = days_from_civil(y, 10, sd) * 86400L + 7200L - off * 60L;
        e = days_from_civil(y, 4, ed) * 86400L + 10800L - (off + 60L) * 60L;
        return (long)utc >= s || (long)utc < e;
    }
    case 4: {   /* NZ：跨年，九月 → 次年四月 */
        unsigned sd = sunday_of_month(y, 9, 0), ed = sunday_of_month(y, 4, 1);
        if (!sd || !ed) return 0;
        s = days_from_civil(y, 9, sd) * 86400L + 7200L - off * 60L;
        e = days_from_civil(y, 4, ed) * 86400L + 10800L - (off + 60L) * 60L;
        return (long)utc >= s || (long)utc < e;
    }
    default:
        return 0;
    }
}

void tz_render(unsigned long long utc, char out[20]) {
    long off = tz_table[tz_current].off;
    if (tz_table[tz_current].dst && dst_active(tz_table[tz_current].dst, utc))
        off += 60;
    long long local = (long long)utc + off * 60LL;
    long days = (long)(local / 86400LL);
    long secs = local - days * 86400LL;
    long y; unsigned mo, d;
    civil_from_days(days, &y, &mo, &d);
    int h = (int)(secs / 3600), mi = (int)((secs % 3600) / 60), ss = (int)(secs % 60);
    out[0] = (char)('0' + (int)(y / 1000) % 10);
    out[1] = (char)('0' + (int)(y / 100) % 10);
    out[2] = (char)('0' + (int)(y / 10) % 10);
    out[3] = (char)('0' + (int)y % 10);
    out[4] = '-';
    out[5] = (char)('0' + mo / 10);
    out[6] = (char)('0' + mo % 10);
    out[7] = '-';
    out[8] = (char)('0' + d / 10);
    out[9] = (char)('0' + d % 10);
    out[10] = ' ';
    out[11] = (char)('0' + h / 10);
    out[12] = (char)('0' + h % 10);
    out[13] = ':';
    out[14] = (char)('0' + mi / 10);
    out[15] = (char)('0' + mi % 10);
    out[16] = ':';
    out[17] = (char)('0' + ss / 10);
    out[18] = (char)('0' + ss % 10);
    out[19] = 0;
}

const char *tz_label(int idx, char buf[24]) {
    const tz_entry *t = &tz_table[idx];
    int p = 0;
    const char *c = t->city;
    while (*c && p < 12) buf[p++] = *c++;
    buf[p++] = ' ';
    int off = t->off;
    if (off < 0) { buf[p++] = '-'; off = -off; } else buf[p++] = '+';
    buf[p++] = (char)('0' + off / 60);
    if (off % 60) {
        buf[p++] = ':';
        buf[p++] = (char)('0' + (off % 60) / 10);
        buf[p++] = (char)('0' + (off % 60) % 10);
    }
    if (t->dst) buf[p++] = '*';   /* 有夏令时标记 */
    buf[p] = 0;
    return buf;
}
