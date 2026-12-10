#!/usr/bin/env python3
"""生成 kernel/ime.c：音节 -> 候选字（UTF-8）。
候选字必须全部来自字库（font_cn.c），脚本里做覆盖断言。"""
import re

# 手工调过顺序的拼音表（无声调）：常用字在前，别名（多音字/标点）附后
TABLE = [
    ("ben", "本"), ("bian", "变"), ("biao", "表"), ("bu", "不"),
    ("chong", "重"), ("cun", "存"), ("cuo", "错"),
    ("dao", "到道"), ("de", "的"), ("deng", "登"), ("di", "地第"),
    ("diao", "掉"), ("dong", "动"), ("dou", "、，"), ("du", "读"),
    ("dui", "对"), ("er", "二"), ("fa", "法"), ("fen", "分"),
    ("fh", "；"), ("fu", "复"), ("gai", "改"), ("ge", "个"), ("gong", "共"),
    ("gou", "够"), ("guan", "管"), ("hai", "还"), ("hao", "好号"),
    ("he", "核"), ("hou", "后"), ("hu", "户"), ("hua", "画"),
    ("huan", "换还"), ("hui", "回恢"), ("ji", "机记"), ("jian", "件"),
    ("jie", "节"), ("jing", "经"), ("jiu", "就旧"), ("ju", "（）"), ("jh", "："),
    ("kai", "开"), ("kan", "看"), ("kong", "空"), ("kuai", "块"),
    ("lai", "来"), ("le", "了"), ("li", "理"), ("liao", "聊了"),
    ("ling", "令"), ("lu", "路"), ("luo", "络"), ("ma", "码"),
    ("man", "满"), ("mei", "没每"), ("mi", "迷密"), ("mian", "面"),
    ("miao", "秒"), ("ming", "命"), ("mo", "默没"), ("nei", "内"),
    ("neng", "能"), ("ni", "你"), ("pan", "盘"), ("pu", "普"),
    ("qi", "启"), ("qie", "切"), ("qu", "去"), ("quan", "权"),
    ("ren", "人任认"), ("shan", "删"), ("sheng", "剩"), ("shi", "是试"),
    ("shu", "数输"), ("suan", "算"), ("tian", "天"), ("tiao", "跳"),
    ("tong", "通统捅"), ("tui", "退"), ("wang", "网"), ("wen", "文"),
    ("wu", "务"), ("xi", "系"), ("xia", "下"), ("xian", "先现限"),
    ("xiang", "箱"), ("xie", "写"), ("xin", "信心新"), ("yan", "言"),
    ("yao", "要"), ("yi", "已"), ("ying", "英"), ("yong", "用"),
    ("you", "有由"), ("yu", "语"), ("yuan", "员"), ("zai", "在"),
    ("zhe", "这"), ("zhi", "只址"), ("zhong", "中重"), ("zhuo", "桌"),
    ("zi", "字"),
]

def font_hanzi():
    src = open('kernel/font_cn.c', encoding='utf-8').read()
    # 只取每个条目开头的码点 {0x4E0B, {...，别把点阵字节混进来
    cps = [int(m, 16) for m in re.findall(r'\{0x([0-9A-Fa-f]+),\s*\{', src)]
    return set(chr(c) for c in cps
               if (0x4e00 <= c <= 0x9fff) or (chr(c) in '，。：；！？（）、「」'))

def main():
    have = font_hanzi()
    used = set()
    for syl, cands in TABLE:
        assert len(cands) <= 8, '候选超 8: %s' % syl
        for ch in cands:
            assert ch in have, '字不在字库: %s (%s)' % (ch, syl)
            used.add(ch)
    missing = have - used
    assert not missing, '字库有字没进拼音表: %s' % ''.join(sorted(missing))
    assert len(used) == len(have), '有字重复覆盖检查异常'

    lines = []
    lines.append('/* v1.9 拼音输入：音节 -> 候选字（UTF-8，每字 3 字节）。')
    lines.append(' * 由 .tmp/gen_ime.py 生成，候选字全部在字库里，勿手改。 */')
    lines.append('#include "kernel.h"')
    lines.append('')
    lines.append('typedef struct { const char *syl; const char *cands; } ime_item_t;')
    lines.append('')
    lines.append('static const ime_item_t ime_tab[] = {')
    for syl, cands in TABLE:
        lines.append('    {"%s", "%s"},' % (syl, cands))
    lines.append('    {0, 0}')
    lines.append('};')
    lines.append('')
    lines.append('/* 查音节，没有就回 0。syl 是小写字母串 */')
    lines.append('const char *ime_lookup(const char *syl) {')
    lines.append('    for (int i = 0; ime_tab[i].syl; i++) {')
    lines.append('        const char *a = ime_tab[i].syl, *b = syl;')
    lines.append('        while (*a && *a == *b) { a++; b++; }')
    lines.append('        if (*a == 0 && *b == 0) return ime_tab[i].cands;')
    lines.append('    }')
    lines.append('    return 0;')
    lines.append('}')
    open('kernel/ime.c', 'w', encoding='utf-8').write('\n'.join(lines) + '\n')
    print('ime.c 生成：音节 %d 个，覆盖汉字 %d 个' % (len(TABLE), len(used)))

if __name__ == '__main__':
    main()
