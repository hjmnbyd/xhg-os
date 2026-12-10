# -*- coding: utf-8 -*-
# 生成「人话 -> XHG OS 命令」训练语料（字符级）
import random, os
random.seed(20261203)

OUT = os.path.join(os.path.dirname(__file__), "corpus.txt")
VAL = os.path.join(os.path.dirname(__file__), "corpus_val.txt")

def files(n=6):
    return ["a.txt","note.txt","todo.txt","xhg.txt","game.sav","readme.md"][:n]

def sites():
    return ["example.com","xhg.os","news.cn","baidu.com"]

def ips():
    return ["10.0.2.2","10.0.2.15","192.168.1.1"]

pairs = []  # (phrase, cmd)

def add(phs, cmd):
    for p in phs:
        pairs.append((p, cmd))

# ---- 无参数命令 ----
add(["看看有什么文件","列出文件","当前目录有什么","ls一下","看看文件","列一下目录","这里都有啥文件"], "ls")
add(["帮助","有什么命令","怎么用","看看帮助","help一下","教我怎么用","命令大全"], "help")
add(["清屏","屏幕太乱了","擦一下屏幕","清空屏幕","屏幕花了我擦一下"], "clear")
add(["开机多久了","运行多久了","开机多长时间","uptime","系统跑了多久"], "uptime")
add(["心跳多少了","ticks","心跳数是多少","数数心跳"], "ticks")
add(["看看任务","有哪些任务","任务列表","现在跑着什么任务","tasks一下"], "tasks")
add(["内存情况","看看内存","内存还剩多少","mem一下","内存够用吗"], "mem")
add(["我是谁","当前用户是谁","whoami","我现在是什么身份"], "whoami")
add(["说中文","换成中文","切到中文","用中文"], "lang cn")
add(["说英文","换成英文","切到英文","用英文"], "lang en")
add(["打开桌面","进桌面","desktop","看看桌面"], "desktop")
add(["打开拼音输入","我要打中文","拼音输入法","开拼音"], "py")
add(["放个动画","看看动画","art一下","来个动画"], "art")
add(["网络状态","看看网络","net一下","网络怎么样了"], "net")
add(["自动获取网络","dhcp一下","分配个ip","要个新地址"], "dhcp")
add(["看看磁盘文件","第二块盘有什么","mls","磁盘上都有啥"], "mls")
add(["退出登录","退回去","exit","不玩了退出"], "exit")
add(["看看环境变量","env一下","有哪些环境变量"], "env")
add(["当网站","开网站服务","serve一下","把网页服务开起来"], "serve")
add(["看看收件箱","recv","有信吗","收一下消息"], "recv")
add(["看看版本信息","pwinfo","密码规则是什么","pwinfo一下"], "pwinfo")

# ---- 带参数命令 ----
for f in files():
    add([f"看看{f}的内容", f"读一下{f}", f"打开{f}", f"显示{f}", f"{f}里写了啥"], f"read {f}")
    add([f"删掉{f}", f"删除{f}", f"把{f}删了", f"不要{f}了"], f"del {f}")
for f in files():
    n = random.randint(3, 12)
    content = "".join(random.choice("你好世界密码测试学习加油呀") for _ in range(n))
    add([f"写个文件叫{f}内容是{content}", f"把{content}写进{f}", f"新建{f}写上{content}"], f"write {f} {content}")
for s in sites():
    add([f"打开{s}", f"上{s}看看", f"访问{s}", f"浏览{s}", f"网页{s}"], f"web {s}")
for ip in ips():
    add([f"ping一下{ip}", f"测试{ip}通不通", f"连{ip}试试"], f"ping {ip}")
for w in ["你好呀","今天真开心","XHG大法好","测试一下"]:
    add([f"说{w}", f"打印{w}", f"输出{w}", f"喊一句{w}"], f"echo {w}")
add(["切到系统服务身份","登录核心服务","su 1000","要核心服务权限","升到uid 1000"], "su 1000")
add(["切到调试身份","su 2000","要调试权限","升到uid 2000"], "su 2000")
add(["变成root","su","要最高权限","切到管理员"], "su")
add(["问问AI你好", "ai 你好", "问一下AI你是谁", "让AI自我介绍"], "ai hello")
add(["问AI今天天气", "ai 今天天气怎么样", "让AI说说天气"], "ai 今天天气怎么样")

random.shuffle(pairs)
n_val = max(1, len(pairs)//10)
val, train = pairs[:n_val], pairs[n_val:]

def dump(path, data, repeat):
    with open(path, "w", encoding="utf-8") as f:
        for r in range(repeat):
            for p, c in data:
                f.write(f"问：{p}\n答：{c}\n")

dump(OUT, train, 3)
dump(VAL, val, 1)
print(f"train pairs={len(train)} val pairs={len(val)}")
tb = os.path.getsize(OUT)
print(f"corpus bytes={tb}")
