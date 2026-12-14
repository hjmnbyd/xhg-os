/* ============================================================
 * x11shim.c — XHG OS 的 Xlib 行为 shim（M6b 核心）
 *
 * 打法（2026-12-08 五号班）：disk3 自带真 libX11 全家，符号面
 * 完整（全库合并后 X 符号零缺口），但没有 X server——真 libX11
 * 的 XOpenDisplay 必死在 socket 连接上。所以不做符号桩，做行为
 * shim：顶替 libX11 等十三件套，把 GTK/firefox 的 X11 调用落到
 * /dev/fb0 帧缓冲（v1.76 links 图形版同一条路）。
 *
 * 结构体兼容：直接 include 真 Xlib.h/Xlibint.h，Display/Screen/
 * GC/XImage 全用真布局，gdk 的宏直读字段不会翻车。
 * 事件：合成 Expose（map 后 GTK 才肯画）；display fd 用一根永不
 * 有数据的管道，poll 挂上去等于空闲休眠。
 * 绘图：XPutImage/XCopyArea/XFillRectangle 直接裁剪写 fb；
 * XRender/XShm/XRandr/Xinerama/XFixes/XDamage/XShape/XInput2
 * 一律报「扩展不存在」，让 GTK/cairo 走无加速回退路径。
 * ============================================================ */
#include <X11/Xlib.h>
#include <X11/Xlibint.h>
#include <X11/Xutil.h>
#include <X11/Xresource.h>
#include <X11/Xatom.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/ioctl.h>

/* ---------------- fb 状态 ---------------- */
static int fbfd = -1;
static unsigned char *fb = NULL;
static int fbw = 0, fbh = 0, fbpitch = 0;
static int evpipe[2] = { -1, -1 };

/* ---------------- 窗口表 ---------------- */
#define MAXWIN 256
struct win {
    int used;
    Window id;
    int x, y, w, h;
    int mapped;
    long evmask;
    unsigned long bg_pixel;
    Visual *visual;
    Colormap cmap;
};
static struct win wins[MAXWIN];
static Window next_win_id = 2;          /* 1 = root */
static Window next_pixmap_id = 0x1000000;
static Window next_cursor_id = 0x2000000;
static Window next_colormap_id = 0x3000000;

static struct win *win_get(Window id) {
    for (int i = 0; i < MAXWIN; i++)
        if (wins[i].used && wins[i].id == id) return &wins[i];
    return 0;
}
static struct win *win_alloc(Window id) {
    for (int i = 0; i < MAXWIN; i++)
        if (!wins[i].used) { memset(&wins[i], 0, sizeof(wins[i])); wins[i].used = 1; wins[i].id = id; return &wins[i]; }
    return 0;
}

/* ---------------- 原子表 ---------------- */
#define MAXATOM 512
struct atom_ent { int used; Atom id; char name[96]; };
static struct atom_ent atoms[MAXATOM];
static Atom next_atom_id = 1;

/* ---------------- 窗口属性 ---------------- */
#define MAXPROP 128
struct prop_ent {
    int used; Window win; Atom name; Atom type; int format;
    unsigned char data[1024]; unsigned long nelts;
};
static struct prop_ent props[MAXPROP];

/* ---------------- 事件队列 ---------------- */
#define EVQ 64
static XEvent evq[EVQ];
static int evq_head = 0, evq_len = 0;
static void ev_push(const XEvent *e) {
    if (evq_len >= EVQ) return;                 /* 队满丢弃（首灯阶段够用） */
    evq[(evq_head + evq_len) % EVQ] = *e;
    evq_len++;
}
static int ev_pop(XEvent *e) {
    if (!evq_len) return 0;
    *e = evq[evq_head];
    evq_head = (evq_head + 1) % EVQ;
    evq_len--;
    return 1;
}

/* ---------------- Display 单例 ---------------- */
static struct _XDisplay the_dpy;
static Screen the_screen;
static Visual the_visual;
static XPixmapFormatValues the_formats[2];
static struct _XGC root_gc;
static Display *dpy_inst = NULL;
static int threads_inited = 0;

static pthread_mutex_t shim_glock = PTHREAD_MUTEX_INITIALIZER;
static void shim_lock(void *p) { (void)p; pthread_mutex_lock(&shim_glock); }
static void shim_unlock(void *p) { (void)p; pthread_mutex_unlock(&shim_glock); }

/* 数据符号（真 libX11 导出的线程锁钩子，firefox 引用；类型须与 Xlibint.h 一致） */
void (*_XLockMutex_fn)(LockInfoPtr) = 0;
void (*_XUnlockMutex_fn)(LockInfoPtr) = 0;
LockInfoPtr _Xglobal_lock = 0;
/* libxcb 的扩展记账对象（只求符号在，布局 = xcb_extension_t） */
typedef struct { const char *name; int major_version; } xhg_xcb_extension_t;
const xhg_xcb_extension_t xcb_shm_id = { "SHM", 1 };

static Status shim_xerror(Display *d, XErrorEvent *e) { (void)d; (void)e; return 0; }

static void fb_fill_rect(int x, int y, int w, int h, unsigned long pixel) {
    if (!fb) return;
    int x1 = x < 0 ? 0 : x, y1 = y < 0 ? 0 : y;
    int x2 = x + w > fbw ? fbw : x + w, y2 = y + h > fbh ? fbh : y + h;
    unsigned int px = (unsigned int)pixel;
    for (int yy = y1; yy < y2; yy++) {
        unsigned int *row = (unsigned int *)(fb + (long)yy * fbpitch);
        for (int xx = x1; xx < x2; xx++) row[xx] = px;
    }
}

static void fb_blit(int dx, int dy, int w, int h, const unsigned char *src, int src_pitch, int sbpp) {
    if (!fb || !src) return;
    for (int j = 0; j < h; j++) {
        int ty = dy + j;
        if (ty < 0 || ty >= fbh) continue;
        unsigned int *dst = (unsigned int *)(fb + (long)ty * fbpitch + (long)dx * 4);
        const unsigned char *s = src + (long)j * src_pitch;
        for (int i = 0; i < w; i++) {
            int tx = dx + i;
            if (tx < 0 || tx >= fbw) continue;
            unsigned int px;
            if (sbpp == 32) px = ((const unsigned int *)s)[i];
            else px = ((s[i * 3]) << 16) | (s[i * 3 + 1] << 8) | s[i * 3 + 2];  /* 24bpp BGR */
            dst[tx] = px;
        }
    }
}

/* ---------------- XImage 内部函数 ---------------- */
static int shim_ximg_destroy(XImage *img) { if (img) { free(img->data); free(img); } return 1; }
static unsigned long shim_ximg_get(XImage *img, int x, int y) {
    if (!img || !img->data || x < 0 || y < 0 || x >= img->width || y >= img->height) return 0;
    return ((unsigned int *)((unsigned char *)img->data + (long)y * img->bytes_per_line))[x];
}
static int shim_ximg_put(XImage *img, int x, int y, unsigned long px) {
    if (!img || !img->data || x < 0 || y < 0 || x >= img->width || y >= img->height) return 0;
    ((unsigned int *)((unsigned char *)img->data + (long)y * img->bytes_per_line))[x] = (unsigned int)px;
    return 1;
}
static XImage *shim_ximg_sub(XImage *img, int x, int y, unsigned int w, unsigned int h) {
    (void)x; (void)y;
    if (!img) return 0;
    return XCreateImage(&the_dpy, the_screen.root_visual, img->depth, ZPixmap, 0,
                        NULL, w, h, 32, 0);
}
static int shim_ximg_add(XImage *img, long v) { (void)img; (void)v; return 0; }

int _XInitImageFuncPtrs(XImage *img) {
    if (!img) return 0;
    img->f.destroy_image = shim_ximg_destroy;
    img->f.get_pixel = shim_ximg_get;
    img->f.put_pixel = shim_ximg_put;
    img->f.sub_image = shim_ximg_sub;
    img->f.add_pixel = shim_ximg_add;
    img->f.create_image = 0;
    return 1;
}

/* ---------------- 核心：开显示 ---------------- */
Display *XOpenDisplay(const char *name) {
    if (dpy_inst) return dpy_inst;
    if (fbfd < 0) {
        fbfd = open("/dev/fb0", O_RDWR);
        if (fbfd < 0) return NULL;
        struct { unsigned int v[40]; } vs;   /* fb_var_screeninfo 口径见内核 0x4600 */
        memset(&vs, 0, sizeof(vs));
        if (ioctl(fbfd, 0x4600, &vs) != 0) { close(fbfd); fbfd = -1; return NULL; }
        unsigned int *v = (unsigned int *)&vs;
        int w = v[0], h = v[1], bpp = v[6];
        struct { unsigned char id[16]; unsigned long long smem_start; unsigned int smem_len;
                 unsigned int type, type_aux, visual;
                 unsigned short xpanstep, ypanstep, ywrapstep;
                 unsigned int line_length; unsigned long long mmio_start;
                 unsigned int mmio_len, accel; unsigned short caps, rsv[2]; } fs;
        memset(&fs, 0, sizeof(fs));
        if (ioctl(fbfd, 0x4602, &fs) != 0) { close(fbfd); fbfd = -1; return NULL; }
        fbw = w; fbh = h; fbpitch = fs.line_length;
        if (!fbpitch) fbpitch = w * 4;
        (void)bpp;
        void *m = mmap(NULL, (long)fbpitch * fbh, PROT_READ | PROT_WRITE, MAP_SHARED, fbfd, 0);
        if (m == MAP_FAILED) { close(fbfd); fbfd = -1; return NULL; }
        fb = (unsigned char *)m;
        if (pipe(evpipe) != 0) { evpipe[0] = evpipe[1] = -1; }
        fcntl(evpipe[0], F_SETFL, O_NONBLOCK);
    }
    memset(&the_dpy, 0, sizeof(the_dpy));
    the_dpy.ext_data = 0;
    the_dpy.fd = evpipe[0] >= 0 ? evpipe[0] : fbfd;
    the_dpy.proto_major_version = 11;
    the_dpy.proto_minor_version = 0;
    the_dpy.vendor = (char *)"XHG OS X Shim 1.0";
    the_dpy.resource_base = 0;
    the_dpy.resource_mask = 0x1FFFFF;
    the_dpy.resource_id = 0x200000;
    the_dpy.resource_shift = 0;
    the_dpy.resource_alloc = 0;
    the_dpy.byte_order = LSBFirst;
    the_dpy.bitmap_unit = 32;
    the_dpy.bitmap_pad = 32;
    the_dpy.bitmap_bit_order = LSBFirst;
    the_dpy.nformats = 2;
    the_formats[0].depth = 24; the_formats[0].bits_per_pixel = 32; the_formats[0].scanline_pad = 32;
    the_formats[1].depth = 32; the_formats[1].bits_per_pixel = 32; the_formats[1].scanline_pad = 32;
    the_dpy.pixmap_format = (ScreenFormat *)the_formats;
    the_dpy.vnumber = 11;
    the_dpy.release = 115;
    the_dpy.head = the_dpy.tail = 0;
    the_dpy.qlen = 0;
    the_dpy.last_request_read = 0;
    the_dpy.request = 0;
    the_dpy.last_req = (char *)the_dpy.scratch_buffer;
    the_dpy.buffer = the_dpy.bufptr = the_dpy.bufmax = 0;
    the_dpy.max_request_size = 262144;
    the_dpy.db = 0;
    the_dpy.synchandler = 0;
    the_dpy.display_name = (char *)(name && *name ? name : ":0");
    the_dpy.default_screen = 0;
    the_dpy.nscreens = 1;
    the_dpy.screens = &the_screen;
    the_dpy.motion_buffer = 0;
    the_dpy.flags = 0;
    the_dpy.min_keycode = 8;
    the_dpy.max_keycode = 255;
    the_dpy.keysyms = 0;
    the_dpy.modifiermap = 0;
    the_dpy.keysyms_per_keycode = 1;
    the_dpy.xdefaults = 0;

    memset(&the_visual, 0, sizeof(the_visual));
    the_visual.visualid = 0x21;
    the_visual.class = TrueColor;
    the_visual.red_mask = 0xFF0000;
    the_visual.green_mask = 0xFF00;
    the_visual.blue_mask = 0xFF;
    the_visual.bits_per_rgb = 8;
    the_visual.map_entries = 256;

    memset(&the_screen, 0, sizeof(the_screen));
    the_screen.ext_data = 0;
    the_screen.display = &the_dpy;
    the_screen.root = 1;
    the_screen.width = fbw;
    the_screen.height = fbh;
    the_screen.mwidth = fbw * 254 / 960;
    the_screen.mheight = fbh * 254 / 960;
    the_screen.ndepths = 1;
    the_screen.root_depth = 24;
    the_screen.root_visual = &the_visual;
    the_screen.cmap = 0x3000000;
    the_screen.white_pixel = 0xFFFFFF;
    the_screen.black_pixel = 0;
    the_screen.max_maps = 1;
    the_screen.min_maps = 1;
    the_screen.backing_store = NotUseful;
    the_screen.save_unders = 0;
    the_screen.root_input_mask = 0;

    memset(&root_gc, 0, sizeof(root_gc));
    root_gc.gid = 0x4000000;
    root_gc.values.function = GXcopy;
    root_gc.values.foreground = 0;
    root_gc.values.background = 0xFFFFFF;
    root_gc.values.plane_mask = ~0UL;

    if (!wins[0].used) {
        struct win *r = win_alloc(1);
        r->w = fbw; r->h = fbh; r->mapped = 1;
        r->bg_pixel = 0;
    }
    dpy_inst = &the_dpy;
    return dpy_inst;
}

int XCloseDisplay(Display *d) { (void)d; return 0; }
int XConnectionNumber(Display *d) { return d->fd; }
char *XDisplayName(const char *name) { return (char *)(name && *name ? name : ":0"); }
int XInitThreads(void) {
    threads_inited = 1;
    _XLockMutex_fn = (void (*)(LockInfoPtr))shim_lock;
    _XUnlockMutex_fn = (void (*)(LockInfoPtr))shim_unlock;
    return 1;
}
void XCloseDisplayOM(void) {}

/* ---------------- screen 快捷函数 ---------------- */
int XDefaultScreen(Display *d) { (void)d; return 0; }
int XScreenCount(Display *d) { (void)d; return 1; }
Screen *XScreenOfDisplay(Display *d, int scr) { (void)d; (void)scr; return &the_screen; }
Screen *XDefaultScreenOfDisplay(Display *d) { (void)d; return &the_screen; }
Visual *XDefaultVisual(Display *d, int scr) { (void)d; (void)scr; return &the_visual; }
int XDefaultDepth(Display *d, int scr) { (void)d; (void)scr; return 24; }
int XDefaultDepthOfScreen(Screen *s) { return s->root_depth; }
Colormap XDefaultColormap(Display *d, int scr) { (void)d; (void)scr; return the_screen.cmap; }
Window XDefaultRootWindow(Display *d) { (void)d; return 1; }
Window XRootWindow(Display *d, int scr) { (void)d; (void)scr; return 1; }
Window XRootWindowOfScreen(Screen *s) { return s->root; }
Visual *XDefaultVisualOfScreen(Screen *s) { return s->root_visual; }
GC XDefaultGC(Display *d, int scr) { (void)d; (void)scr; return (GC)&root_gc; }
unsigned long XWhitePixel(Display *d, int scr) { (void)d; (void)scr; return 0xFFFFFF; }
unsigned long XBlackPixel(Display *d, int scr) { (void)d; (void)scr; return 0; }
int XDisplayWidth(Display *d, int scr) { (void)d; (void)scr; return fbw; }
int XDisplayHeight(Display *d, int scr) { (void)d; (void)scr; return fbh; }
int XDisplayWidthMM(Display *d, int scr) { (void)d; (void)scr; return fbw * 254 / 960; }
int XDisplayHeightMM(Display *d, int scr) { (void)d; (void)scr; return fbh * 254 / 960; }
int XDisplayCells(Display *d, int scr) { (void)d; (void)scr; return 256; }
int XDisplayPlanes(Display *d, int scr) { (void)d; (void)scr; return 24; }
int XWidthOfScreen(Screen *s) { return s->width; }
int XHeightOfScreen(Screen *s) { return s->height; }
int XWidthMMOfScreen(Screen *s) { return s->mwidth; }
int XHeightMMOfScreen(Screen *s) { return s->mheight; }
Display *XDisplayOfScreen(Screen *s) { return s->display; }
Colormap XDefaultColormapOfScreen(Screen *s) { return s->cmap; }

/* ---------------- 窗口 ---------------- */
Window XCreateSimpleWindow(Display *d, Window parent, int x, int y, unsigned int w, unsigned int h,
                           unsigned int bw, unsigned long border, unsigned long bg) {
    (void)d; (void)parent; (void)bw; (void)border;
    Window id = next_win_id++;
    struct win *wn = win_alloc(id);
    if (!wn) return 0;
    wn->x = x; wn->y = y; wn->w = w ? (int)w : 1; wn->h = h ? (int)h : 1;
    wn->bg_pixel = bg;
    wn->visual = &the_visual;
    wn->cmap = the_screen.cmap;
    return id;
}

Window XCreateWindow(Display *d, Window parent, int x, int y, unsigned int w, unsigned int h,
                     unsigned int bw, int depth, unsigned int class, Visual *visual,
                     unsigned long valuemask, XSetWindowAttributes *attr) {
    (void)d; (void)parent; (void)bw; (void)class;
    Window id = next_win_id++;
    struct win *wn = win_alloc(id);
    if (!wn) return 0;
    wn->x = x; wn->y = y; wn->w = w ? (int)w : 1; wn->h = h ? (int)h : 1;
    wn->visual = (visual && visual != CopyFromParent) ? visual : &the_visual;
    wn->cmap = (attr && (valuemask & CWColormap)) ? attr->colormap : the_screen.cmap;
    if (attr && (valuemask & CWBackPixel)) wn->bg_pixel = attr->background_pixel;
    if (attr && (valuemask & CWEventMask)) wn->evmask = attr->event_mask;
    (void)depth;
    return id;
}

int XDestroyWindow(Display *d, Window w) { (void)d; struct win *wn = win_get(w); if (wn) wn->used = 0; return 1; }
int XMapWindow(Display *d, Window w) {
    (void)d;
    struct win *wn = win_get(w);
    if (wn && !wn->mapped) {
        wn->mapped = 1;
        /* 合成 Expose：GTK 等 expose 才肯画第一笔 */
        XEvent e;
        memset(&e, 0, sizeof(e));
        e.xexpose.type = Expose;
        e.xexpose.display = dpy_inst;
        e.xexpose.window = w;
        e.xexpose.x = 0; e.xexpose.y = 0;
        e.xexpose.width = wn->w; e.xexpose.height = wn->h;
        e.xexpose.count = 0;
        ev_push(&e);
        fb_fill_rect(wn->x, wn->y, wn->w, wn->h, wn->bg_pixel);
    }
    return 1;
}
int XMapRaised(Display *d, Window w) { return XMapWindow(d, w); }
int XMapSubwindows(Display *d, Window w) { (void)d; (void)w; return 1; }
int XUnmapWindow(Display *d, Window w) { (void)d; struct win *wn = win_get(w); if (wn) wn->mapped = 0; return 1; }
int XMoveWindow(Display *d, Window w, int x, int y) { (void)d; struct win *wn = win_get(w); if (wn) { wn->x = x; wn->y = y; } return 1; }
int XResizeWindow(Display *d, Window w, unsigned int wi, unsigned int h) {
    (void)d; struct win *wn = win_get(w); if (wn) { wn->w = wi; wn->h = h; } return 1;
}
int XMoveResizeWindow(Display *d, Window w, int x, int y, unsigned int wi, unsigned int h) {
    (void)d; struct win *wn = win_get(w); if (wn) { wn->x = x; wn->y = y; wn->w = wi; wn->h = h; } return 1;
}
int XReparentWindow(Display *d, Window w, Window p, int x, int y) { (void)d; (void)w; (void)p; (void)x; (void)y; return 1; }
int XRaiseWindow(Display *d, Window w) { (void)d; (void)w; return 1; }
int XLowerWindow(Display *d, Window w) { (void)d; (void)w; return 1; }
int XCirculateSubwindows(Display *d, Window w, int m) { (void)d; (void)w; (void)m; return 1; }
int XSetWindowBackground(Display *d, Window w, unsigned long px) { (void)d; struct win *wn = win_get(w); if (wn) wn->bg_pixel = px; return 1; }
int XSetWindowBackgroundPixmap(Display *d, Window w, Pixmap p) { (void)d; (void)w; (void)p; return 1; }
int XSetWindowBorder(Display *d, Window w, unsigned long px) { (void)d; (void)w; (void)px; return 1; }
int XSetWindowBorderPixmap(Display *d, Window w, Pixmap p) { (void)d; (void)w; (void)p; return 1; }
int XSetWindowBorderWidth(Display *d, Window w, unsigned int bw) { (void)d; (void)w; (void)bw; return 1; }
int XClearWindow(Display *d, Window w) {
    (void)d; struct win *wn = win_get(w);
    if (wn) fb_fill_rect(wn->x, wn->y, wn->w, wn->h, wn->bg_pixel);
    return 1;
}
int XClearArea(Display *d, Window w, int x, int y, unsigned int wi, unsigned int h, Bool exposures) {
    (void)d; (void)exposures;
    struct win *wn = win_get(w);
    if (wn) fb_fill_rect(wn->x + x, wn->y + y, wi, h, wn->bg_pixel);
    return 1;
}
int XSelectInput(Display *d, Window w, long mask) { (void)d; struct win *wn = win_get(w); if (wn) wn->evmask = mask; return 1; }

Status XGetGeometry(Display *d, Drawable dr, Window *root, int *x, int *y, unsigned int *w, unsigned int *h, unsigned int *bw, unsigned int *depth) {
    (void)d;
    struct win *wn = win_get(dr);
    if (root) *root = 1;
    if (wn) {
        if (x) *x = wn->x; if (y) *y = wn->y;
        if (w) *w = wn->w; if (h) *h = wn->h;
    } else {
        if (x) *x = 0; if (y) *y = 0;
        if (w) *w = fbw; if (h) *h = fbh;
    }
    if (bw) *bw = 0;
    if (depth) *depth = 24;
    return 1;
}

Status XGetWindowAttributes(Display *d, Window w, XWindowAttributes *a) {
    (void)d;
    struct win *wn = win_get(w);
    if (!a) return 0;
    memset(a, 0, sizeof(*a));
    if (wn) {
        a->x = wn->x; a->y = wn->y; a->width = wn->w; a->height = wn->h;
        a->map_state = wn->mapped ? IsViewable : IsUnmapped;
        a->visual = wn->visual ? wn->visual : &the_visual;
        a->colormap = wn->cmap;
        a->all_event_masks = wn->evmask;
        a->your_event_mask = wn->evmask;
    } else {
        a->width = fbw; a->height = fbh;
        a->visual = &the_visual;
        a->map_state = IsUnmapped;
    }
    a->root = 1;
    a->depth = 24;
    a->class = InputOutput;
    a->border_width = 0;
    a->bit_gravity = ForgetGravity;
    a->win_gravity = NorthWestGravity;
    a->backing_store = NotUseful;
    a->backing_planes = ~0UL;
    a->backing_pixel = 0;
    a->save_under = 0;
    a->map_installed = 1;
    a->override_redirect = 0;
    a->screen = &the_screen;
    return 1;
}

int XChangeWindowAttributes(Display *d, Window w, unsigned long mask, XSetWindowAttributes *attr) {
    (void)d;
    struct win *wn = win_get(w);
    if (wn && attr) {
        if (mask & CWBackPixel) wn->bg_pixel = attr->background_pixel;
        if (mask & CWEventMask) wn->evmask = attr->event_mask;
        if (mask & CWColormap) wn->cmap = attr->colormap;
    }
    return 1;
}

Status XQueryTree(Display *d, Window w, Window *root, Window *parent, Window **children, unsigned int *n) {
    (void)d; (void)w;
    if (root) *root = 1;
    if (parent) *parent = 1;
    if (children) *children = NULL;
    if (n) *n = 0;
    return 1;
}

Bool XTranslateCoordinates(Display *d, Window src, Window dst, int srcx, int srcy, int *dstx, int *dsty, Window *child) {
    (void)d; (void)src; (void)dst;
    if (dstx) *dstx = srcx;
    if (dsty) *dsty = srcy;
    if (child) *child = 0;
    return True;
}

Bool XQueryPointer(Display *d, Window w, Window *root, Window *child, int *rx, int *ry, int *wx, int *wy, unsigned int *mask) {
    (void)d; (void)w;
    if (root) *root = 1;
    if (child) *child = 0;
    if (rx) *rx = 0; if (ry) *ry = 0;
    if (wx) *wx = 0; if (wy) *wy = 0;
    if (mask) *mask = 0;
    return False;
}

/* ---------------- 原子 ---------------- */
Atom XInternAtom(Display *d, const char *name, Bool onlyIfExists) {
    (void)d; (void)onlyIfExists;
    if (!name) return None;
    for (int i = 0; i < MAXATOM; i++)
        if (atoms[i].used && !strcmp(atoms[i].name, name)) return atoms[i].id;
    if (onlyIfExists) return None;
    for (int i = 0; i < MAXATOM; i++)
        if (!atoms[i].used) {
            atoms[i].used = 1;
            atoms[i].id = next_atom_id++;
            snprintf(atoms[i].name, sizeof(atoms[i].name), "%s", name);
            return atoms[i].id;
        }
    return None;
}

Status XInternAtoms(Display *d, char **names, int count, Bool onlyIfExists, Atom *out) {
    for (int i = 0; i < count; i++) out[i] = XInternAtom(d, names[i], onlyIfExists);
    return 1;
}

char *XGetAtomName(Display *d, Atom a) {
    (void)d;
    for (int i = 0; i < MAXATOM; i++)
        if (atoms[i].used && atoms[i].id == a) {
            char *s = malloc(strlen(atoms[i].name) + 1);
            strcpy(s, atoms[i].name);
            return s;
        }
    return NULL;
}

Status XGetAtomNames(Display *d, Atom *a, int count, char **out) {
    for (int i = 0; i < count; i++) out[i] = XGetAtomName(d, a[i]);
    return 1;
}

/* ---------------- 属性 ---------------- */
int XChangeProperty(Display *d, Window w, Atom name, Atom type, int format, int mode,
                    const unsigned char *data, int nelts) {
    (void)d; (void)mode;
    struct prop_ent *p = NULL;
    for (int i = 0; i < MAXPROP; i++)
        if (props[i].used && props[i].win == w && props[i].name == name) { p = &props[i]; break; }
    if (!p)
        for (int i = 0; i < MAXPROP; i++)
            if (!props[i].used) { p = &props[i]; memset(p, 0, sizeof(*p)); p->used = 1; p->win = w; p->name = name; break; }
    if (!p) return 1;
    p->type = type; p->format = format;
    unsigned long bytes = (unsigned long)nelts * (format / 8);
    if (bytes > sizeof(p->data)) bytes = sizeof(p->data);
    memcpy(p->data, data, bytes);
    p->nelts = (unsigned long)bytes / (format / 8 ? format / 8 : 1);
    return 1;
}

int XDeleteProperty(Display *d, Window w, Atom name) {
    (void)d;
    for (int i = 0; i < MAXPROP; i++)
        if (props[i].used && props[i].win == w && props[i].name == name) props[i].used = 0;
    return 1;
}

int XGetWindowProperty(Display *d, Window w, Atom name, long off, long len, Bool del,
                       Atom req_type, Atom *type, int *format, unsigned long *nitems,
                       unsigned long *bytes_after, unsigned char **pdata) {
    (void)d; (void)req_type;
    struct prop_ent *p = NULL;
    for (int i = 0; i < MAXPROP; i++)
        if (props[i].used && props[i].win == w && props[i].name == name) { p = &props[i]; break; }
    if (!p) {
        if (type) *type = None;
        if (format) *format = 0;
        if (nitems) *nitems = 0;
        if (bytes_after) *bytes_after = 0;
        if (pdata) { *pdata = (unsigned char *)malloc(1); **pdata = 0; }
        return Success;
    }
    int unit = p->format / 8 ? p->format / 8 : 4;
    unsigned long total = p->nelts;
    if (off >= (long)total) {
        if (type) *type = p->type;
        if (format) *format = p->format;
        if (nitems) *nitems = 0;
        if (bytes_after) *bytes_after = 0;
        if (pdata) { *pdata = (unsigned char *)malloc(1); **pdata = 0; }
        return Success;
    }
    unsigned long avail = total - off;
    unsigned long take = (len > 0 && (unsigned long)len < avail) ? (unsigned long)len : avail;
    if (type) *type = p->type;
    if (format) *format = p->format;
    if (nitems) *nitems = take;
    if (bytes_after) *bytes_after = (avail - take) * unit;
    if (pdata) {
        *pdata = (unsigned char *)malloc(take * unit + 1);
        memcpy(*pdata, p->data + off * unit, take * unit);
    }
    if (del) p->used = 0;
    return Success;
}

Atom *XListProperties(Display *d, Window w, int *n_out) {
    (void)d;
    int n = 0;
    for (int i = 0; i < MAXPROP; i++) if (props[i].used && props[i].win == w) n++;
    Atom *v = (Atom *)malloc(sizeof(Atom) * (n ? n : 1));
    int k = 0;
    for (int i = 0; i < MAXPROP; i++) if (props[i].used && props[i].win == w) v[k++] = props[i].name;
    if (n_out) *n_out = n;
    return v;
}

int XRotateWindowProperties(Display *d, Window w, Atom *a, int n, int rot) { (void)d; (void)w; (void)a; (void)n; (void)rot; return 1; }

/* ---------------- GC ---------------- */
GC XCreateGC(Display *d, Drawable dr, unsigned long mask, XGCValues *v) {
    (void)d; (void)dr;
    struct _XGC *g = (struct _XGC *)calloc(1, sizeof(struct _XGC));
    if (!g) return 0;
    g->gid = next_pixmap_id++;
    g->values.function = GXcopy;
    g->values.plane_mask = ~0UL;
    g->values.foreground = 0;
    g->values.background = 0xFFFFFF;
    if (v) {
        if (mask & GCFunction) g->values.function = v->function;
        if (mask & GCForeground) g->values.foreground = v->foreground;
        if (mask & GCBackground) g->values.background = v->background;
        if (mask & GCPlaneMask) g->values.plane_mask = v->plane_mask;
        if (mask & GCFillStyle) g->values.fill_style = v->fill_style;
        if (mask & GCTile) g->values.tile = v->tile;
        if (mask & GCStipple) g->values.stipple = v->stipple;
        if (mask & GCClipMask) g->values.clip_mask = v->clip_mask;
        if (mask & GCClipXOrigin) g->values.clip_x_origin = v->clip_x_origin;
        if (mask & GCClipYOrigin) g->values.clip_y_origin = v->clip_y_origin;
    }
    return (GC)g;
}

int XFreeGC(Display *d, GC gc) { (void)d; if (gc) free(gc); return 1; }
int XChangeGC(Display *d, GC gc, unsigned long mask, XGCValues *v) {
    (void)d;
    struct _XGC *g = (struct _XGC *)gc;
    if (!g || !v) return 1;
    if (mask & GCFunction) g->values.function = v->function;
    if (mask & GCForeground) g->values.foreground = v->foreground;
    if (mask & GCBackground) g->values.background = v->background;
    if (mask & GCPlaneMask) g->values.plane_mask = v->plane_mask;
    if (mask & GCFillStyle) g->values.fill_style = v->fill_style;
    if (mask & GCTile) g->values.tile = v->tile;
    if (mask & GCStipple) g->values.stipple = v->stipple;
    return 1;
}
int XSetGCValues(Display *d, GC gc, unsigned long mask, XGCValues *v) { return XChangeGC(d, gc, mask, v); }
Status XGetGCValues(Display *d, GC gc, unsigned long mask, XGCValues *v) {
    (void)d;
    struct _XGC *g = (struct _XGC *)gc;
    if (!g || !v) return 0;
    if (mask & GCFunction) v->function = g->values.function;
    if (mask & GCForeground) v->foreground = g->values.foreground;
    if (mask & GCBackground) v->background = g->values.background;
    if (mask & GCPlaneMask) v->plane_mask = g->values.plane_mask;
    if (mask & GCFillStyle) v->fill_style = g->values.fill_style;
    return 1;
}
int XSetForeground(Display *d, GC gc, unsigned long v) { (void)d; if (gc) ((struct _XGC *)gc)->values.foreground = v; return 1; }
int XSetBackground(Display *d, GC gc, unsigned long v) { (void)d; if (gc) ((struct _XGC *)gc)->values.background = v; return 1; }
int XSetFunction(Display *d, GC gc, int v) { (void)d; if (gc) ((struct _XGC *)gc)->values.function = v; return 1; }
int XSetPlaneMask(Display *d, GC gc, unsigned long v) { (void)d; if (gc) ((struct _XGC *)gc)->values.plane_mask = v; return 1; }
int XSetFillStyle(Display *d, GC gc, int v) { (void)d; if (gc) ((struct _XGC *)gc)->values.fill_style = v; return 1; }
int XSetFillRule(Display *d, GC gc, int v) { (void)d; if (gc) ((struct _XGC *)gc)->values.fill_rule = v; return 1; }
int XSetLineAttributes(Display *d, GC gc, unsigned int lw, int ls, int cs, int js) { (void)d; (void)gc; (void)lw; (void)ls; (void)cs; (void)js; return 1; }
int XSetDashes(Display *d, GC gc, int off, const char *dl, int n) { (void)d; (void)gc; (void)off; (void)dl; (void)n; return 1; }
int XSetClipRectangles(Display *d, GC gc, int ox, int oy, XRectangle *r, int n, int ord) { (void)d; (void)gc; (void)ox; (void)oy; (void)r; (void)n; (void)ord; return 1; }
int XSetStipple(Display *d, GC gc, Pixmap p) { (void)d; (void)gc; (void)p; return 1; }
int XSetTile(Display *d, GC gc, Pixmap p) { (void)d; (void)gc; (void)p; return 1; }
int XSetTSOrigin(Display *d, GC gc, int x, int y) { (void)d; (void)gc; (void)x; (void)y; return 1; }
int XSetFont(Display *d, GC gc, Font f) { (void)d; (void)gc; (void)f; return 1; }
int XSetSubwindowMode(Display *d, GC gc, int m) { (void)d; (void)gc; (void)m; return 1; }
int XSetGraphicsExposures(Display *d, GC gc, Bool b) { (void)d; (void)gc; (void)b; return 1; }

/* ---------------- 绘图 ---------------- */
int XFillRectangle(Display *d, Drawable dr, GC gc, int x, int y, unsigned int w, unsigned int h) {
    (void)d;
    struct win *wn = win_get(dr);
    unsigned long px = gc ? ((struct _XGC *)gc)->values.foreground : 0;
    if (wn) fb_fill_rect(wn->x + x, wn->y + y, w, h, px);
    else fb_fill_rect(x, y, w, h, px);
    return 1;
}
int XFillRectangles(Display *d, Drawable dr, GC gc, XRectangle *r, int n) {
    for (int i = 0; i < n; i++) XFillRectangle(d, dr, gc, r[i].x, r[i].y, r[i].width, r[i].height);
    return 1;
}
int XFillPolygon(Display *d, Drawable dr, GC gc, XPoint *p, int n, int shape, int mode) { (void)d; (void)dr; (void)gc; (void)p; (void)n; (void)shape; (void)mode; return 1; }
int XFillArc(Display *d, Drawable dr, GC gc, int x, int y, unsigned int w, unsigned int h, int a1, int a2) { (void)d; (void)dr; (void)gc; (void)x; (void)y; (void)w; (void)h; (void)a1; (void)a2; return 1; }
int XDrawArc(Display *d, Drawable dr, GC gc, int x, int y, unsigned int w, unsigned int h, int a1, int a2) { (void)d; (void)dr; (void)gc; (void)x; (void)y; (void)w; (void)h; (void)a1; (void)a2; return 1; }
int XDrawArcs(Display *d, Drawable dr, GC gc, XArc *a, int n) { (void)d; (void)dr; (void)gc; (void)a; (void)n; return 1; }
int XDrawPoint(Display *d, Drawable dr, GC gc, int x, int y) {
    (void)d; (void)gc;
    struct win *wn = win_get(dr);
    if (wn && fb) {
        int tx = wn->x + x, ty = wn->y + y;
        if (tx >= 0 && tx < fbw && ty >= 0 && ty < fbh)
            ((unsigned int *)(fb + (long)ty * fbpitch))[tx] = (unsigned int)((struct _XGC *)gc)->values.foreground;
    }
    return 1;
}
int XDrawPoints(Display *d, Drawable dr, GC gc, XPoint *p, int n, int mode) {
    for (int i = 0; i < n; i++) XDrawPoint(d, dr, gc, p[i].x, p[i].y + (mode ? 0 : 0));
    return 1;
}
int XDrawLine(Display *d, Drawable dr, GC gc, int x1, int y1, int x2, int y2) { (void)d; (void)dr; (void)gc; (void)x1; (void)y1; (void)x2; (void)y2; return 1; }
int XDrawLines(Display *d, Drawable dr, GC gc, XPoint *p, int n, int mode) { (void)d; (void)dr; (void)gc; (void)p; (void)n; (void)mode; return 1; }
int XDrawSegments(Display *d, Drawable dr, GC gc, XSegment *s, int n) { (void)d; (void)dr; (void)gc; (void)s; (void)n; return 1; }
int XDrawRectangle(Display *d, Drawable dr, GC gc, int x, int y, unsigned int w, unsigned int h) { (void)d; (void)dr; (void)gc; (void)x; (void)y; (void)w; (void)h; return 1; }
int XDrawRectangles(Display *d, Drawable dr, GC gc, XRectangle *r, int n) { (void)d; (void)dr; (void)gc; (void)r; (void)n; return 1; }
int XDrawString(Display *d, Drawable dr, GC gc, int x, int y, const char *s, int len) { (void)d; (void)dr; (void)gc; (void)x; (void)y; (void)s; (void)len; return 1; }
int XDrawImageString(Display *d, Drawable dr, GC gc, int x, int y, const char *s, int len) { (void)d; (void)dr; (void)gc; (void)x; (void)y; (void)s; (void)len; return 1; }
int XDrawString16(Display *d, Drawable dr, GC gc, int x, int y, const XChar2b *s, int len) { (void)d; (void)dr; (void)gc; (void)x; (void)y; (void)s; (void)len; return 1; }
int XDrawImageString16(Display *d, Drawable dr, GC gc, int x, int y, const XChar2b *s, int len) { (void)d; (void)dr; (void)gc; (void)x; (void)y; (void)s; (void)len; return 1; }
int XDrawText(Display *d, Drawable dr, GC gc, int x, int y, XTextItem *t, int n) { (void)d; (void)dr; (void)gc; (void)x; (void)y; (void)t; (void)n; return 1; }

int XCopyArea(Display *d, Drawable src, Drawable dst, GC gc, int sx, int sy, unsigned int w, unsigned int h, int dx, int dy) {
    (void)d; (void)gc;
    struct win *sw = win_get(src), *dw = win_get(dst);
    if (!fb) return 1;
    int sox = sw ? sw->x : 0, soy = sw ? sw->y : 0;
    int dox = dw ? dw->x : 0, doy = dw ? dw->y : 0;
    for (unsigned int j = 0; j < h; j++) {
        int ty = soy + sy + j, dyy = doy + dy + j;
        if (ty < 0 || ty >= fbh || dyy < 0 || dyy >= fbh) continue;
        unsigned int *srow = (unsigned int *)(fb + (long)ty * fbpitch);
        unsigned int *drow = (unsigned int *)(fb + (long)dyy * fbpitch);
        for (unsigned int i = 0; i < w; i++) {
            int tx = sox + sx + i, dxx = dox + dx + i;
            if (tx < 0 || tx >= fbw || dxx < 0 || dxx >= fbw) continue;
            drow[dxx] = srow[tx];
        }
    }
    return 1;
}
int XCopyPlane(Display *d, Drawable src, Drawable dst, GC gc, int sx, int sy, unsigned int w, unsigned int h, int dx, int dy, unsigned long plane) {
    (void)d; (void)src; (void)dst; (void)gc; (void)sx; (void)sy; (void)w; (void)h; (void)dx; (void)dy; (void)plane; return 1;
}

/* ---------------- Pixmap / Cursor / Colormap ---------------- */
Pixmap XCreatePixmap(Display *d, Drawable dr, unsigned int w, unsigned int h, unsigned int depth) {
    (void)d; (void)dr; (void)w; (void)h; (void)depth;
    return (Pixmap)next_pixmap_id++;
}
int XFreePixmap(Display *d, Pixmap p) { (void)d; (void)p; return 1; }
Cursor XCreateFontCursor(Display *d, unsigned int shape) { (void)d; (void)shape; return (Cursor)next_cursor_id++; }
Cursor XCreatePixmapCursor(Display *d, Pixmap s, Pixmap m, XColor *fg, XColor *bg, unsigned int x, unsigned int y) { (void)d; (void)s; (void)m; (void)fg; (void)bg; (void)x; (void)y; return (Cursor)next_cursor_id++; }
Cursor XCreateGlyphCursor(Display *d, Font f, Font mf, unsigned int s, unsigned int ms, const XColor *fg, const XColor *bg) { (void)d; (void)f; (void)mf; (void)s; (void)ms; (void)fg; (void)bg; return (Cursor)next_cursor_id++; }
int XFreeCursor(Display *d, Cursor c) { (void)d; (void)c; return 1; }
int XDefineCursor(Display *d, Window w, Cursor c) { (void)d; (void)w; (void)c; return 1; }
int XUndefineCursor(Display *d, Window w) { (void)d; (void)w; return 1; }
int XRecolorCursor(Display *d, Cursor c, XColor *fg, XColor *bg) { (void)d; (void)c; (void)fg; (void)bg; return 1; }
Colormap XCreateColormap(Display *d, Window w, Visual *v, int alloc) { (void)d; (void)w; (void)v; (void)alloc; return (Colormap)next_colormap_id++; }
int XFreeColormap(Display *d, Colormap c) { (void)d; (void)c; return 1; }
int XInstallColormap(Display *d, Colormap c) { (void)d; (void)c; return 1; }
int XUninstallColormap(Display *d, Colormap c) { (void)d; (void)c; return 1; }
Status XAllocColor(Display *d, Colormap c, XColor *col) {
    (void)d; (void)c;
    if (!col) return 0;
    unsigned int r = col->red >> 8, g = col->green >> 8, b = col->blue >> 8;
    col->pixel = ((unsigned long)r << 16) | ((unsigned long)g << 8) | b;
    col->flags = DoRed | DoGreen | DoBlue;
    return 1;
}
Status XAllocNamedColor(Display *d, Colormap c, const char *name, XColor *exact, XColor *scr) { (void)d; (void)c; (void)name; (void)exact; (void)scr; return 0; }
int XFreeColors(Display *d, Colormap c, unsigned long *px, int n, unsigned long planes) { (void)d; (void)c; (void)px; (void)n; (void)planes; return 1; }
Status XLookupColor(Display *d, Colormap c, const char *name, XColor *exact, XColor *scr) { (void)d; (void)c; (void)name; (void)exact; (void)scr; return 0; }
Status XParseColor(Display *d, Colormap c, const char *spec, XColor *col) {
    (void)d; (void)c;
    if (!spec || !col) return 0;
    if (spec[0] == '#' && strlen(spec) == 7) {
        unsigned int v = (unsigned int)strtoul(spec + 1, NULL, 16);
        col->red = (v >> 16) & 0xFF; col->red |= col->red << 8;
        col->green = (v >> 8) & 0xFF; col->green |= col->green << 8;
        col->blue = v & 0xFF; col->blue |= col->blue << 8;
        return 1;
    }
    return 0;
}

/* ---------------- Visual 信息 ---------------- */
VisualID XVisualIDFromVisual(Visual *v) { return v->visualid; }
XVisualInfo *XGetVisualInfo(Display *d, long mask, XVisualInfo *tmpl, int *n) {
    (void)d; (void)mask; (void)tmpl;
    XVisualInfo *vi = (XVisualInfo *)calloc(1, sizeof(XVisualInfo));
    vi->visual = &the_visual;
    vi->visualid = the_visual.visualid;
    vi->screen = 0;
    vi->depth = 24;
    vi->class = TrueColor;
    vi->red_mask = 0xFF0000; vi->green_mask = 0xFF00; vi->blue_mask = 0xFF;
    vi->bits_per_rgb = 8;
    if (n) *n = 1;
    return vi;
}
Status XMatchVisualInfo(Display *d, int scr, int depth, int cls, XVisualInfo *vi) {
    (void)d; (void)scr;
    if ((depth == 24 || depth == 32) && cls == TrueColor) {
        memset(vi, 0, sizeof(*vi));
        vi->visual = &the_visual;
        vi->visualid = the_visual.visualid;
        vi->depth = depth;
        vi->class = TrueColor;
        vi->red_mask = 0xFF0000; vi->green_mask = 0xFF00; vi->blue_mask = 0xFF;
        vi->bits_per_rgb = 8;
        return 1;
    }
    return 0;
}
int *XListDepths(Display *d, int scr, int *n) {
    (void)d; (void)scr;
    int *v = (int *)malloc(sizeof(int) * 2);
    v[0] = 24; v[1] = 32;
    if (n) *n = 2;
    return v;
}
XPixmapFormatValues *XListPixmapFormats(Display *d, int *n) {
    if (n) *n = the_dpy.nformats;
    return (XPixmapFormatValues *)the_dpy.pixmap_format;
}

/* ---------------- XImage ---------------- */
XImage *XCreateImage(Display *d, Visual *v, unsigned int depth, int format, int offset,
                     char *data, unsigned int w, unsigned int h, int bpad, int bpl) {
    (void)d; (void)offset;
    if (format != ZPixmap) return NULL;
    XImage *img = (XImage *)calloc(1, sizeof(XImage));
    if (!img) return NULL;
    img->width = (int)w;
    img->height = (int)h;
    img->format = format;
    img->byte_order = LSBFirst;
    img->bitmap_unit = 32;
    img->bitmap_bit_order = LSBFirst;
    img->bitmap_pad = bpad ? bpad : 32;
    img->depth = (int)depth;
    img->bits_per_pixel = 32;
    img->bytes_per_line = bpl ? bpl : (int)(w * 4);
    img->data = data;
    img->obdata = 0;
    _XInitImageFuncPtrs(img);
    return img;
}

XImage *XGetImage(Display *d, Drawable dr, int x, int y, unsigned int w, unsigned int h, unsigned long plane, int format) {
    (void)d; (void)plane;
    if (format != ZPixmap || !fb) return NULL;
    XImage *img = XCreateImage(d, &the_visual, 24, ZPixmap, 0, NULL, w, h, 32, 0);
    if (!img) return NULL;
    img->data = (char *)calloc(1, (long)img->bytes_per_line * h);
    struct win *wn = win_get(dr);
    int ox = wn ? wn->x : 0, oy = wn ? wn->y : 0;
    for (unsigned int j = 0; j < h; j++) {
        int ty = oy + y + j;
        if (ty < 0 || ty >= fbh) continue;
        unsigned int *srow = (unsigned int *)(fb + (long)ty * fbpitch);
        unsigned int *drow = (unsigned int *)((unsigned char *)img->data + (long)j * img->bytes_per_line);
        for (unsigned int i = 0; i < w; i++) {
            int tx = ox + x + i;
            if (tx < 0 || tx >= fbw) continue;
            drow[i] = srow[tx];
        }
    }
    return img;
}

#undef XSubImage
XImage *XSubImage(XImage *img, int x, int y, unsigned int w, unsigned int h) { return shim_ximg_sub(img, x, y, w, h); }
int XPutImage(Display *d, Drawable dr, GC gc, XImage *img, int sx, int sy, int dx, int dy, unsigned int w, unsigned int h) {
    (void)d; (void)gc;
    if (!img || !img->data || !fb) return 0;
    struct win *wn = win_get(dr);
    int ox = wn ? wn->x : 0, oy = wn ? wn->y : 0;
    int sbpp = img->bits_per_pixel;
    fb_blit(ox + dx, oy + dy, (int)w, (int)h,
            (const unsigned char *)img->data + (long)sy * img->bytes_per_line + (long)sx * (sbpp / 8),
            img->bytes_per_line, sbpp);
    return 1;
}
#undef XDestroyImage
int XDestroyImage(XImage *img) { return shim_ximg_destroy(img); }

/* ---------------- 事件 ---------------- */
int XFlush(Display *d) { (void)d; return 1; }
int XSync(Display *d, Bool discard) { (void)d; (void)discard; return 1; }
int XPending(Display *d) { (void)d; return evq_len; }
int XEventsQueued(Display *d, int mode) { (void)d; (void)mode; return evq_len; }
int XNextEvent(Display *d, XEvent *e) {
    (void)d;
    /* 队列空时挂起：display fd 是永不写的管道，宿主 poll 会睡 */
    while (!ev_pop(e)) {
        char c;
        if (evpipe[0] >= 0 && read(evpipe[0], &c, 1) < 0) {
            fd_set fds;
            FD_ZERO(&fds);
            FD_SET(evpipe[0], &fds);
            select(evpipe[0] + 1, &fds, NULL, NULL, NULL);
        } else {
            struct timespec ts = {0, 20 * 1000 * 1000};
            nanosleep(&ts, NULL);
        }
    }
    return 0;
}
int XPeekEvent(Display *d, XEvent *e) { (void)d; if (evq_len) { *e = evq[evq_head]; return 1; } return 0; }
Bool XCheckWindowEvent(Display *d, Window w, long mask, XEvent *e) {
    (void)d; (void)w; (void)mask; (void)e; return False;
}
Bool XCheckTypedEvent(Display *d, int type, XEvent *e) { (void)d; (void)type; (void)e; return False; }
Bool XCheckTypedWindowEvent(Display *d, Window w, int type, XEvent *e) { (void)d; (void)w; (void)type; (void)e; return False; }
Bool XCheckIfEvent(Display *d, XEvent *e, Bool (*pred)(), XPointer arg) { (void)d; (void)e; (void)pred; (void)arg; return False; }
int XMaskEvent(Display *d, long mask, XEvent *e) { (void)d; (void)mask; return XNextEvent(d, e); }
int XIfEvent(Display *d, XEvent *e, Bool (*pred)(), XPointer arg) { (void)d; (void)e; (void)pred; (void)arg; return XNextEvent(d, e); }
Bool XFilterEvent(XEvent *e, Window w) { (void)e; (void)w; return False; }
int XSendEvent(Display *d, Window w, Bool prop, long mask, XEvent *e) { (void)d; (void)w; (void)prop; (void)mask; (void)e; return 1; }
int XRefreshKeyboardMapping(XMappingEvent *e) { (void)e; return 1; }

/* ---------------- 错误处理 ---------------- */
XErrorHandler XSetErrorHandler(XErrorHandler h) { (void)h; return (XErrorHandler)0; }
XIOErrorHandler XSetIOErrorHandler(XIOErrorHandler h) { (void)h; return (XIOErrorHandler)0; }
int XGetErrorText(Display *d, int code, char *buf, int n) { (void)d; snprintf(buf, n > 0 ? n : 1024, "XHG shim error %d", code); return 1; }
int XGetErrorDatabaseText(Display *d, const char *t, const char *m, const char *def, char *buf, int n) { (void)d; (void)t; (void)m; snprintf(buf, n, "%s", def); return 1; }
int (*XSynchronize(Display *d, Bool onoff))(Display *) { (void)d; (void)onoff; return NULL; }
XExtCodes *XInitExtension(Display *d, const char *name) { (void)d; (void)name; return (XExtCodes *)calloc(1, sizeof(XExtCodes)); }
XExtCodes *XAddExtension(Display *d) { (void)d; return (XExtCodes *)calloc(1, sizeof(XExtCodes)); }
XExtCodes *XInitExtensionSafe(Display *d, const char *name) { (void)d; (void)name; return NULL; }
int (*XESetCreateFont(Display *d, int ext, int (*f)(Display *, XFontStruct *, XExtCodes *)))(Display *, XFontStruct *, XExtCodes *) { (void)d; (void)ext; (void)f; return NULL; }
int (*XESetFreeFont(Display *d, int ext, int (*f)(Display *, XFontStruct *, XExtCodes *)))(Display *, XFontStruct *, XExtCodes *) { (void)d; (void)ext; (void)f; return NULL; }
int (*XESetCloseDisplay(Display *d, int ext, int (*f)(Display *, XExtCodes *)))(Display *, XExtCodes *) { (void)d; (void)ext; (void)f; return NULL; }
void (*XESetBeforeFlush(Display *d, int ext, void (*f)(Display *, XExtCodes *, const char *, long)))(Display *, XExtCodes *, const char *, long) { (void)d; (void)ext; (void)f; return NULL; }
Bool (*XESetWireToEvent(Display *d, int ext, Bool (*f)(Display *, XEvent *, xEvent *)))(Display *, XEvent *, xEvent *) { (void)d; (void)ext; (void)f; return NULL; }
Status (*XESetEventToWire(Display *d, int ext, Status (*f)(Display *, XEvent *, xEvent *)))(Display *, XEvent *, xEvent *) { (void)d; (void)ext; (void)f; return NULL; }
int (*XESetError(Display *d, int ext, int (*f)(Display *, xError *, XExtCodes *, int *)))(Display *, xError *, XExtCodes *, int *) { (void)d; (void)ext; (void)f; return NULL; }
char *(*XESetErrorString(Display *d, int ext, char *(*f)(Display *, int, XExtCodes *, char *, int)))(Display *, int, XExtCodes *, char *, int) { (void)d; (void)ext; (void)f; return NULL; }
int (*XESetFlushGC(Display *d, int ext, int (*f)(Display *, GC, XExtCodes *)))(Display *, GC, XExtCodes *) { (void)d; (void)ext; (void)f; return NULL; }
int (*XESetCopyGC(Display *d, int ext, int (*f)(Display *, GC, XExtCodes *)))(Display *, GC, XExtCodes *) { (void)d; (void)ext; (void)f; return NULL; }
char **XListExtensions(Display *d, int *n) { if (n) *n = 0; return NULL; }
int XFreeExtensionList(char **v) { (void)v; return 1; }
Bool XQueryExtension(Display *d, const char *name, int *majop, int *evbase, int *errbase) {
    (void)d; (void)majop; (void)evbase; (void)errbase; (void)name;
    return False;   /* 所有扩展一律「不存在」，调用方走回退路径 */
}

/* ---------------- WM hints / 属性便捷函数 ---------------- */
XWMHints *XAllocWMHints(void) { return (XWMHints *)calloc(1, sizeof(XWMHints)); }
XSizeHints *XAllocSizeHints(void) { return (XSizeHints *)calloc(1, sizeof(XSizeHints)); }
XClassHint *XAllocClassHint(void) { return (XClassHint *)calloc(1, sizeof(XClassHint)); }
void XSetWMProperties(Display *d, Window w, XTextProperty *win_name, XTextProperty *icon_name,
                     char **argv, int argc, XSizeHints *sh, XWMHints *wh, XClassHint *ch) {
    (void)d; (void)w; (void)win_name; (void)icon_name; (void)argv; (void)argc; (void)sh; (void)wh; (void)ch;
}
void XSetWMName(Display *d, Window w, XTextProperty *p) { (void)d; (void)w; (void)p; }
int XGetWMName(Display *d, Window w, XTextProperty *p) { (void)d; (void)w; (void)p; return 0; }
void XSetWMIconName(Display *d, Window w, XTextProperty *p) { (void)d; (void)w; (void)p; }
int XGetWMIconName(Display *d, Window w, XTextProperty *p) { (void)d; (void)w; (void)p; return 0; }
int XStoreName(Display *d, Window w, const char *s) { (void)d; (void)w; (void)s; return 1; }
int XFetchName(Display *d, Window w, char **s) { (void)d; (void)w; if (s) *s = NULL; return 0; }
int XSetWMProtocols(Display *d, Window w, Atom *a, int n) { (void)d; (void)w; (void)a; (void)n; return 1; }
Status XGetWMProtocols(Display *d, Window w, Atom **a, int *n) { (void)d; (void)w; if (a) *a = NULL; if (n) *n = 0; return 0; }
void XSetWMClientMachine(Display *d, Window w, XTextProperty *p) { (void)d; (void)w; (void)p; }
Status XStringListToTextProperty(char **list, int n, XTextProperty *p) { (void)list; (void)n; if (p) { p->value = NULL; p->nitems = 0; } return 0; }
Status XTextPropertyToStringList(XTextProperty *p, char ***l, int *n) { (void)p; if (l) *l = NULL; if (n) *n = 0; return 0; }
void XFreeStringList(char **l) { free(l); }
Status XmbTextListToTextProperty(Display *d, char **l, int n, XICCEncodingStyle style, XTextProperty *p) { (void)d; (void)l; (void)n; (void)style; if (p) { p->value = NULL; p->nitems = 0; } return 0; }
Status Xutf8TextListToTextProperty(Display *d, char **l, int n, XICCEncodingStyle style, XTextProperty *p) { (void)d; (void)l; (void)n; (void)style; if (p) { p->value = NULL; p->nitems = 0; } return 0; }
Status XwcTextListToTextProperty(Display *d, wchar_t **l, int n, XICCEncodingStyle style, XTextProperty *p) { (void)d; (void)l; (void)n; (void)style; (void)p; return 0; }
char *XGetDefault(Display *d, const char *prog, const char *opt) { (void)d; (void)prog; (void)opt; return NULL; }
Status XGetTransientForHint(Display *d, Window w, Window *out) { (void)d; (void)w; if (out) *out = 0; return 0; }
int XSetTransientForHint(Display *d, Window w, Window p) { (void)d; (void)w; (void)p; return 1; }
XWMHints *XGetWMHints(Display *d, Window w) { (void)d; (void)w; return NULL; }
int XSetWMHints(Display *d, Window w, XWMHints *h) { (void)d; (void)w; (void)h; return 1; }
void XSetWMSizeHints(Display *d, Window w, XSizeHints *h, Atom a) { (void)d; (void)w; (void)h; (void)a; }
Status XGetWMSizeHints(Display *d, Window w, XSizeHints *h, long *m, Atom a) { (void)d; (void)w; (void)h; (void)m; (void)a; return 0; }
int XSetCommand(Display *d, Window w, char **argv, int argc) { (void)d; (void)w; (void)argv; (void)argc; return 1; }
Status XGetRGBColormaps(Display *d, Window w, XStandardColormap **c, int *n, Atom a) { (void)d; (void)w; (void)c; if (n) *n = 0; (void)a; return 0; }
int XSetIconSizes(Display *d, Window w, XIconSize *s, int n) { (void)d; (void)w; (void)s; (void)n; return 1; }
Status XGetIconSizes(Display *d, Window w, XIconSize **s, int *n) { (void)d; (void)w; if (s) *s = NULL; if (n) *n = 0; return 0; }
int XIconifyWindow(Display *d, Window w, int scr) { (void)d; (void)w; (void)scr; return 1; }
int XWithdrawWindow(Display *d, Window w, int scr) { (void)d; (void)w; (void)scr; return 1; }
int XReconfigureWMWindow(Display *d, Window w, int scr, unsigned int mask, XWindowChanges *c) { (void)d; (void)w; (void)scr; (void)mask; (void)c; return 1; }
int XWMGeometry(Display *d, int scr, const char *g, const char *df, unsigned int bw, XSizeHints *h, int *x, int *y, int *wi, int *he, int *gravity) {
    (void)d; (void)scr; (void)g; (void)df; (void)bw; (void)h;
    if (x) *x = 0; if (y) *y = 0; if (wi) *wi = fbw; if (he) *he = fbh; if (gravity) *gravity = NorthWestGravity;
    return 0;
}

/* ---------------- locale / Xrm ---------------- */
Bool XSupportsLocale(void) { return True; }
char *XSetLocaleModifiers(const char *m) { (void)m; return (char *)""; }
XrmDatabase XrmGetFileDatabase(const char *f) { (void)f; return NULL; }
void XrmSetDatabase(Display *d, XrmDatabase db) { (void)d; (void)db; }
XrmDatabase XrmGetDatabase(Display *d) { (void)d; return NULL; }
void XrmInitialize(void) {}
Bool XrmGetResource(XrmDatabase db, const char *n, const char *c, char **t, XrmValue *v) {
    (void)db; (void)n; (void)c; (void)t; if (v) { v->addr = NULL; v->size = 0; } return False;
}
void XrmDestroyDatabase(XrmDatabase db) { (void)db; }
#undef XUniqueContext
XContext XUniqueContext(void) { static int ctx = 1; return (XContext)ctx++; }
int XSaveContext(Display *d, XID rid, XContext c, const char *p) { (void)d; (void)rid; (void)c; (void)p; return 0; }
int XDeleteContext(Display *d, XID rid, XContext c) { (void)d; (void)rid; (void)c; return 0; }
int XFindContext(Display *d, XID rid, XContext c, XPointer *p) { (void)d; (void)rid; (void)c; if (p) *p = 0; return 1; }

/* ---------------- 键盘 ---------------- */
KeySym XStringToKeysym(const char *s) { (void)s; return 0; }
char *XKeysymToString(KeySym k) { (void)k; return (char *)""; }
KeySym XKeycodeToKeysym(Display *d, KeyCode k, int i) { (void)d; (void)k; (void)i; return 0; }
KeyCode XKeysymToKeycode(Display *d, KeySym k) { (void)d; (void)k; return 0; }
int XDisplayKeycodes(Display *d, int *min, int *max) { (void)d; if (min) *min = 8; if (max) *max = 255; return 1; }
KeySym *XGetKeyboardMapping(Display *d, KeyCode first, int n, int *per) {
    (void)d; (void)first;
    if (per) *per = 1;
    KeySym *v = (KeySym *)calloc(n ? n : 1, sizeof(KeySym));
    return v;
}
void XFreeKeyboardMapping(Display *d, KeySym *v) { (void)d; free(v); }
int XLookupString(XKeyEvent *e, char *buf, int n, KeySym *ks, XComposeStatus *c) {
    (void)e; (void)c; if (n > 0 && buf) buf[0] = 0; if (ks) *ks = 0; return 0;
}
int Xutf8LookupString(XIC ic, XKeyEvent *e, char *buf, int n, KeySym *ks, Status *st) {
    (void)ic; (void)e; if (n > 0 && buf) buf[0] = 0; if (ks) *ks = 0; if (st) *st = 0; return 0;
}

/* ---------------- 输入法（无 IM，全走回退） ---------------- */
XIM XOpenIM(Display *d, struct _XrmHashBucketRec *rdb, char *res, char *cls) {
    (void)d; (void)rdb; (void)res; (void)cls; return NULL;
}
Status XCloseIM(XIM im) { (void)im; return Success; }
char *XSetIMValues(XIM im, ...) { (void)im; return (char *)"unsupported"; }
XIM XIMOfIC(XIC ic) { (void)ic; return NULL; }
XIC XCreateIC(XIM im, ...) { (void)im; return NULL; }
void XDestroyIC(XIC ic) { (void)ic; }
void XSetICFocus(XIC ic) { (void)ic; }
void XUnsetICFocus(XIC ic) { (void)ic; }
char *XGetICValues(XIC ic, ...) { (void)ic; return (char *)"unsupported"; }
XVaNestedList XVaCreateNestedList(int ap, ...) { (void)ap; return NULL; }
int XRegisterIMInstantiateCallback(Display *d, struct _XrmHashBucketRec *r, char *a, char *b, XIDProc f, XPointer x) {
    (void)d; (void)r; (void)a; (void)b; (void)f; (void)x; return 0;
}
int XUnregisterIMInstantiateCallback(Display *d, struct _XrmHashBucketRec *r, char *a, char *b, XIDProc f, XPointer x) {
    (void)d; (void)r; (void)a; (void)b; (void)f; (void)x; return 0;
}

/* ---------------- 杂项控制 ---------------- */
int XAutoRepeatOn(Display *d) { (void)d; return 0; }
int XAutoRepeatOff(Display *d) { (void)d; return 0; }
int XBell(Display *d, int p) { (void)d; (void)p; return 0; }
int XSetInputFocus(Display *d, Window w, int r, Time t) { (void)d; (void)w; (void)r; (void)t; return 0; }
int XGetInputFocus(Display *d, Window *w, int *r) { (void)d; if (w) *w = 1; if (r) *r = RevertToNone; return 0; }
int XGrabKeyboard(Display *d, Window w, Bool o, int m, int k, Time t) { (void)d;(void)w;(void)o;(void)m;(void)k;(void)t; return AlreadyGrabbed; }
int XUngrabKeyboard(Display *d, Time t) { (void)d; (void)t; return 0; }
int XGrabPointer(Display *d, Window w, Bool o, unsigned int m, int pm, int km, Window c, Cursor cu, Time t) {
    (void)d;(void)w;(void)o;(void)m;(void)pm;(void)km;(void)c;(void)cu;(void)t; return AlreadyGrabbed;
}
int XUngrabPointer(Display *d, Time t) { (void)d; (void)t; return 0; }
int XGrabServer(Display *d) { (void)d; return 0; }
int XUngrabServer(Display *d) { (void)d; return 0; }
int XAllowEvents(Display *d, int m, Time t) { (void)d; (void)m; (void)t; return 0; }
int XWarpPointer(Display *d, Window sw, Window dw, int sx, int sy, unsigned int sww, unsigned int swh, int dx, int dy) {
    (void)d;(void)sw;(void)dw;(void)sx;(void)sy;(void)sww;(void)swh;(void)dx;(void)dy; return 0;
}

/* ---------------- selection / clipboard ---------------- */
Window XGetSelectionOwner(Display *d, Atom a) { (void)d; (void)a; return 0; }
int XSetSelectionOwner(Display *d, Atom a, Window w, Time t) { (void)d; (void)a; (void)w; (void)t; return 0; }
int XConvertSelection(Display *d, Atom s, Atom t, Atom p, Window w, Time tm) {
    (void)d;(void)s;(void)t;(void)p;(void)w;(void)tm; return 0;
}

/* ---------------- clip / region ---------------- */
int XSetClipMask(Display *d, GC g, Pixmap p) { (void)d; (void)g; (void)p; return 0; }
int XSetClipOrigin(Display *d, GC g, int x, int y) { (void)d; (void)g; (void)x; (void)y; return 0; }
/* _XRegion 在头文件中是不完整类型，region 用自有哑结构顶替 */
typedef struct xhg_region { long pad[8]; } xhg_region;
Region XCreateRegion(void) { return (Region)calloc(1, sizeof(xhg_region)); }
int XDestroyRegion(Region r) { free(r); return 0; }
int XUnionRectWithRegion(XRectangle *rect, Region sr, Region dr) {
    (void)rect; (void)sr; (void)dr; return 0;
}
int XUnionRegion(Region a, Region b, Region r) { (void)a; (void)b; (void)r; return 0; }
int XIntersectRegion(Region a, Region b, Region r) { (void)a; (void)b; (void)r; return 0; }
int XSubtractRegion(Region a, Region b, Region r) { (void)a; (void)b; (void)r; return 0; }
int XShrinkRegion(Region r, int x, int y) { (void)r; (void)x; (void)y; return 0; }
Bool XEmptyRegion(Region r) { (void)r; return True; }
Bool XPointInRegion(Region r, int x, int y) { (void)r; (void)x; (void)y; return False; }
int XOffsetRegion(Region r, int x, int y) { (void)r; (void)x; (void)y; return 0; }
int XSetRegion(Display *d, GC g, Region r) { (void)d; (void)g; (void)r; return 0; }
int XInitImage(XImage *img) { (void)img; return 0; }
char *XServerVendor(Display *d) { (void)d; return (char *)"XHG-Shim"; }
int XVendorRelease(Display *d) { (void)d; return 11906000; }
char *XDisplayString(Display *d) { (void)d; return (char *)":0"; }

/* ---------------- 字体（无核心字体，全走 fontconfig/Xft） ---------------- */
XFontStruct *XLoadQueryFont(Display *d, const char *name) { (void)d; (void)name; return NULL; }
int XFreeFont(Display *d, XFontStruct *f) { (void)d; (void)f; return 0; }
Font XLoadFont(Display *d, const char *n) { (void)d; (void)n; return 0; }
int XFreeFontNames(char **l) { free(l); return 0; }
char **XListFonts(Display *d, const char *p, int max, int *n) { (void)d;(void)p;(void)max; if(n)*n=0; return NULL; }
int XTextWidth(XFontStruct *f, const char *s, int n) { (void)f; (void)s; (void)n; return n * 8; }
int Xutf8TextExtents(XFontSet f, const char *s, int n, XRectangle *o, XRectangle *l) {
    (void)f;(void)s;(void)n; if(o)o->width=0; if(l)l->width=n*8; return 0;
}
void Xutf8DrawString(Display *d, Drawable dr, XFontSet f, GC g, int x, int y, const char *s, int n) {
    (void)d;(void)dr;(void)f;(void)g;(void)x;(void)y;(void)s;(void)n;
}
XFontSet XCreateFontSet(Display *d, const char *n, char ***ml, int *cl, char **dm) {
    (void)d;(void)n;(void)ml;(void)cl; if (dm) *dm = NULL; return NULL;
}
void XFreeFontSet(Display *d, XFontSet f) { (void)d; (void)f; }

/* ---------------- 授权 / 连接监视 ---------------- */
void XSetAuthorization(char *fm, int fl, char *da, int dl) { (void)fm;(void)fl;(void)da;(void)dl; }
int XAddConnectionWatch(Display *d, XConnectionWatchProc f, XPointer p) { (void)d;(void)f;(void)p; return 1; }
void XRemoveConnectionWatch(Display *d, XConnectionWatchProc f, XPointer p) { (void)d;(void)f;(void)p; }
void XProcessInternalConnection(Display *d, int fd) { (void)d; (void)fd; }
Status XEnableAccessControl(Display *d) { (void)d; return Success; }
Status XDisableAccessControl(Display *d) { (void)d; return Success; }
int XSetCloseDownMode(Display *d, int m) { (void)d; (void)m; return 0; }
int XAddHost(Display *d, XHostAddress *h) { (void)d;(void)h; return 0; }
int XRemoveHost(Display *d, XHostAddress *h) { (void)d;(void)h; return 0; }

/* ---------------- 高频关键函数（不能是空桩） ---------------- */
/* GTK/cairo 对返回的数据调 XFree；XFree 必须是真 free */
int XFree(void *p) { free(p); return 0; }
/* 文本属性转换：报「不支持」让调用方走回退，不能返回 Success(0) 否则解引用空列表 */
int XmbTextPropertyToTextList(Display *d, const XTextProperty *tp, char ***l, int *n) {
    (void)d; (void)tp; if (l) *l = NULL; if (n) *n = 0; return XLocaleNotSupported;
}
int Xutf8TextPropertyToTextList(Display *d, const XTextProperty *tp, char ***l, int *n) {
    (void)d; (void)tp; if (l) *l = NULL; if (n) *n = 0; return XLocaleNotSupported;
}
/* gdk-x11 拿 xcb 连接：给个非空假指针，后续 xcb_* 全是空桩 */
void *XGetXCBConnection(Display *d) { return (void *)d; }
XModifierKeymap *XGetModifierMapping(Display *d) {
    (void)d;
    XModifierKeymap *m = (XModifierKeymap *)calloc(1, sizeof(XModifierKeymap));
    if (m) { m->max_keypermod = 8; m->modifiermap = (KeyCode *)calloc(64, sizeof(KeyCode)); }
    return m;
}
int XFreeModifiermap(XModifierKeymap *m) { if (m) free(m->modifiermap); free(m); return 0; }
int XQueryColors(Display *d, Colormap c, XColor *cols, int n) {
    (void)d; (void)c;
    for (int i = 0; i < n && cols; i++) { cols[i].red = 0; cols[i].green = 0; cols[i].blue = 0; cols[i].flags = DoRed | DoGreen | DoBlue; }
    return 0;
}
Status XGetWMNormalHints(Display *d, Window w, XSizeHints *h, long *sup) {
    (void)d; (void)w; (void)h; if (sup) *sup = 0; return 0;
}
void XSetWMNormalHints(Display *d, Window w, XSizeHints *h) { (void)d; (void)w; (void)h; }
Status XGetClassHint(Display *d, Window w, XClassHint *h) {
    (void)d; (void)w; if (h) { h->res_name = NULL; h->res_class = NULL; } return 0;
}
int XSetClassHint(Display *d, Window w, XClassHint *h) { (void)d; (void)w; (void)h; return 0; }
long XMaxRequestSize(Display *d) { (void)d; return 65535; }
long XExtendedMaxRequestSize(Display *d) { (void)d; return 0; }
unsigned long XNextRequest(Display *d) { (void)d; return 1; }
unsigned long XLastKnownRequestProcessed(Display *d) { (void)d; return 1; }
int XMissingExtension(Display *d, const char *n) { (void)d; (void)n; return 0; }
Bool XCheckMaskEvent(Display *d, long mask, XEvent *e) { (void)d; (void)mask; (void)e; return False; }
int XPutBackEvent(Display *d, XEvent *e) { (void)d; (void)e; return 0; }
Bool XGetEventData(Display *d, XGenericEventCookie *c) { (void)d; (void)c; return False; }
void XFreeEventData(Display *d, XGenericEventCookie *c) { (void)d; (void)c; }

