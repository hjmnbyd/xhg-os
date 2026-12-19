/* tz.h — v1.89.77 时区模块（用户 12-15 点单：默认北京，全球时区都加上）
 * 精选表路线：完整 IANA tzdata 数 MB 装不下也不需要，取主要时区/
 * 代表城市一列（覆盖 UTC-12 ~ +14），夏令时地区按规则换算。
 * 偏移量集中一处（分钟数），桌面时钟与今后 date 类命令共用。 */
#ifndef TZ_H
#define TZ_H

typedef struct {
    const char *city;   /* ASCII 名（菜单用，中文字库缺字风险不走） */
    int          off;   /* 标准时偏移，分钟（东正西负） */
    unsigned char dst;  /* 0=无夏令时 1=EU 2=US 3=AU 4=NZ */
} tz_entry;

extern const tz_entry tz_table[];
extern const int      tz_count;
extern int            tz_current;            /* 默认=北京（东八区） */

/* 纪元秒（rtc_wall_secs，CMOS=UTC 语义）→ "YYYY-MM-DD HH:MM:SS"（本地） */
void tz_render(unsigned long long utc, char out[20]);

/* 菜单标签 "Beijing +8" / "Delhi +5:30"（含夏令时标记 *） */
const char *tz_label(int idx, char buf[24]);

#endif
