/* v1.9 拼音输入：音节 -> 候选字（UTF-8，每字 3 字节）。
 * 由 .tmp/gen_ime.py 生成，候选字全部在字库里，勿手改。 */
#include "kernel.h"

typedef struct { const char *syl; const char *cands; } ime_item_t;

static const ime_item_t ime_tab[] = {
    {"ben", "本"},
    {"bian", "变"},
    {"biao", "表"},
    {"bu", "不"},
    {"chong", "重"},
    {"cun", "存"},
    {"cuo", "错"},
    {"dao", "到道"},
    {"de", "的"},
    {"deng", "登"},
    {"di", "地第"},
    {"diao", "掉"},
    {"dong", "动"},
    {"dou", "、，"},
    {"du", "读"},
    {"dui", "对"},
    {"er", "二"},
    {"fa", "法"},
    {"fen", "分"},
    {"fh", "；"},
    {"fu", "复"},
    {"gai", "改"},
    {"ge", "个"},
    {"gong", "共"},
    {"gou", "够"},
    {"guan", "管"},
    {"hai", "还"},
    {"hao", "好号"},
    {"he", "核"},
    {"hou", "后"},
    {"hu", "户"},
    {"hua", "画"},
    {"huan", "换还"},
    {"hui", "回恢"},
    {"ji", "机记"},
    {"jian", "件"},
    {"jie", "节"},
    {"jing", "经"},
    {"jiu", "就旧"},
    {"ju", "（）"},
    {"jh", "："},
    {"kai", "开"},
    {"kan", "看"},
    {"kong", "空"},
    {"kuai", "块"},
    {"lai", "来"},
    {"le", "了"},
    {"li", "理"},
    {"liao", "聊了"},
    {"ling", "令"},
    {"lu", "路"},
    {"luo", "络"},
    {"ma", "码"},
    {"man", "满"},
    {"mei", "没每"},
    {"mi", "迷密"},
    {"mian", "面"},
    {"miao", "秒"},
    {"ming", "命"},
    {"mo", "默没"},
    {"nei", "内"},
    {"neng", "能"},
    {"ni", "你"},
    {"pan", "盘"},
    {"pu", "普"},
    {"qi", "启"},
    {"qie", "切"},
    {"qu", "去"},
    {"quan", "权"},
    {"ren", "人任认"},
    {"shan", "删"},
    {"sheng", "剩"},
    {"shi", "是试"},
    {"shu", "数输"},
    {"suan", "算"},
    {"tian", "天"},
    {"tiao", "跳"},
    {"tong", "通统捅"},
    {"tui", "退"},
    {"wang", "网"},
    {"wen", "文"},
    {"wu", "务"},
    {"xi", "系"},
    {"xia", "下"},
    {"xian", "先现限"},
    {"xiang", "箱"},
    {"xie", "写"},
    {"xin", "信心新"},
    {"yan", "言"},
    {"yao", "要"},
    {"yi", "已"},
    {"ying", "英"},
    {"yong", "用"},
    {"you", "有由"},
    {"yu", "语"},
    {"yuan", "员"},
    {"zai", "在"},
    {"zhe", "这"},
    {"zhi", "只址"},
    {"zhong", "中重"},
    {"zhuo", "桌"},
    {"zi", "字"},
    {0, 0}
};

/* 查音节，没有就回 0。syl 是小写字母串 */
const char *ime_lookup(const char *syl) {
    for (int i = 0; ime_tab[i].syl; i++) {
        const char *a = ime_tab[i].syl, *b = syl;
        while (*a && *a == *b) { a++; b++; }
        if (*a == 0 && *b == 0) return ime_tab[i].cands;
    }
    return 0;
}

/* ---- v1.11 词组：整串拼音（如 nihao）对整个词 ----
 * 每条词两个字（UTF-8 共 6 字节），用字全部在字库里。 */
typedef struct { const char *syls; const char *word; } ime_phrase_t;

static const ime_phrase_t ime_phrases[] = {
    {"nihao", "你好"},
    {"mini", "迷你"},
    {"xitong", "系统"},
    {"wangluo", "网络"},
    {"zhuomian", "桌面"},
    {"zhongwen", "中文"},
    {"kaiji", "开机"},
    {"guanji", "关机"},
    {"cunpan", "存盘"},
    {"xiezi", "写字"},
    {"haode", "好的"},
    {"keyi", "可以"},
    {"tongxin", "通信"},
    {"huihua", "绘画"},
    {"suanfa", "算法"},
    {"quanxian", "权限"},
    {"mingling", "命令"},
    {"yonghu", "用户"},
    {"wenjian", "文件"},
    {"mima", "密码"},
    {"qidong", "启动"},
    {"neicun", "内存"},
    {"chongqi", "重启"},
    {"guanbi", "关闭"},
    {"dakai", "打开"},
    {"shuru", "输入"},
    {"daoru", "导入"},
    {"daochu", "导出"},
    {"renwu", "任务"},
    {"meiyou", "没有"},
    {"xianzai", "现在"},
    {"yiqie", "一切"},
    {"quanbu", "全部"},
    {"bufen", "部分"},
    {"tuichu", "退出"},
    {"chongxin", "重新"},
    {"duicuo", "对错"},
    {"haokan", "好看"},
    {"keyong", "可用"},
    {0, 0}
};

/* 查词组：整串字母完全对上才命中，没有就回 0 */
const char *ime_phrase_lookup(const char *syls) {
    for (int i = 0; ime_phrases[i].syls; i++) {
        const char *a = ime_phrases[i].syls, *b = syls;
        while (*a && *a == *b) { a++; b++; }
        if (*a == 0 && *b == 0) return ime_phrases[i].word;
    }
    return 0;
}
