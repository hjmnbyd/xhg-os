# 火狐本体移植依赖清单（M1，夜战 2026-12-07 16:40 班）

目标：官方 Firefox 115.9.1esr linux-x86_64 二进制包（80.5MB tar.bz2，解包约 250MB+）
在 XHG OS 上真实运行：能开网页、截图为证、回归全绿。

## 总路线（Path A：官方二进制 + 宿主同源 GTK 栈）

不重编火狐。官方 firefox-bin 是 glibc 动态 ELF；XHG OS 兼容层的 glibc 恰为 2.39
（与沙箱宿主 Ubuntu 24.04 同版本），GTK 栈直接从宿主拷 .so 原样落盘，符号版本
完全一致，避免从源码重编 GTK 全家桶（pango/cairo/harfbuzz/fribidi/atk/…）。

渲染后端：**GDK broadway**（GTK3 自带，纯 HTTP+canvas，不需要 X server）。
broadwayd 跑在 XHG OS 上，GTK 应用连它；火狐 UI 经 broadwayd 以 HTML5 输出。
宿主侧经 QEMU slirp hostfwd 用浏览器直看 = 真火狐引擎渲染真网页。
备选：X11 后端无 server 不可行；Wayland 需合成器不可行；fbdev 后端 GTK3 已删。

## 依赖三档

### ① 已在 XHG OS 镜像（v1.72 动态 glibc 班底）
- ld-linux-x86-64.so.2、libc.so.6、libm.so.6、libpthread.so.0、libdl.so.2、librt.so.1（glibc 2.39）
- libgcc_s.so.1
- **缺 libstdc++.so.6**（firefox-bin / libxul 需要）→ 待补

### ② 从宿主 Ubuntu 24.04 拷贝落盘（与 glibc 2.39 同源，符号版本一致）
GTK 核心：libgtk-3.so.0 libgdk-3.so.0 libgdk_pixbuf libpango libpangocairo
  libpangoft2 libharfbuzz libgraphite2 libcairo libcairo-gobject libpixman
  libfribidi libthai libdatrie libatk-1.0 libatk-bridge libatspi
X11 族（libgtk-3 的 DT_NEEDED，broadway 模式只加载不连接）：libX11 libxcb
  libxcb-* libXau libXdmcp libXext libXrender libXrandr libXi libXcursor
  libXfixes libXcomposite libXdamage libXinerama libxkbcommon libxkbcommon-x11
基础族：libz libpng16 libjpeg libbrotlidec libbrotlicommon libbz2 liblzma
  libexpat libffi libpcre2-8 libmount libblkid libselinux(?) libdbus-1
  libepoxy libGL/dispatch(?) libmd libsha(?)
精确清单以 ldd firefox-bin + ldd libxul.so 递归结果为准（tarball 到货后回填）。

### ③ Mozilla 自带（tarball 内，无需另配）
libxul.so（~190MB）、libnss3/libnspr4/libssl3/libsmime3/libmozsqlite3、
libmozgtk.so（GTK 符号转发桩）、liblgpllibs.so、libmozavcodec/util 等。

## 四堵墙（按拆除顺序）

1. **落盘墙**：libxul 190MB ≫ MFS 单文件 3MB 上限、disk2 40MB 也不够。
   → 新增 disk3（1GB）+ 内核 ata3 通道，火狐整包按裸扇区存；libtab 按文件名
   认领扩展到 disk3。M4 里程碑 = 大文件落盘读回一致。
2. **内存墙**：火狐启动 RSS 300MB+ ≫ 用户区 52MB。
   → VM 提到 -m 1G~2G（QEMU 无压力），用户区 52MB→512MB+ 的内核手术：
   UPT 扩容、KASLR 窗口协调、fork 副本、brk/栈/mmap 全链重排。M5。
3. **syscall 墙**：GTK/GLib 启动路径的缺口逐个补（373 号全覆盖底子+实测驱动）。
4. **服务墙**：DBus 总线缺失（firefox 可降级）、pango 字体配置、
   gdk-pixbuf loaders 缓存、XDG 目录约定——按报错逐个喂。

## 里程碑（每步推 wip 分支）

- [x] M0 备料：完整 tarball 下载+校验（日班 9.9MB 截断件已作废重下）
- [ ] M1 本清单回填：ldd 递归精确依赖表
- [x] M2 首库编译过：GLib 2.78.4 musl 编译+安装通过（2026-12-07 夜战，
      libglib 5.4MB/libgio/libgobject/libgmodule/libgthread 落 /tmp/ffx/sys，
      gdbus 冒烟可跑；配方 ff_port/build-glib.sh；widget 平台适配层地基，
      与 Path A 的"拷宿主 .so"并行不冲突）
- [ ] M3 GTK 栈落盘：宿主 .so 清点+disk3 布局+libtab 扩展
- [ ] M4 大文件落盘读回：libxul 级别文件经 ata3 读写一致
- [ ] M5 用户区扩容手术：52MB→512MB+，-m 1G 实测
- [ ] M6 firefox-bin 启动到报错点推进循环（strace 打点+补 syscall）
- [ ] M7 broadway 渲染出火狐窗口；开网页；截图为证；回归全绿 → 按授权发布

## 进度日志

- 2026-12-07 16:40 夜战开工。日班备料 firefox.tar.bz2 实为 9.9MB 截断损坏件
  （bzip2 中途断流），完整包 80521869 字节重下中（约 27KB/s，~45 分钟）。
- 工具链补齐：meson 1.12.1 + ninja 1.13.2（pip，wheel 备份 aptcache/pip/）、
  pkgconf 2.1.0（源码自建 /root/workspace/.local/pkgconf，pkg-config 别名）。
- musl 动态装载器已注册 /lib/ld-musl-x86_64.so.1 → musl 动态程序宿主可跑。
- libffi 3.4.6、pcre2 10.42 musl 静态编译装 /tmp/ffx/sys（GLib 依赖就位）。
  坑：musl 不带 linux UAPI 头，limits/types/asm 已补进 musl include。
