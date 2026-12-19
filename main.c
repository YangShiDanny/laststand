/*
 * Last Stand - raylib C 复刻版
 * 素材：随包携带现有 SVG，开窗口前用 rsvg-convert 转到 assets/cache 下的 PNG 再加载
 * 玩法参数逐项对齐 pygame 版 main.py（逻辑 800x600 / 60FPS）
 */
/* ---- socket 平台抽象：winsock2.h 必须在 raylib.h(内含 windows.h) 之前 ---- */
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
/* 只取系统时间/睡眠，避免 GDI/user 的 Rectangle/CloseWindow/LoadImage/DrawText
 * 与 raylib.h 同名符号冲突 */
#ifndef NOGDI
#define NOGDI
#endif
#ifndef NOUSER
#define NOUSER
#endif
#include <windows.h>       /* QueryPerformanceCounter / Sleep */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <direct.h>        /* _mkdir */
#include <process.h>       /* _getpid */
typedef SOCKET net_socket_t;
typedef int net_socklen_t;
#define NET_INVALID_SOCKET INVALID_SOCKET
#define NET_CLOSE(s)       closesocket(s)
#define NET_SLEEP_MS(ms)   Sleep(ms)
#define NET_GETPID()       _getpid()
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <fcntl.h>
#include <unistd.h>
typedef int net_socket_t;
typedef socklen_t net_socklen_t;
#define NET_INVALID_SOCKET (-1)
#define NET_CLOSE(s)       close(s)
#define NET_SLEEP_MS(ms)   usleep((ms) * 1000)
#define NET_GETPID()       getpid()
#endif
#include <stdint.h>
#include <errno.h>
#include "raylib.h"
#include "rlgl.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#define LOGICAL_W 800.0f
#define LOGICAL_H 600.0f
/* scratch 舞台=480×360，玩家在一屏里看到的世界范围就是它。逻辑分辨率保持
 * 800×600（HUD/准星布局不变），但世界层额外放大 WORLD_ZOOM=800/480=1.667，
 * 于是相机可见世界窗口=VIEW_W×VIEW_H=480×360，正好对齐 scratch，画面元素更大。
 * 鼠标坐标 / 相机 clamp / 背景反解都要同步除这个系数。 */
#define VIEW_W 480.0f
#define VIEW_H 360.0f
#define WORLD_ZOOM (LOGICAL_W / VIEW_W)
/* 地图尺寸对齐 mmo「死亡公路」：边界 X∈[-750,750] Y∈[-479,479] → 1500×958。
 * 世界坐标原点在左上角；mmo 中心(0,0)是障碍车辆，出生点挪到下方公路 (750,560)。 */
#define WORLD_W 1500.0f
#define WORLD_H 958.0f
/* mmo 碰撞：玩家用矩形碰撞箱（mmo「玩家移动碰撞箱」34.61×19.84，
 * 按士兵视觉高 64 换算 → 约 24×14），空气墙=矩形世界边界，分步移动防穿墙。 */
#define PLAYER_HIT_W 24.0f
#define PLAYER_HIT_H 14.0f
#define MOVE_STEP_MAX 6.0f     /* 分步移动单步最大距离（< 碰撞箱尺寸） */
/* 出生点：死亡公路地图中心区域是障碍（车辆），挪到下方公路空地 (750,560) */
#define SPAWN_X 750.0f
#define SPAWN_Y 560.0f
/* 地图三张 SVG 共享同一套原始坐标系，但画布 viewBox 尺寸不同：
 * 视觉 867.21321×516.59931、碰撞 805.22446×501、空气墙 798.23324×471.0858。
 * 世界按"视觉 SVG 铺满 0..WORLD_W×0..WORLD_H"定义，所以碰撞图必须换算回视觉坐标系
 * 再采样，否则同一障碍在视觉/碰撞里位置错开（碰撞整体偏移几像素）。 */
#define VIS_VB_W 867.21321f
#define VIS_VB_H 516.59931f
#define COL_VB_W 805.22446f
#define COL_VB_H 501.0f
#define FPS 60
#define MAX_WEAPONS 24
#define MAX_BULLETS 1024
#define MAX_FX 1024

/* ---- 参数（对齐 main.py）---- */
#define RECOIL_PUSH 12.0f
#define GUN_SCALE  0.72f   /* 枪与手统一缩放：原图相对士兵过大 */
#define HAND_FWD   6.0f    /* 握把相对玩家中心的前移（逻辑像素） */
#define HAND_Y     4.0f
#define CROSS_RISE 32.0f
#define CROSS_ARM_BASE 8.0f
#define CROSS_ARM_KICK 16.0f
#define CROSS_GAP_BASE 5.0f
#define CROSS_GAP_KICK 9.0f
#define CAMERA_DAMP 5.0f   /* 镜头阻尼系数，越小越“拖尾” */
#define ADS_CAM_K   1.6f   /* 开镜：镜头跟随鼠标偏移的倍数，鼠标越靠边看得越远 */
#define ADS_CAM_MAX 0.44f  /* 开镜偏移上限（屏宽/高比例），玩家最多移到屏幕边缘附近 */

/* ---- 联机参数 ----
 * 一台电脑开多个实例：所有实例绑定同一端口并加入同一 UDP 组播组，
 * 组播包会被本机所有加入该组的 socket 收到 → 天然“同一个房间”，无需大厅。
 * --room N 只是换端口，方便开多个互不相干的房间。 */
#define NET_MCAST_ADDR  "239.255.42.99"
#define NET_PORT_BASE   5555
#define NET_ROOM_MAX    200
#define NET_MAGIC       0x4C535431u   /* 'LST1' */
#define NET_MAX_REMOTE  16
#define NET_TIMEOUT     2.5f          /* 超过该秒数没收到心跳就移除玩家 */
#define NET_SEND_EVERY  2             /* 每 2 帧广播一次状态（30Hz） */

#define CLR_GRID     ((Color){34, 38, 46, 255})
#define CLR_BG       ((Color){24, 26, 32, 255})
#define CLR_WHITE    ((Color){245, 245, 240, 255})
#define CLR_BLACK    ((Color){10, 10, 12, 255})

/* ---- 小工具 ---- */
static float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
static float randf(float a, float b) { return a + (float)rand() / (float)RAND_MAX * (b - a); }
static Vector2 V2(float x, float y) { Vector2 v = {x, y}; return v; }
static Vector2 vadd(Vector2 a, Vector2 b) { return V2(a.x + b.x, a.y + b.y); }
static Vector2 vsub(Vector2 a, Vector2 b) { return V2(a.x - b.x, a.y - b.y); }
static Vector2 vmul(Vector2 a, float s) { return V2(a.x * s, a.y * s); }
static float vlen2(Vector2 a) { return a.x * a.x + a.y * a.y; }
static float vdot(Vector2 a, Vector2 b) { return a.x * b.x + a.y * b.y; }
static Vector2 vnorm(Vector2 a) {
    float l = sqrtf(vlen2(a));
    return l > 1e-6f ? V2(a.x / l, a.y / l) : V2(1, 0);
}
static Color cmul(Color c, float a) {
    a = clampf(a, 0, 1);
    return (Color){(unsigned char)(c.r * a), (unsigned char)(c.g * a),
                   (unsigned char)(c.b * a), 255};
}

/* ---- 碰撞：对齐 mmo「地图空气墙 + 地图碰撞箱 + 玩家移动碰撞箱」----
 * mmo 用矩形空气墙做边界、地图碰撞箱造型做像素障碍（touching 非透明像素）、
 * 玩家矩形碰撞箱分步推进，每步检测撞墙即回退该轴。
 * 这里碰撞箱 PNG 的 alpha≥128 像素=障碍，按世界比例拉伸采样。 */
static unsigned char *g_col_mask = NULL;   /* 1=障碍 0=可通行（collision_init 填充） */
static int g_col_w = 0, g_col_h = 0;

/* 世界坐标是否落在障碍像素上（边界外也算墙）。
 * 关键：碰撞 SVG 的 viewBox(805×501) 和视觉 SVG(867×517) 不同但共享原始坐标系，
 * 世界按视觉图铺满定义，所以先把世界坐标换算回"视觉原始坐标"，再按比例定位碰撞 PNG 像素。
 * 若直接用 wx/WORLD_W*g_col_w（假设碰撞图也铺满世界），同一障碍会整体偏移几像素。 */
static int world_solid(float wx, float wy) {
    if (wx < 0 || wy < 0 || wx >= WORLD_W || wy >= WORLD_H) return 1;
    if (!g_col_mask) return 0;   /* 未加载时退化为无像素障碍 */
    int px = (int)(wx / WORLD_W * (VIS_VB_W / COL_VB_W) * g_col_w);
    int py = (int)(wy / WORLD_H * (VIS_VB_H / COL_VB_H) * g_col_h);
    if (px < 0) px = 0;
    if (px >= g_col_w) px = g_col_w - 1;
    if (py < 0) py = 0;
    if (py >= g_col_h) py = g_col_h - 1;
    return g_col_mask[py * g_col_w + px];
}
/* 玩家 AABB（中心 p，半宽 hw/半高 hh）是否碰到障碍：采样四角+四边中点+中心 */
static int aabb_blocked(Vector2 p, float hw, float hh) {
    const float xs[3] = {p.x - hw, p.x, p.x + hw};
    const float ys[3] = {p.y - hh, p.y, p.y + hh};
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++)
            if (world_solid(xs[i], ys[j])) return 1;
    return 0;
}
static Vector2 collide_airwall(Vector2 p, float half_w, float half_h) {
    p.x = clampf(p.x, half_w, WORLD_W - half_w);
    p.y = clampf(p.y, half_h, WORLD_H - half_h);
    return p;
}
static int aabb_in_bounds(Vector2 p, float hw, float hh) {
    return p.x >= hw && p.x <= WORLD_W - hw && p.y >= hh && p.y <= WORLD_H - hh;
}
/* 斜面绕行探测：axis(0=x,1=y) 主方向被挡时，沿另一轴 ±探测距离找一个能让主方向通行的一侧。
 * 返回 +1/-1（侧移方向），0=两侧都绕不过（真死角）。探测距离取玩家碰撞箱数倍，
 * 足以跨过薄障碍；主方向每步仍只侧移一个 step（速度大小与前进相同）。 */
static int slide_direction(Vector2 pos, int axis, float axis_step, float hw, float hh) {
    float probe = fmaxf(40.0f, (axis == 0 ? hh : hw) * 6.0f);
    for (int s = -1; s <= 1; s += 2) {
        Vector2 side = pos;
        if (axis == 0) side.y += s * probe; else side.x += s * probe;
        if (!aabb_in_bounds(side, hw, hh) || aabb_blocked(side, hw, hh)) continue;
        Vector2 after = side;
        if (axis == 0) after.x += axis_step; else after.y += axis_step;
        if (aabb_in_bounds(after, hw, hh) && !aabb_blocked(after, hw, hh)) return s;
    }
    return 0;
}
/* 分步移动：把一帧位移拆成若干小步，逐步解算空气墙+像素障碍，避免高速穿墙。
 * 撞墙不"卡死"而是"绕"：每个子步独立逐轴尝试——x 不能动就只动 y，y 不能动就只动 x。
 * 若纯单轴前进被斜面墙挡住（另一轴本无输入），则按 slide_direction 侧移一个 step，
 * 速度大小与前进相同（把被挡轴的速度转到侧向），绕开斜面而不是停住。
 * 关键：绝不能改 step 本身（原实现 step.x=0 会让该轴在本帧剩余子步里再也不尝试）。 */
static Vector2 move_with_collision(Vector2 pos, Vector2 delta, Vector2 *vel) {
    float dist = sqrtf(vlen2(delta));
    int steps = (int)ceilf(dist / MOVE_STEP_MAX);
    if (steps < 1) steps = 1;
    Vector2 step = vmul(delta, 1.0f / steps);
    float hw = PLAYER_HIT_W * 0.5f, hh = PLAYER_HIT_H * 0.5f;
    for (int i = 0; i < steps; i++) {
        int want_x = (step.x != 0), want_y = (step.y != 0);
        float vx = vel ? vel->x : 0, vy = vel ? vel->y : 0;
        int x_moved = 0, y_moved = 0, slid = 0, slide_sign = 0;
        if (want_x) {
            float nx = pos.x + step.x;
            if (aabb_in_bounds(V2(nx, pos.y), hw, hh) && !aabb_blocked(V2(nx, pos.y), hw, hh)) {
                pos.x = nx; x_moved = 1;
            }
        }
        if (want_y) {
            float ny = pos.y + step.y;
            if (aabb_in_bounds(V2(pos.x, ny), hw, hh) && !aabb_blocked(V2(pos.x, ny), hw, hh)) {
                pos.y = ny; y_moved = 1;
            }
        }
        /* 绕行：仅当纯单轴前进被挡（另一轴无输入）时触发；斜向输入时另一轴本就在滑，不重复处理 */
        if (want_x && !x_moved && !want_y) {
            slide_sign = slide_direction(pos, 0, step.x, hw, hh);
            if (slide_sign != 0) {
                float ny = pos.y + slide_sign * fabsf(step.x);
                if (aabb_in_bounds(V2(pos.x, ny), hw, hh) && !aabb_blocked(V2(pos.x, ny), hw, hh)) {
                    pos.y = ny; y_moved = 1; slid = 1;
                }
            }
        } else if (want_y && !y_moved && !want_x) {
            slide_sign = slide_direction(pos, 1, step.y, hw, hh);
            if (slide_sign != 0) {
                float nx = pos.x + slide_sign * fabsf(step.y);
                if (aabb_in_bounds(V2(nx, pos.y), hw, hh) && !aabb_blocked(V2(nx, pos.y), hw, hh)) {
                    pos.x = nx; x_moved = 1; slid = 1;
                }
            }
        }
        if (vel) {
            if (slid) {
                /* 速度大小保持，方向转到绕行的那一轴 */
                if (want_x) { vel->x = 0; vel->y = slide_sign * fabsf(vx); }
                else        { vel->y = 0; vel->x = slide_sign * fabsf(vy); }
            } else {
                if (want_x && !x_moved) vel->x = 0;   /* 只清被挡的轴，另一轴保留 */
                if (want_y && !y_moved) vel->y = 0;
            }
        }
    }
    return collide_airwall(pos, hw, hh);
}

/* ---- 贴图缓存：随包 SVG -> 本地 cache 下的 PNG -> raylib ----
 * 包里只放 SVG；开窗口之前先把全部 SVG 转进 assets/cache/，
 * 已生成且 SVG 没改过的直接复用缓存，下次启动不再转换。
 */
#define MAX_TEX 64
static Texture2D g_tex[MAX_TEX];
static int g_tex_n = 0;
static char g_tex_name[MAX_TEX][64];   /* 固定数组，避免 strdup 泄漏（无需退出 free） */
static char g_cache_dir[512] = "";
/* 每张枪贴图自动检测的枪口位置（纹理归一化坐标），由 alpha 通道最右端算出 */
static float g_tex_muzzle_x[MAX_TEX], g_tex_muzzle_y[MAX_TEX];
static int g_map_tex = -1;   /* 死亡公路地图背景纹理索引 */

static const char *ASSET_FILES[] = {
    "soldier",
    "gun_m200", "gun_m200_bolt1", "gun_m200_bolt2", "gun_m200_bolt3",
    "gun_m200_bolt4", "gun_m200_bolt5", "gun_m200_bolt6", "gun_m200_idle",
    "gun_type95", "gun_type95_modern", "gun_as50", "gun_as50_fire",
    "gun_mk18", "gun_akm", "gun_ar15", "gun_m249", "gun_g18c", "gun_g17",
    "gun_m14", "gun_saiga12", "gun_ump45", "gun_mp9", "gun_aa12", "gun_fn57",
    "map_deathroad",          /* mmo 死亡公路地图背景（铺满世界） */
    "map_deathroad_collision",/* mmo 碰撞箱：alpha 非透明=障碍，做像素级碰撞 */
};

/* ---- 地图像素碰撞：碰撞箱 PNG 的 alpha 通道按世界比例拉伸 ----
 * 位图变量与检测函数已在碰撞区（文件前部）声明。 */
static void collision_init(const char *dir) {
    (void)dir;   /* 缓存目录已在 g_cache_dir */
    char png[1024];
    snprintf(png, sizeof(png), "%s/map_deathroad_collision.png", g_cache_dir);
    Image im = LoadImage(png);
    if (!im.data) { fprintf(stderr, "[warn] 碰撞箱加载失败: %s\n", png); return; }
    Color *px = LoadImageColors(im);
    g_col_w = im.width; g_col_h = im.height;
    g_col_mask = (unsigned char *)malloc((size_t)g_col_w * g_col_h);
    int solid = 0;
    for (int i = 0; i < g_col_w * g_col_h; i++) {
        g_col_mask[i] = (px[i].a >= 128) ? 1 : 0;
        solid += g_col_mask[i];
    }
    UnloadImageColors(px);
    UnloadImage(im);
    printf("[collision] 障碍位图 %dx%d 障碍像素=%d\n", g_col_w, g_col_h, solid);
}

/* 出生点兜底：SPAWN 若落在障碍里（地图改动/像素对齐后可能发生），
 * 从 SPAWN 出发按半径递增、角度扫描，找玩家 AABB 完全不碰障碍的最近点。 */
static Vector2 safe_spawn(void) {
    float hw = PLAYER_HIT_W * 0.5f, hh = PLAYER_HIT_H * 0.5f;
    Vector2 base = V2(SPAWN_X, SPAWN_Y);
    if (!aabb_blocked(base, hw, hh)) return base;
    for (float r = 8.0f; r <= 400.0f; r += 8.0f) {
        for (int k = 0; k < 72; k++) {
            float a = k * (2.0f * PI / 72.0f);
            Vector2 p = V2(base.x + cosf(a) * r, base.y + sinf(a) * r);
            if (aabb_in_bounds(p, hw, hh) && !aabb_blocked(p, hw, hh)) return p;
        }
    }
    return base;   /* 极端情况：实在找不到就返回原点，由逐轴解算推出去 */
}

static void cache_init(const char *dir) {
    snprintf(g_cache_dir, sizeof(g_cache_dir), "%s/cache", dir);
#ifdef _WIN32
    _mkdir(g_cache_dir);        /* 已存在时忽略 EEXIST */
#else
    mkdir(g_cache_dir, 0755);
#endif
}
static int find_svg(const char *dir, const char *file, char *out, size_t cap) {
    snprintf(out, cap, "%s/%s.svg", dir, file);
    if (FileExists(out)) return 1;
    snprintf(out, cap, "python_backup/assets/%s.svg", file);
    return FileExists(out);
}
static void svg_to_png(const char *svg, const char *png) {
    char cmd[2048];
    snprintf(cmd, sizeof(cmd), "rsvg-convert -z 3 '%s' -o '%s'", svg, png);
    if (system(cmd) != 0) fprintf(stderr, "[warn] SVG 转换失败: %s\n", svg);
}
static int assets_prepare(const char *dir) {
    cache_init(dir);
    int made = 0, total = 0;
    for (unsigned int i = 0; i < sizeof(ASSET_FILES) / sizeof(ASSET_FILES[0]); i++) {
        char svg[512], png[1024];
        if (!find_svg(dir, ASSET_FILES[i], svg, sizeof(svg))) {
            fprintf(stderr, "[warn] 找不到 SVG 源: %s/%s.svg\n", dir, ASSET_FILES[i]);
            continue;
        }
        total++;
        snprintf(png, sizeof(png), "%s/%s.png", g_cache_dir, ASSET_FILES[i]);
        if (!FileExists(png) || GetFileModTime(svg) > GetFileModTime(png)) {
            svg_to_png(svg, png);
            made++;
        }
    }
    printf("[assets] 缓存目录=%s 新生成=%d/%d\n", g_cache_dir, made, total);
    return made;
}

static int tex_find(const char *name) {
    for (int i = 0; i < g_tex_n; i++)
        if (strcmp(g_tex_name[i], name) == 0) return i;
    return -1;
}
/* 从纹理 alpha 通道检测枪口（归一化坐标）。
 * 枪管特征：位于右半区、是一段细长的水平部分（列像素跨度小）；握把/弹匣宽且靠下。
 * 算法：右半区里逐列统计非空像素的垂直跨度，取跨度最小的一批列中 x 最大者，
 * 其像素 y 中心即枪口。这样长枪命中右端枪管、手枪命中左上枪管而不会误中握把。 */
static void detect_muzzle(Image *img, int idx) {
    g_tex_muzzle_x[idx] = 0.92f;   /* 兜底 */
    g_tex_muzzle_y[idx] = 0.30f;
    if (!img->data || img->format != PIXELFORMAT_UNCOMPRESSED_R8G8B8A8) return;
    unsigned char *d = (unsigned char *)img->data;
    int w = img->width, h = img->height;
    int x0 = w / 2;                       /* 只看右半区 */
    int thin = h / 3;                     /* “细”判定：跨度 < 1/3 高 */
    int best_x = -1; long best_sum_y = 0; int best_n = 0;
    for (int x = w - 1; x >= x0; x--) {
        long sum_y = 0; int n = 0, ylo = h, yhi = -1;
        for (int y = 0; y < h; y++) {
            if (d[(y * w + x) * 4 + 3] > 64) {
                if (n == 0) ylo = y;
                yhi = y; sum_y += y; n++;
            }
        }
        if (n == 0) continue;
        if ((yhi - ylo) < thin) { best_x = x; best_sum_y = sum_y; best_n = n; break; }
    }
    /* 没找到细列（极端情况）就退化成最右非空列 */
    if (best_x < 0) {
        for (int y = 0; y < h; y++) {
            for (int x = w - 1; x >= x0; x--) {
                if (d[(y * w + x) * 4 + 3] > 64) {
                    best_x = x; best_sum_y = y; best_n = 1; break;
                }
            }
            if (best_x >= 0) break;
        }
    }
    /* 手枪：握把斜向右下，最右细列是握把尖端(y>0.7)。改在上半区找枪管右端 */
    if (best_x >= 0 && best_n > 0 && best_sum_y / best_n > 0.7f * h) {
        int top_x = -1; long top_sum = 0; int top_n = 0;
        int ycap = (int)(0.6f * h);
        for (int x = w - 1; x >= x0; x--) {
            long sum_y = 0; int n = 0;
            for (int y = 0; y < ycap; y++)
                if (d[(y * w + x) * 4 + 3] > 64) { sum_y += y; n++; }
            if (n > 0) { top_x = x; top_sum = sum_y; top_n = n; break; }
        }
        if (top_x >= 0) { best_x = top_x; best_sum_y = top_sum; best_n = top_n; }
    }
    if (best_x >= 0 && best_n > 0) {
        g_tex_muzzle_x[idx] = (float)best_x / (float)w;
        g_tex_muzzle_y[idx] = (float)best_sum_y / (float)best_n / (float)h;
    }
}

static int tex_load(const char *dir, const char *file) {
    int idx = tex_find(file);
    if (idx >= 0) return idx;
    if (g_tex_n >= MAX_TEX) return -1;
    if (!g_cache_dir[0]) cache_init(dir);   /* 兜底：直接调用时也能工作 */

    char svg[512], png[1024];
    if (!find_svg(dir, file, svg, sizeof(svg))) {
        fprintf(stderr, "[warn] 找不到 SVG 源: %s/%s.svg\n", dir, file);
        snprintf(g_tex_name[g_tex_n], sizeof(g_tex_name[g_tex_n]), "%s", file);
        g_tex[g_tex_n] = (Texture2D){0};
        return g_tex_n++;
    }
    snprintf(png, sizeof(png), "%s/%s.png", g_cache_dir, file);
    if (!FileExists(png) || GetFileModTime(svg) > GetFileModTime(png))
        svg_to_png(svg, png);               /* 兜底：缓存缺失/过期时补生成 */

    Image img = LoadImage(png);
    if (img.data == NULL) {
        fprintf(stderr, "[warn] 缓存 PNG 加载失败: %s\n", png);
        snprintf(g_tex_name[g_tex_n], sizeof(g_tex_name[g_tex_n]), "%s", file);
        g_tex[g_tex_n] = (Texture2D){0};
        return g_tex_n++;
    }
    detect_muzzle(&img, g_tex_n);
    g_tex[g_tex_n] = LoadTextureFromImage(img);
    SetTextureFilter(g_tex[g_tex_n], TEXTURE_FILTER_ANISOTROPIC_16X);
    UnloadImage(img);
    snprintf(g_tex_name[g_tex_n], sizeof(g_tex_name[g_tex_n]), "%s", file);
    return g_tex_n++;
}

/* ---- 音效：从 mmo联机抢占2.0.sb3 提取，assets/sfx 下为 16bit/44.1k 单声道 PCM WAV ---- */
typedef enum {
    SFX_FIRE_M200,
    SFX_FIRE_MK18_1, SFX_FIRE_MK18_2,
    SFX_FIRE_AK47_1, SFX_FIRE_AK47_2,
    SFX_FIRE_G18C_1, SFX_FIRE_G18C_2,
    SFX_FIRE_AR50_1, SFX_FIRE_AR50_2,
    SFX_FIRE_MP5_1, SFX_FIRE_MP5_2,
    SFX_FIRE_SAIGA12, SFX_FIRE_M870, SFX_FIRE_SR, SFX_FIRE_DMR,
    SFX_FIRE_SMG_1, SFX_FIRE_SMG_2,
    SFX_FIRE_RIFLE_1, SFX_FIRE_RIFLE_2,
    SFX_FIRE_HEAVY_SR, SFX_FIRE_FULLPOWER_1, SFX_FIRE_FULLPOWER_2,
    SFX_FIRE_SILENCED_1, SFX_FIRE_SILENCED_2,
    SFX_FIRE_DEAGLE_1, SFX_FIRE_DEAGLE_2, SFX_FIRE_HG_LIGHT,
    SFX_RELOAD_PISTOL, SFX_RELOAD_AK, SFX_RELOAD_SNIPER, SFX_RELOAD_M200,
    SFX_RELOAD_G18C, SFX_RELOAD_SMG, SFX_RELOAD_MP5, SFX_RELOAD_AR,
    SFX_RELOAD_SHOTGUN, SFX_RELOAD_SAIGA12, SFX_RELOAD_TACTICAL,
    SFX_BOLT_1, SFX_BOLT_2, SFX_HIT, SFX_SCOPE,
    SFX_UI_SELECT, SFX_UI_CLICK, SFX_EXPLODE,
    SFX_COUNT
} SfxId;

static const char *g_sfx_files[SFX_COUNT] = {
    "fire_m200",
    "fire_mk18_1", "fire_mk18_2",
    "fire_ak47_1", "fire_ak47_2",
    "fire_g18c_1", "fire_g18c_2",
    "fire_ar50_1", "fire_ar50_2",
    "fire_mp5_1", "fire_mp5_2",
    "fire_saiga12", "fire_m870", "fire_sr", "fire_dmr",
    "fire_smg_1", "fire_smg_2",
    "fire_rifle_1", "fire_rifle_2",
    "fire_heavy_sr", "fire_fullpower_1", "fire_fullpower_2",
    "fire_silenced_1", "fire_silenced_2",
    "fire_deagle_1", "fire_deagle_2", "fire_hg_light",
    "reload_pistol", "reload_ak", "reload_sniper", "reload_m200",
    "reload_g18c", "reload_smg", "reload_mp5", "reload_ar",
    "reload_shotgun", "reload_saiga12", "reload_tactical",
    "bolt_1", "bolt_2", "hit", "scope",
    "ui_select", "ui_click", "explode",
};
static Sound g_sfx[SFX_COUNT];
static int g_sfx_loaded = 0;
static int g_sfx_ready = 0;

static void sfx_init(const char *dir) {
    InitAudioDevice();
    if (!IsAudioDeviceReady()) {
        /* 无声卡环境（CI/无音频设备）静默降级，不影响画面与联机 */
        return;
    }
    char path[1024];
    for (int i = 0; i < SFX_COUNT; i++) {
        snprintf(path, sizeof(path), "%s/sfx/%s.wav", dir, g_sfx_files[i]);
        if (FileExists(path)) {
            g_sfx[i] = LoadSound(path);
            g_sfx_loaded++;
        }
    }
    g_sfx_ready = 1;
}
static void sfx_play(int id) {
    if (!g_sfx_ready || id < 0 || id >= SFX_COUNT) return;
    if (g_sfx[id].frameCount > 0) PlaySound(g_sfx[id]);
}
static void sfx_close(void) {
    if (g_sfx_ready) {
        for (int i = 0; i < SFX_COUNT; i++)
            if (g_sfx[i].frameCount > 0) UnloadSound(g_sfx[i]);
        CloseAudioDevice();
    }
    g_sfx_ready = 0; g_sfx_loaded = 0;
}

/* ---- 枪械 ---- */
typedef struct {
    const char *name;
    int frames[8];
    int nframes;
    float logical_h;           /* 精灵逻辑高度：M200=28，其余=38（不依赖数组顺序） */
    float pivot_x, pivot_y;
    float muzzle_ratio;
    int mag_size, ammo;
    float reload_duration, reload_timer;
    int reloading;
    float fire_interval, cooldown;
    float bullet_speed, damage, spread_deg;
    int pellets;
    float bullet_life, bullet_radius;
    int auto_fire, no_reload, tracer;
    float shake;
    int muzzle_fx;             /* 0=flash 1=battery */
    int sfx_fire[2];           /* 交替播放的两段开火音效 */
    int sfx_reload;            /* 换弹音效 */
    int sfx_fire_toggle;
} Gun;

static Gun g_guns[MAX_WEAPONS];
static int g_nguns = 0;

static Gun *gun_add(const char *name, int nframes, const int *frames, float logical_h,
                    float px, float py, float muzzle, int mag,
                    float reload, float interval, float speed, float dmg,
                    float spread, int pellets, int auto_fire, int no_reload,
                    int tracer, float shake, int fx) {
    Gun *g = &g_guns[g_nguns++];
    memset(g, 0, sizeof(*g));
    g->name = name;
    g->nframes = nframes;
    g->logical_h = logical_h > 0 ? logical_h : 38.0f;
    for (int i = 0; i < nframes && i < 8; i++) g->frames[i] = frames[i];
    g->pivot_x = px; g->pivot_y = py;
    g->muzzle_ratio = muzzle;
    g->mag_size = mag; g->ammo = mag;
    g->reload_duration = reload;
    g->fire_interval = interval;
    g->bullet_speed = speed; g->damage = dmg; g->spread_deg = spread;
    g->pellets = pellets > 0 ? pellets : 1;
    g->bullet_life = 1.5f;
    g->bullet_radius = 4.0f;
    g->auto_fire = auto_fire; g->no_reload = no_reload;
    g->tracer = tracer; g->shake = shake; g->muzzle_fx = fx;
    g->sfx_fire[0] = -1; g->sfx_fire[1] = -1; g->sfx_reload = -1;
    return g;
}

/* 给最后加入的枪绑定音效（复用枪械素材名 → sb3 音效名） */
static void gun_bind_sfx(int f0, int f1, int reload) {
    if (g_nguns <= 0) return;
    Gun *g = &g_guns[g_nguns - 1];
    g->sfx_fire[0] = f0; g->sfx_fire[1] = f1; g->sfx_reload = reload;
}

/* ---- 子弹 ---- */
typedef struct {
    Vector2 pos, vel;
    float life;
    int from_player;
    float radius, damage;
    int tracer;
} Bullet;
static Bullet g_bullets[MAX_BULLETS];

/* ---- 特效 ---- */
typedef enum { FX_FLASH, FX_SPARK, FX_RING, FX_TRACER } FxKind;
typedef struct {
    FxKind kind;
    Vector2 pos, vel;
    Vector2 extra;   /* 语义随 kind 变：RING=扩散半径(extra.x)/TRACER=终点 p2/FLASH+SPARK 未用 */
    float age, life, size;
    Color color;
} Fx;
static Fx g_fx[MAX_FX];

/* ---- 血量 ---- */
#define MAX_HP          100
#define RESPAWN_TIME    2.0f

/* ---- 玩家 ---- */
typedef struct {
    Vector2 pos, vel, aim;   /* 后坐力直接改 pos，不做临时 kick 回弹 */
    float radius;
    int hp;
    Gun *gun;
    int weapon_index;
} Player;
static Player g_player;

/* ---- 联机数据结构 ---- */
/* 网络包全部用 uint32_t 字段 + 网络字节序，float 以位模式打包，跨平台/跨实例一致 */
typedef struct {
    uint32_t magic;      /* NET_MAGIC，防止误收其它 UDP 包 */
    uint32_t id;         /* 玩家唯一 ID */
    uint32_t x, y;       /* 位置（float 位模式，网络字节序） */
    uint32_t ax, ay;     /* 朝向 */
    uint32_t weapon_hp;  /* 高 16 位武器索引，低 16 位血量 */
    uint32_t fire_seq;   /* 开火序号：变化即代表开了一枪 */
    uint32_t mx, my;     /* 最近一次开火的枪口世界坐标（后坐力推动前） */
    uint32_t dx, dy;     /* 最近一次开火的方向 */
} NetState;

typedef struct {
    uint32_t id;
    Vector2 pos, aim;
    int weapon_index;
    int hp;
    uint32_t fire_seq;
    double last_seen;
    double hp_lock_until;   /* 本地命中预判扣血保护期，期间不被网络包覆盖血量 */
    int active;
} RemotePlayer;

/* ---- 全局状态 ---- */
static int g_weapon_index = 0;
static float g_cross_rise = 0, g_cross_kick = 0;
static float g_shake = 0;
static int g_prev_mouse_down = 0;
static int g_fullscreen = 0;
static int g_demo_mode = 0;
static Vector2 g_demo_aim = {700, 180};   /* --demo 下的固定瞄准点，验收可覆盖 */
static int g_walk_mode = 0;
static int g_walk_ticks = 0;
static int g_ads = 0;          /* 开镜（右键/C键）：镜头往鼠标方向平移，扩大视野 */
static int g_ads_forced = 0;   /* --ads 验收用：强制开镜 */
static Font g_font;
static int g_font_loaded = 0;

/* ---- 联机全局状态 ---- */
static int g_net_enabled = 1;
static net_socket_t g_net_sock = NET_INVALID_SOCKET;
static struct sockaddr_in g_net_dst;
static uint32_t g_net_id = 0;
static int g_net_room = 1;
static RemotePlayer g_remote[NET_MAX_REMOTE];
static uint32_t g_fire_seq = 0;
static Vector2 g_last_muzzle = {0, 0};
static Vector2 g_last_fire_dir = {1, 0};
static int g_net_tick = 0;

/* 动态分辨率：逻辑→物理 */
static float g_scale = 1.0f;
static int g_ox = 0, g_oy = 0;

/* 镜头：左上角世界坐标，平滑跟随玩家 */
static Vector2 g_camera = {0, 0};

/* 战斗反馈：受伤红闪 / 命中标记 / 死亡重生倒计时 */
static float g_damage_flash = 0, g_hit_marker = 0, g_dead_timer = 0;

static Vector2 mouse_logical(void);   /* 前向声明：camera_target 开镜时要读鼠标屏幕位置 */

static Vector2 camera_clamp(Vector2 c) {
    c.x = clampf(c.x, 0, WORLD_W - VIEW_W);
    c.y = clampf(c.y, 0, WORLD_H - VIEW_H);
    return c;
}
static Vector2 camera_target(void) {
    /* 顺着速度轻微前瞻，镜头跟手但不僵硬 */
    Vector2 look = vmul(g_player.vel, 10.0f);
    float l = sqrtf(vlen2(look));
    if (l > 70.0f) look = vmul(look, 70.0f / l);
    Vector2 focus = vadd(g_player.pos, look);
    if (g_ads) {
        /* 开镜：镜头焦点往鼠标方向平移，鼠标离屏幕中心越远、看到的范围越大。
         * 用相对屏幕中心的偏移乘倍数，限制上限避免玩家完全出画。
         * 鼠标是逻辑像素，转成世界单位要除 WORLD_ZOOM。 */
        Vector2 mo = vsub(mouse_logical(), V2(LOGICAL_W / 2, LOGICAL_H / 2));
        float ox = clampf(mo.x * ADS_CAM_K, -LOGICAL_W * ADS_CAM_MAX, LOGICAL_W * ADS_CAM_MAX);
        float oy = clampf(mo.y * ADS_CAM_K, -LOGICAL_H * ADS_CAM_MAX, LOGICAL_H * ADS_CAM_MAX);
        focus = vadd(focus, V2(ox / WORLD_ZOOM, oy / WORLD_ZOOM));
    }
    return camera_clamp(vsub(focus, V2(VIEW_W/2, VIEW_H/2)));
}
static void camera_snap(void) { g_camera = camera_target(); }
static void camera_step(float dt) {
    Vector2 target = camera_target();
    float a = 1.0f - expf(-CAMERA_DAMP * dt);
    g_camera = camera_clamp(vadd(g_camera, vmul(vsub(target, g_camera), a)));
}

/* 纯计算：给定渲染缓冲尺寸 → 缩放/偏移（便于无窗口自检） */
static void compute_viewport(int w, int h, float *scale, int *ox, int *oy) {
    *scale = fminf((float)w / LOGICAL_W, (float)h / LOGICAL_H);
    if (*scale < 0.1f) *scale = 0.1f;
    *ox = (int)((w - LOGICAL_W * *scale) * 0.5f);
    *oy = (int)((h - LOGICAL_H * *scale) * 0.5f);
}

static void update_viewport(void) {
    /* 用真实渲染缓冲尺寸（考虑 HiDPI / resize 后的 framebuffer） */
    compute_viewport(GetRenderWidth(), GetRenderHeight(), &g_scale, &g_ox, &g_oy);
}

static Vector2 g_mouse_override = {0, 0};  /* 自检用：非 0 时替代真实鼠标屏幕坐标 */
static Vector2 mouse_logical(void) {
    if (g_mouse_override.x != 0 || g_mouse_override.y != 0) return g_mouse_override;
    if (g_demo_mode) return g_demo_aim;   /* 验收：固定瞄准点 */
    Vector2 m = GetMousePosition();
    return V2((m.x - g_ox) / g_scale, (m.y - g_oy) / g_scale);
}
static Vector2 mouse_world(void) {
    /* 逻辑屏幕坐标 → 世界坐标：先除放大系数得到世界窗口内偏移，再加相机左上角 */
    return vadd(vmul(mouse_logical(), 1.0f / WORLD_ZOOM), g_camera);
}

/* ---- 字体码点自动收集（覆盖 HUD 里的中文）---- */
static int collect_codepoints(const char *text, int *out, int cap) {
    int n = 0;
    for (int i = 32; i < 127; i++) if (n < cap) out[n++] = i;
    const unsigned char *p = (const unsigned char *)text;
    while (*p && n < cap) {
        int cp = 0, len = 0;
        if (*p < 0x80) { cp = *p; len = 1; }
        else if ((*p & 0xE0) == 0xC0) { cp = ((*p & 0x1F) << 6) | (p[1] & 0x3F); len = 2; }
        else if ((*p & 0xF0) == 0xE0) { cp = ((*p & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F); len = 3; }
        else { p++; continue; }
        if (cp > 127) {
            int dup = 0;
            for (int j = 0; j < n; j++) if (out[j] == cp) { dup = 1; break; }
            if (!dup) out[n++] = cp;
        }
        p += len;
    }
    return n;
}

/* ============================================================
 * 初始化
 * ============================================================ */
static void init_weapons(const char *asset_dir) {
    /* M200 拉栓 7 帧 */
    int m200[7], nm = 0;
    m200[nm++] = tex_load(asset_dir, "gun_m200");
    const char *bolts[] = {"gun_m200_bolt1", "gun_m200_bolt2", "gun_m200_bolt3",
                           "gun_m200_bolt4", "gun_m200_bolt5", "gun_m200_bolt6"};
    for (int i = 0; i < 6; i++) m200[nm++] = tex_load(asset_dir, bolts[i]);
    gun_add("M200", nm, m200, 28.0f, 0.22f, 0.70f, 0.80f, 5,
            1.15f, 0.85f, 1700, 85, 0.4f, 1, 0, 0, 1, 11.0f, 0);
    gun_bind_sfx(SFX_FIRE_M200, SFX_FIRE_M200, SFX_RELOAD_M200);

    /* 电池枪（另一把枪）：无装填、青色光圈 */
    int bat[1] = { tex_load(asset_dir, "gun_m200_idle") };
    gun_add("M200-Skin(电池)", 1, bat, 38.0f, 0.20f, 0.66f, 0.78f, 999,
            0.9f, 0.12f, 1300, 18, 1.8f, 1, 1, 1, 0, 3.0f, 1);
    gun_bind_sfx(SFX_FIRE_SILENCED_1, SFX_FIRE_SILENCED_2, -1);

/* 宏：新增单帧枪（name, 文件, 弹匣, 间隔, 速度, 伤害, 散布, 弹丸, 自动, 振动, tracer） */
/* 注：原 SciFi 后备与 AA12 重复用 gun_aa12，已移除，避免同一素材占两个武器槽 */
#define ADDG(name, file, mag, iv, sp, dmg, spr, pel, auto, shake, tr) \
    do { int fr[1] = { tex_load(asset_dir, file) }; \
         gun_add(name, 1, fr, 38.0f, 0.20f, 0.66f, 0.78f, mag, 1.0f, iv, sp, dmg, spr, pel, auto, 0, tr, shake, 0); } while (0)

    ADDG("Type-95",     "gun_type95",        30, 0.11f, 1250, 20, 1.6f, 1, 1, 4.0f, 0);
    ADDG("Type-95现代", "gun_type95_modern", 30, 0.10f, 1300, 21, 1.4f, 1, 1, 4.0f, 0);
    ADDG("AS50",        "gun_as50",          10, 1.00f, 1900, 95, 0.3f, 1, 0, 12.0f, 1);
    ADDG("AS50开火",    "gun_as50_fire",     10, 1.00f, 1900, 95, 0.3f, 1, 0, 12.0f, 1);
    ADDG("MK18",        "gun_mk18",          30, 0.10f, 1300, 22, 1.3f, 1, 1, 4.5f, 0);
    ADDG("AKM",         "gun_akm",           30, 0.11f, 1250, 24, 1.8f, 1, 1, 5.0f, 0);
    ADDG("AR15",        "gun_ar15",          30, 0.09f, 1350, 20, 1.2f, 1, 1, 4.0f, 0);
    ADDG("M249",        "gun_m249",         100, 0.07f, 1200, 18, 2.4f, 1, 1, 5.5f, 0);
    ADDG("G18C",        "gun_g18c",          18, 0.07f, 1100, 15, 2.2f, 1, 1, 3.0f, 0);
    ADDG("G17",         "gun_g17",           17, 0.14f, 1150, 18, 1.8f, 1, 0, 3.0f, 0);
    ADDG("M14",         "gun_m14",           20, 0.20f, 1400, 30, 1.0f, 1, 0, 6.0f, 0);
    ADDG("Saiga12",     "gun_saiga12",        8, 0.35f, 1000, 12, 6.0f, 6, 0, 9.0f, 0);
    ADDG("UMP45",       "gun_ump45",         25, 0.10f, 1150, 19, 1.7f, 1, 1, 4.0f, 0);
    ADDG("MP9",         "gun_mp9",           30, 0.065f,1200, 14, 2.0f, 1, 1, 3.0f, 0);
    ADDG("AA12",        "gun_aa12",          12, 0.28f, 1050, 11, 6.5f, 7, 0, 9.5f, 0);
    ADDG("FN57",        "gun_fn57",          20, 0.09f, 1250, 16, 1.5f, 1, 1, 3.0f, 0);
#undef ADDG

    /* 武器 2..17 对应上面 ADDG 的顺序：开火(两段)/换弹音效 */
    static const int binds[16][3] = {
        {SFX_FIRE_RIFLE_1,   SFX_FIRE_RIFLE_2,   SFX_RELOAD_AR},       /* Type-95 */
        {SFX_FIRE_RIFLE_1,   SFX_FIRE_RIFLE_2,   SFX_RELOAD_TACTICAL}, /* Type-95现代 */
        {SFX_FIRE_AR50_1,    SFX_FIRE_AR50_2,    SFX_RELOAD_SNIPER},   /* AS50 */
        {SFX_FIRE_AR50_1,    SFX_FIRE_AR50_2,    SFX_RELOAD_SNIPER},   /* AS50开火 */
        {SFX_FIRE_MK18_1,    SFX_FIRE_MK18_2,    SFX_RELOAD_AR},       /* MK18 */
        {SFX_FIRE_AK47_1,    SFX_FIRE_AK47_2,    SFX_RELOAD_AK},       /* AKM */
        {SFX_FIRE_RIFLE_1,   SFX_FIRE_RIFLE_2,   SFX_RELOAD_AR},       /* AR15 */
        {SFX_FIRE_FULLPOWER_1,SFX_FIRE_FULLPOWER_2,SFX_RELOAD_TACTICAL},/* M249 */
        {SFX_FIRE_G18C_1,    SFX_FIRE_G18C_2,    SFX_RELOAD_G18C},     /* G18C */
        {SFX_FIRE_HG_LIGHT,  SFX_FIRE_DEAGLE_1,  SFX_RELOAD_PISTOL},   /* G17 */
        {SFX_FIRE_DMR,       SFX_FIRE_SR,        SFX_RELOAD_AR},       /* M14 */
        {SFX_FIRE_SAIGA12,   SFX_FIRE_SAIGA12,   SFX_RELOAD_SAIGA12},  /* Saiga12 */
        {SFX_FIRE_SMG_1,     SFX_FIRE_SMG_2,     SFX_RELOAD_SMG},      /* UMP45 */
        {SFX_FIRE_SMG_1,     SFX_FIRE_SMG_2,     SFX_RELOAD_SMG},      /* MP9 */
        {SFX_FIRE_M870,      SFX_FIRE_SAIGA12,   SFX_RELOAD_SHOTGUN},  /* AA12 */
        {SFX_FIRE_HG_LIGHT,  SFX_FIRE_DEAGLE_2,  SFX_RELOAD_PISTOL},   /* FN57 */
    };
    for (int i = 0; i < 16 && i + 2 < g_nguns; i++) {
        g_guns[i + 2].sfx_fire[0] = binds[i][0];
        g_guns[i + 2].sfx_fire[1] = binds[i][1];
        g_guns[i + 2].sfx_reload = binds[i][2];
    }
}

static void init_game(const char *asset_dir) {
    srand((unsigned int)time(NULL));
    /* 音效：必须在 InitWindow 之后（音频设备依赖平台初始化），无声卡自动静默降级 */
    sfx_init(asset_dir);
    /* 士兵与死亡公路地图贴图由随包 SVG 在启动时转成 PNG */
    tex_load(asset_dir, "soldier");
    g_map_tex = tex_load(asset_dir, "map_deathroad");
    collision_init(asset_dir);
    init_weapons(asset_dir);

    memset(&g_player, 0, sizeof(g_player));
    g_player.pos = safe_spawn();
    g_player.aim = V2(1, 0);
    g_player.radius = 16;
    g_player.hp = 100;
    g_player.gun = &g_guns[0];
    camera_snap();

    memset(g_bullets, 0, sizeof(g_bullets));
    for (int i = 0; i < MAX_BULLETS; i++) g_bullets[i].life = 0;
    memset(g_fx, 0, sizeof(g_fx));
    for (int i = 0; i < MAX_FX; i++) g_fx[i].life = 0;
    g_damage_flash = 0; g_hit_marker = 0; g_dead_timer = 0;

    /* 字体：从实际会渲染的文本动态收集码点（HUD 模板 + 所有武器名），新增中文武器名不再变方块 */
    char text_pool[2048];
    snprintf(text_pool, sizeof(text_pool),
             "HP AMMO RELOADING PRECISION NORMAL ONLINE OFFLINE ADS id peers 房间人 "
             "Shift精准 右键开镜 R换弹 1-0/QE切枪 F全屏 LastStand "
             "你被击倒 重生倒计时 DOWN");
    for (int i = 0; i < g_nguns; i++) {
        strncat(text_pool, g_guns[i].name, sizeof(text_pool) - strlen(text_pool) - 1);
    }
    int cps[1024];
    int n = collect_codepoints(text_pool, cps, 1024);
    /* raylib 的 LoadFontEx 对 TTC 集合支持不佳，优先用单文件 OTF */
    const char *fontpaths[] = {
        "/usr/share/fonts/adobe-source-han-sans/SourceHanSansCN-Light.otf",
        "/home/myth/.local/share/fonts/SourceHanSansCN-ExtraLight.otf",
        "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
        /* macOS 系统自带中文字体（按优先级） */
        "/System/Library/Fonts/PingFang.ttc",
        "/System/Library/Fonts/STHeiti Light.ttc",
        "/System/Library/Fonts/Hiragino Sans GB.ttc",
        "/Library/Fonts/Arial Unicode.ttf",
    };
    for (int i = 0; i < (int)(sizeof(fontpaths) / sizeof(fontpaths[0])); i++) {
        if (!FileExists(fontpaths[i])) continue;
        g_font = LoadFontEx(fontpaths[i], 48, cps, n);
        g_font_loaded = g_font.texture.id != 0;
        if (g_font_loaded) {
            SetTextureFilter(g_font.texture, TEXTURE_FILTER_BILINEAR);
            break;
        }
    }
    if (!g_font_loaded) g_font = GetFontDefault();
}

/* ============================================================
 * 特效
 * ============================================================ */
static Fx *fx_get(void) {
    for (int i = 0; i < MAX_FX; i++) if (g_fx[i].age >= g_fx[i].life) return &g_fx[i];
    return NULL;
}
static void fx_flash(Vector2 pos, float size) {
    Fx *f = fx_get(); if (!f) return;
    *f = (Fx){FX_FLASH, pos, V2(0,0), V2(0,0), 0, 0.06f, size,
              (Color){255,245,180,255}};
}
static void fx_spark(Vector2 pos, Vector2 vel, float life, float size, Color col) {
    Fx *f = fx_get(); if (!f) return;
    *f = (Fx){FX_SPARK, pos, vel, V2(0,0), 0, life, size, col};
}
static void fx_ring(Vector2 pos, float life, float size, float extra, Color col) {
    Fx *f = fx_get(); if (!f) return;
    *f = (Fx){FX_RING, pos, V2(0,0), V2(extra,0), 0, life, size, col};
}
static void fx_tracer(Vector2 p1, Vector2 p2) {
    Fx *f = fx_get(); if (!f) return;
    *f = (Fx){FX_TRACER, p1, V2(0,0), p2, 0, 0.15f, 2.5f, (Color){255,240,180,255}};
}
static void fx_muzzle_flash(Vector2 pos, Vector2 aim, float gun_size) {
    /* 枪口焰亮核 */
    float s = gun_size * 0.35f;
    fx_flash(pos, s);
    /* 火花主喷射锥：集中在开火方向 ±25°，速度沿 aim 更快（不是四面八方） */
    float base = atan2f(aim.y, aim.x);
    for (int i = 0; i < 7; i++) {
        float a = base + randf(-0.44f, 0.44f);       /* ±25° 锥形 */
        Vector2 d = V2(cosf(a), sinf(a));
        float spd = s * randf(16, 26);               /* 向前喷的速度快 */
        fx_spark(pos, vmul(d, spd), 0.07f, 3, (Color){255,210,90,255});
    }
    /* 少量侧向飞溅：偏离 aim，短促、速度慢，增加层次 */
    for (int i = 0; i < 2; i++) {
        float a = base + (i ? 1 : -1) * randf(0.9f, 1.5f);   /* ±50~86° */
        Vector2 d = V2(cosf(a), sinf(a));
        fx_spark(pos, vmul(d, s * randf(6, 11)), 0.05f, 2, (Color){255,190,80,255});
    }
}
static void fx_battery_ring(Vector2 pos, float gun_size) {
    float s = gun_size * 0.16f;
    fx_ring(pos, 0.10f, s, s * 0.9f, (Color){90,235,230,255});
    fx_flash(pos, s * 0.45f);
}
static void fx_impact(Vector2 pos, int from_player) {
    /* 对齐 pygame：玩家命中黄、敌方命中粉 */
    Color col = from_player ? (Color){255,210,90,255} : (Color){255,120,200,255};
    for (int i = 0; i < 7; i++) {
        float a = (i / 7.0f) * 6.283f + randf(-0.3f, 0.3f);
        Vector2 d = V2(cosf(a), sinf(a));
        fx_spark(pos, vmul(d, randf(60, 180)), 0.18f, 2.5f, col);
    }
    fx_ring(pos, 0.22f, 4, 18, col);
}

/* ============================================================
 * 射击 / 后坐力
 * ============================================================ */
static void bullet_spawn(Vector2 pos, Vector2 vel, float life, int from, float dmg, float r, int tracer) {
    for (int i = 0; i < MAX_BULLETS; i++) {
        Bullet *b = &g_bullets[i];
        if (b->life <= 0) {
            b->pos = pos; b->vel = vel; b->life = life;
            b->from_player = from; b->damage = dmg; b->radius = r;
            b->tracer = tracer;
            return;
        }
    }
}

/* 枪的绘制几何：draw_h 按 GUN_SCALE 缩放，draw_w 等比；draw_gun 与枪口计算共用 */
static float gun_draw_h(Gun *g) { return g->logical_h * GUN_SCALE; }
static float gun_draw_w(Gun *g) {
    if (g->nframes <= 0 || g->frames[0] < 0 || g_tex[g->frames[0]].width <= 0)
        return (g_player.radius + 8) * GUN_SCALE;
    return (float)g_tex[g->frames[0]].width * gun_draw_h(g) / (float)g_tex[g->frames[0]].height;
}
/* 兼容旧调用（特效大小）：返回缩放后的绘制宽度 */
static float gun_logical_width(Gun *g) { return gun_draw_w(g); }

/* 枪的绘制与枪口计算共用同一套变换（见 draw_gun）：
 * 以 hand 为平移，绕 pivot 旋转。给出贴图点(mx,my)在该变换下的世界坐标。
 * 关键：pivot 是旋转中心，绘制时纹理左上角 = hand - pivot*尺寸，
 * 所以贴图点 p 的世界坐标 = hand + R(th)*(p - pivot)*尺寸。
 *
 * 朝左镜像（draw_gun: src 负宽 + rot=th-180，th=atan2(aim.y,aim.x)）推导：
 *   镜像后贴图点 mx 在 dest 局部坐标为 (1-mx)*dw，pivot 为 (1-px)*dw,
 *   于是相对偏移 ox' = -(mx-px)*dw, oy' = (my-py)*dh，再绕 rot=th-180 旋转；
 *   R(th-180) = -R(th)，化简得 world = hand + R(th)*((mx-px)*dw, -(my-py)*dh)。
 * 即：朝左时只需把贴图点的 y 偏移取反，旋转角始终用真实 aim 的 th —— 不能只镜像 x、
 * 用 atan2(aim.y,-aim.x)，那样斜向瞄准会让枪口 y 翻转（子弹/火花跑到枪的反侧）。 */
static Vector2 gun_tex_point_world(Vector2 owner_pos, Vector2 aim, Gun *g, float mx, float my) {
    int tex = (g->nframes > 0) ? g->frames[0] : -1;
    if (tex < 0 || g_tex[tex].width <= 0)
        return vadd(owner_pos, vmul(aim, (g_player.radius + 8) * GUN_SCALE));
    float dw = gun_draw_w(g), dh = gun_draw_h(g);
    Vector2 hand = vadd(owner_pos, V2(aim.x * HAND_FWD * GUN_SCALE, HAND_Y * GUN_SCALE));
    float th = atan2f(aim.y, aim.x), c = cosf(th), s = sinf(th);
    float ox = (mx - g->pivot_x) * dw;
    float oy = (my - g->pivot_y) * dh;
    if (aim.x < 0) oy = -oy;   /* 镜像分支：y 偏移取反，旋转角保持真实 aim */
    return vadd(hand, V2(ox * c - oy * s, ox * s + oy * c));
}
/* 枪口世界坐标：与 draw_gun 用完全相同的 hand+pivot 变换，子弹/火花从画出来的枪管口射出。
 * 朝右朝左统一走 gun_tex_point_world，避免两套公式不一致。 */
static Vector2 gun_muzzle_world(Vector2 owner_pos, Vector2 aim, Gun *g) {
    int tex = (g->nframes > 0) ? g->frames[0] : -1;
    if (tex < 0 || g_tex[tex].width <= 0)
        return vadd(owner_pos, vmul(aim, (g_player.radius + 8) * GUN_SCALE));
    return gun_tex_point_world(owner_pos, aim, g,
                               g_tex_muzzle_x[tex], g_tex_muzzle_y[tex]);
}

static int player_try_shoot(void) {
    Gun *g = g_player.gun;
    if (g->reloading) return 0;
    if (g->ammo <= 0) {
        if (!g->no_reload) {
            g->reloading = 1; g->reload_timer = 0;
            sfx_play(g->sfx_reload);
        }
        return 0;
    }
    if (g->cooldown > 0) return 0;
    g->cooldown = g->fire_interval;
    if (!g->no_reload) g->ammo--;

    Vector2 muzzle = gun_muzzle_world(g_player.pos, g_player.aim, g);

    for (int p = 0; p < g->pellets; p++) {
        float ang = 0;
        if (g->spread_deg > 0) ang = randf(-g->spread_deg, g->spread_deg) * PI / 180.0f;
        float c = cosf(ang), s = sinf(ang);
        Vector2 d = V2(g_player.aim.x * c - g_player.aim.y * s,
                       g_player.aim.x * s + g_player.aim.y * c);
        bullet_spawn(muzzle, vmul(d, g->bullet_speed), g->bullet_life, 1,
                     g->damage, g->bullet_radius, g->tracer);
    }
    return 1;
}

static void on_fired(void) {
    Gun *g = g_player.gun;
    /* 开火音效：两段交替，避免单一样本连发听起来机械 */
    if (g->sfx_fire[0] >= 0) {
        sfx_play(g->sfx_fire[g->sfx_fire_toggle & 1]);
        g->sfx_fire_toggle++;
    }
    /* 特效用后坐力推动前的位置，与子弹出膛点一致 */
    float w = gun_logical_width(g);
    Vector2 muzzle = gun_muzzle_world(g_player.pos, g_player.aim, g);
    if (g->muzzle_fx == 1) fx_battery_ring(muzzle, w);
    else fx_muzzle_flash(muzzle, g_player.aim, w);
    if (g->shake > g_shake) g_shake = g->shake;
    if (g->tracer) fx_tracer(muzzle, vadd(muzzle, vmul(g_player.aim, 900)));

    /* 记录本次开火供联机广播：枪口是后坐力推动前的位置，与子弹出膛点一致 */
    g_last_muzzle = muzzle;
    g_last_fire_dir = g_player.aim;
    g_fire_seq++;

    /* 后坐力直接推玩家真实位置：位移永久保留，不回弹；只有准星自动归位。
     * 必须走像素障碍碰撞（不能只钳制世界边界），否则朝墙后退会把玩家推进墙里。 */
    Vector2 kick_delta = vmul(g_player.aim, -RECOIL_PUSH);
    g_player.pos = move_with_collision(g_player.pos, kick_delta, NULL);
    g_cross_rise = CROSS_RISE;
    g_cross_kick = 1.0f;
}

static void switch_weapon(int idx) {
    if (idx < 0 || idx >= g_nguns || idx == g_weapon_index) return;
    g_weapon_index = idx;
    g_player.gun = &g_guns[idx];
    g_player.weapon_index = idx;
    sfx_play(SFX_UI_SELECT);
}

/* ============================================================
 * 联机：UDP 组播房间（C 原生 socket，无大厅 / 无中心服务器）
 * 每个实例绑定同一端口并加入同一组播组；组播包回环到本机所有成员，
 * 因此一台电脑开多个实例即自动进入“同一个房间”。
 * ============================================================ */
static double net_now(void) {
#ifdef _WIN32
    /* QueryPerformanceCounter：Windows 上高分辨率单调时钟 */
    static LARGE_INTEGER freq = {0};
    if (freq.QuadPart == 0) QueryPerformanceFrequency(&freq);
    LARGE_INTEGER ctr;
    QueryPerformanceCounter(&ctr);
    return (double)ctr.QuadPart / (double)freq.QuadPart;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
#endif
}

/* socket 错误字符串：Windows 用 WSAGetLastError，POSIX 用 errno */
static const char *net_errstr(void) {
#ifdef _WIN32
    static char buf[64];
    snprintf(buf, sizeof(buf), "WSA error %d", WSAGetLastError());
    return buf;
#else
    return strerror(errno);
#endif
}

/* float <-> 网络字节序 uint32（只搬位模式，不做浮点运算） */
static uint32_t net_pack_f(float f) {
    uint32_t u;
    memcpy(&u, &f, sizeof(u));
    return htonl(u);
}
static float net_unpack_f(uint32_t u) {
    u = ntohl(u);
    float f;
    memcpy(&f, &u, sizeof(f));
    return f;
}

static int net_peer_count(void) {
    int n = 0;
    for (int i = 0; i < NET_MAX_REMOTE; i++) if (g_remote[i].active) n++;
    return n;
}

static int net_init(int room) {
    if (room < 1 || room > NET_ROOM_MAX) room = 1;
    g_net_room = room;
    g_net_id = (uint32_t)time(NULL) ^ ((uint32_t)rand() << 16) ^ (uint32_t)NET_GETPID();
    if (g_net_id == 0) g_net_id = 1;
#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        fprintf(stderr, "[net] WSAStartup 失败\n");
        return 0;
    }
#endif

    g_net_sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (g_net_sock == NET_INVALID_SOCKET) {
        fprintf(stderr, "[net] socket 失败: %s\n", net_errstr());
        return 0;
    }
    int reuse = 1;
    setsockopt(g_net_sock, SOL_SOCKET, SO_REUSEADDR, (const char *)&reuse, sizeof(reuse));
#if defined(SO_REUSEPORT)
    setsockopt(g_net_sock, SOL_SOCKET, SO_REUSEPORT, (const char *)&reuse, sizeof(reuse));
#endif

    struct sockaddr_in local;
    memset(&local, 0, sizeof(local));
    local.sin_family = AF_INET;
    local.sin_port = htons((uint16_t)(NET_PORT_BASE + room));
    local.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(g_net_sock, (struct sockaddr *)&local, sizeof(local)) < 0) {
        fprintf(stderr, "[net] bind 失败: %s\n", net_errstr());
        NET_CLOSE(g_net_sock); g_net_sock = NET_INVALID_SOCKET;
        return 0;
    }

    struct ip_mreq mreq;
    memset(&mreq, 0, sizeof(mreq));
    /* inet_pton 两边签名一致：Windows 的 inet_addr 返回 IN_ADDR 结构体，不能赋给 s_addr */
    inet_pton(AF_INET, NET_MCAST_ADDR, &mreq.imr_multiaddr);
    mreq.imr_interface.s_addr = htonl(INADDR_ANY);
    if (setsockopt(g_net_sock, IPPROTO_IP, IP_ADD_MEMBERSHIP, (const char *)&mreq, sizeof(mreq)) < 0) {
        fprintf(stderr, "[net] 加入组播组失败: %s\n", net_errstr());
        NET_CLOSE(g_net_sock); g_net_sock = NET_INVALID_SOCKET;
        return 0;
    }
    unsigned char loop = 1;   /* 让本机其它实例也能收到自己发出的组播包 */
    setsockopt(g_net_sock, IPPROTO_IP, IP_MULTICAST_LOOP, (const char *)&loop, sizeof(loop));

    /* 非阻塞：recvfrom 无数据时立即返回，不卡主循环 */
#ifdef _WIN32
    u_long nonblock = 1;
    ioctlsocket(g_net_sock, FIONBIO, &nonblock);
#else
    int fl = fcntl(g_net_sock, F_GETFL, 0);
    if (fl >= 0) fcntl(g_net_sock, F_SETFL, fl | O_NONBLOCK);
#endif

    memset(&g_net_dst, 0, sizeof(g_net_dst));
    g_net_dst.sin_family = AF_INET;
    g_net_dst.sin_port = htons((uint16_t)(NET_PORT_BASE + room));
    inet_pton(AF_INET, NET_MCAST_ADDR, &g_net_dst.sin_addr);

    memset(g_remote, 0, sizeof(g_remote));
    /* 多实例出生点按 id 散开：乘法哈希把相邻 id 打散，避免实例挤在中心重叠 */
    uint32_t h = g_net_id * 2654435761u;   /* Knuth 乘法哈希 */
    float ang = (float)(h % 360) * PI / 180.0f;
    float rad = 90.0f + (float)((h >> 12) % 160);
    g_player.pos = V2(WORLD_W / 2.0f + cosf(ang) * rad,
                      WORLD_H / 2.0f + sinf(ang) * rad);
    camera_snap();
    printf("[net] 房间 %d 组播 %s:%d id=%u spawn=(%.0f,%.0f)\n",
           room, NET_MCAST_ADDR, NET_PORT_BASE + room, g_net_id,
           g_player.pos.x, g_player.pos.y);
    return 1;
}

static void net_close(void) {
    if (g_net_sock != NET_INVALID_SOCKET) {
        NET_CLOSE(g_net_sock);
        g_net_sock = NET_INVALID_SOCKET;
#ifdef _WIN32
        WSACleanup();
#endif
    }
}

static void net_send_state(void) {
    if (!g_net_enabled || g_net_sock == NET_INVALID_SOCKET) return;
    NetState p;
    memset(&p, 0, sizeof(p));
    p.magic = htonl(NET_MAGIC);
    p.id = htonl(g_net_id);
    p.x = net_pack_f(g_player.pos.x);
    p.y = net_pack_f(g_player.pos.y);
    p.ax = net_pack_f(g_player.aim.x);
    p.ay = net_pack_f(g_player.aim.y);
    p.weapon_hp = htonl(((uint32_t)(uint16_t)g_player.weapon_index << 16) |
                        (uint32_t)(uint16_t)(g_player.hp < 0 ? 0 : g_player.hp));
    p.fire_seq = htonl(g_fire_seq);
    p.mx = net_pack_f(g_last_muzzle.x);
    p.my = net_pack_f(g_last_muzzle.y);
    p.dx = net_pack_f(g_last_fire_dir.x);
    p.dy = net_pack_f(g_last_fire_dir.y);
    sendto(g_net_sock, (const char *)&p, sizeof(p), 0,
           (struct sockaddr *)&g_net_dst, sizeof(g_net_dst));
}

/* 收到一次开火：用包里的枪口/方向复刻子弹与特效（散布本地随机，视觉一致即可） */
static void net_apply_fire(RemotePlayer *r, Vector2 muzzle, Vector2 dir, int weapon) {
    Gun *g = (weapon >= 0 && weapon < g_nguns) ? &g_guns[weapon] : &g_guns[0];
    if (vlen2(dir) < 0.01f) dir = r->aim;
    dir = vnorm(dir);
    for (int p = 0; p < g->pellets; p++) {
        float ang = 0;
        if (g->spread_deg > 0) ang = randf(-g->spread_deg, g->spread_deg) * PI / 180.0f;
        float c = cosf(ang), s = sinf(ang);
        Vector2 d = V2(dir.x * c - dir.y * s, dir.x * s + dir.y * c);
        bullet_spawn(muzzle, vmul(d, g->bullet_speed), g->bullet_life, 0,
                     g->damage, g->bullet_radius, g->tracer);
    }
    float w = gun_draw_w(g);
    if (g->muzzle_fx == 1) fx_battery_ring(muzzle, w);
    else fx_muzzle_flash(muzzle, dir, w);
}

static void net_poll(void) {
    if (!g_net_enabled || g_net_sock == NET_INVALID_SOCKET) return;
    NetState p;
    struct sockaddr_in from;
    net_socklen_t flen = sizeof(from);
    for (;;) {
        int n = recvfrom(g_net_sock, (char *)&p, sizeof(p), 0,
                         (struct sockaddr *)&from, &flen);
        if (n <= 0) break;                        /* 非阻塞：EAGAIN / WSAEWOULDBLOCK */
        if (n != (int)sizeof(p)) continue;
        if (ntohl(p.magic) != NET_MAGIC) continue;
        uint32_t id = ntohl(p.id);
        if (id == 0 || id == g_net_id) continue;  /* 忽略自己：组播回环会收到自己 */

        RemotePlayer *r = NULL;
        for (int i = 0; i < NET_MAX_REMOTE; i++)
            if (g_remote[i].active && g_remote[i].id == id) { r = &g_remote[i]; break; }
        if (!r) {
            for (int i = 0; i < NET_MAX_REMOTE; i++) {
                if (!g_remote[i].active) {
                    r = &g_remote[i];
                    memset(r, 0, sizeof(*r));
                    r->id = id;
                    r->active = 1;
                    printf("[net] 玩家加入 id=%u (房间 %d 在线 %d)\n",
                           id, g_net_room, net_peer_count());
                    break;
                }
            }
        }
        if (!r) continue;

        uint32_t wh = ntohl(p.weapon_hp);
        int weapon = (int)(wh >> 16);
        int hp = (int)(wh & 0xFFFFu);
        uint32_t seq = ntohl(p.fire_seq);
        Vector2 pos = V2(net_unpack_f(p.x), net_unpack_f(p.y));
        Vector2 aim = V2(net_unpack_f(p.ax), net_unpack_f(p.ay));

        if (seq != r->fire_seq) {
            Vector2 muzzle = V2(net_unpack_f(p.mx), net_unpack_f(p.my));
            Vector2 dir = V2(net_unpack_f(p.dx), net_unpack_f(p.dy));
            net_apply_fire(r, muzzle, dir, weapon);
            r->fire_seq = seq;
        }
        r->pos = pos;
        r->aim = aim;
        r->weapon_index = weapon;
        /* 本地刚命中时先显示预判扣血，保护期内不回写旧血量造成血条回弹 */
        if (net_now() >= r->hp_lock_until) r->hp = hp;
        r->last_seen = net_now();
    }
    /* 超时清理：实例退出后不再发心跳，其它客户端会移除它 */
    double now = net_now();
    for (int i = 0; i < NET_MAX_REMOTE; i++) {
        if (g_remote[i].active && now - g_remote[i].last_seen > NET_TIMEOUT) {
            printf("[net] 玩家离开 id=%u\n", g_remote[i].id);
            g_remote[i].active = 0;
        }
    }
}

/* ============================================================
 * 血量 / 伤害 / 战斗反馈
 * ============================================================ */
/* 血量越低越红：红(低) → 黄(半) → 绿(满) */
static Color hp_color(int hp) {
    float t = clampf((float)hp / (float)MAX_HP, 0.0f, 1.0f);
    if (t < 0.5f) {
        float u = t / 0.5f;
        return (Color){(unsigned char)(220 + 35 * u),
                       (unsigned char)(40 + 190 * u), 60, 255};
    }
    float u = (t - 0.5f) / 0.5f;
    return (Color){(unsigned char)(255 - 185 * u), 230,
                   (unsigned char)(60 + 60 * u), 255};
}

/* 本地玩家扣血（唯一权威：远程子弹命中本地时调用） */
static void damage_local(float dmg) {
    if (g_dead_timer > 0) return;
    int before = g_player.hp;
    g_player.hp -= (int)ceilf(dmg);
    if (g_player.hp < 0) g_player.hp = 0;
    if (g_player.hp >= before) return;
    g_damage_flash = 1.0f;
    sfx_play(SFX_HIT);
    if (g_player.hp == 0) g_dead_timer = RESPAWN_TIME;
}

/* 本地子弹命中远程玩家：先镜像扣血做即时反馈，短保护期内不被网络包覆盖，
 * 等对方那台机器算出权威血量后广播过来（局域网组播延迟极低，肉眼同步）。 */
static void damage_remote(RemotePlayer *r, float dmg) {
    if (!r->active || r->hp <= 0) return;
    r->hp -= (int)ceilf(dmg);
    if (r->hp < 0) r->hp = 0;
    r->hp_lock_until = net_now() + 0.35;
    g_hit_marker = 1.0f;
    sfx_play(SFX_HIT);
}

static void respawn_player(void) {
    g_player.hp = MAX_HP;
    g_player.pos = safe_spawn();
    g_player.vel = V2(0, 0);
    g_dead_timer = 0;
    g_damage_flash = 0;
    camera_snap();
}

/* 世界坐标下的头顶血条：center 为玩家中心，top_y 为血条顶部世界 y */
static void draw_health_bar(Vector2 center, int hp, float top_y, float w) {
    float h = 5.0f;
    float x = center.x - w / 2, y = top_y;
    DrawRectangle((int)(x - 1), (int)(y - 1), (int)(w + 2), (int)(h + 2),
                  (Color){8, 10, 14, 230});
    DrawRectangle((int)x, (int)y, (int)w, (int)h, (Color){55, 58, 66, 255});
    float t = clampf((float)hp / (float)MAX_HP, 0.0f, 1.0f);
    if (t > 0.0f)
        DrawRectangle((int)x, (int)y, (int)(w * t), (int)h, hp_color(hp));
    for (int i = 1; i < 5; i++)
        DrawRectangle((int)(x + w * i / 5), (int)y, 1, (int)h, (Color){15, 17, 22, 200});
}

/* ============================================================
 * 更新
 * ============================================================ */
static void update_game(float dt) {
    /* 联机：先收其它实例的状态（可能生成远程子弹/特效），再处理本地输入 */
    net_poll();

    /* demo 模式：演示输入注入（瞄准右上 + 持续开火），用于验收特效 */
    if (g_demo_mode) {
        static int tick = 0;
        tick++;
        if (tick == 8) { player_try_shoot(); on_fired(); }   /* 首帧开火 */
    }

    /* --- 玩家移动（Scratch 式阻尼加速）--- */
    /* 必须用 float：int 乘 0.707 后截断会把 ±1 变 0，斜向移动失效（对齐 pygame 版 INV_SQRT2）*/
    int dead = g_dead_timer > 0;
    float ix = (float)((IsKeyDown(KEY_D) ? 1 : 0) - (IsKeyDown(KEY_A) ? 1 : 0));
    float iy = (float)((IsKeyDown(KEY_S) ? 1 : 0) - (IsKeyDown(KEY_W) ? 1 : 0));
    if (dead) { ix = 0; iy = 0; }   /* 倒地期间不能移动 */
    if (g_walk_mode && g_walk_ticks < 150) { ix = 1; iy = 0; g_walk_ticks++; }
    if (ix != 0 && iy != 0) { ix *= 0.70710678f; iy *= 0.70710678f; }
    int precision = IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT);
    float k = dt * FPS;
    if (precision) {
        float sp = (260.0f * 0.45f) / FPS;
        g_player.vel.x = ix * sp;
        g_player.vel.y = iy * sp;
    } else {
        float damp = powf(0.90f, k);
        g_player.vel.x = (g_player.vel.x + ix * 0.48f * k) * damp;
        g_player.vel.y = (g_player.vel.y + iy * 0.48f * k) * damp;
    }
    /* mmo 式分步移动 + 矩形空气墙碰撞（防高速穿墙、贴墙滑动） */
    g_player.pos = move_with_collision(g_player.pos, vmul(g_player.vel, k), &g_player.vel);

    /* 开镜：右键或 C 键，镜头往鼠标方向平移以扩大视野（--ads 验收可强制） */
    g_ads = g_ads_forced || IsMouseButtonDown(MOUSE_RIGHT_BUTTON) || IsKeyDown(KEY_C);

    /* 镜头平滑跟随：放在移动之后、瞄准之前，避免瞄准和镜头互相抖动 */
    camera_step(dt);

    Vector2 m = mouse_world();
    Vector2 d = vsub(m, g_player.pos);
    if (vlen2(d) > 0) g_player.aim = vnorm(d);

    /* --- 枪状态 --- */
    Gun *g = g_player.gun;
    if (g->cooldown > 0) g->cooldown = fmaxf(0, g->cooldown - dt);
    if (g->reloading) {
        g->reload_timer += dt;
        if (g->reload_timer >= g->reload_duration) {
            g->reloading = 0; g->reload_timer = 0; g->ammo = g->mag_size;
        }
    }

    /* --- 开火 --- */
    int down = IsMouseButtonDown(MOUSE_LEFT_BUTTON);
    int fired = 0;
    if (dead) down = 0;             /* 倒地期间不能开火 */
    if (g->auto_fire) { if (down) fired = player_try_shoot(); }
    else { if (down && !g_prev_mouse_down) fired = player_try_shoot(); }
    g_prev_mouse_down = down;
    if (fired) on_fired();

    /* --- 衰减 --- */
    float decay = powf(0.94f, dt * FPS);
    g_cross_rise *= decay;
    g_cross_kick *= decay;
    if (g_cross_kick < 0.01f) { g_cross_rise = 0; g_cross_kick = 0; }
    g_shake *= powf(0.80f, dt * FPS);
    if (g_shake < 0.2f) g_shake = 0;
    /* 限制单帧步长：首帧/掉帧时 dt 可能异常大，避免反馈一帧就闪没 */
    float step = fminf(dt, 0.05f);
    if (g_damage_flash > 0) g_damage_flash = fmaxf(0, g_damage_flash - step * 2.2f);
    if (g_hit_marker > 0) g_hit_marker = fmaxf(0, g_hit_marker - step * 3.5f);
    if (g_dead_timer > 0) {
        g_dead_timer -= dt;
        if (g_dead_timer <= 0) respawn_player();
    }

    /* --- 子弹 --- */
    for (int i = 0; i < MAX_BULLETS; i++) {
        Bullet *b = &g_bullets[i];
        if (b->life <= 0) continue;
        b->pos = vadd(b->pos, vmul(b->vel, dt));
        b->life -= dt;
        /* 地图障碍：子弹碰到碰撞箱非透明像素或出界即消失（火花走 life<=0 分支） */
        if (b->life > 0 && world_solid(b->pos.x, b->pos.y)) b->life = 0;
        /* 联机命中：本地子弹打远程玩家，远程子弹打本地玩家。命中特效统一走下方 life<=0 分支 */
        if (b->life > 0) {
            if (b->from_player) {
                for (int j = 0; j < NET_MAX_REMOTE; j++) {
                    RemotePlayer *r = &g_remote[j];
                    if (!r->active) continue;
                    float rr = 16.0f + b->radius;   /* 远程玩家半径与本地一致 */
                    if (vlen2(vsub(b->pos, r->pos)) < rr * rr) {
                        damage_remote(r, b->damage);
                        b->life = 0; break;
                    }
                }
            } else {
                float rr = g_player.radius + b->radius;
                if (vlen2(vsub(b->pos, g_player.pos)) < rr * rr) {
                    damage_local(b->damage);
                    b->life = 0;
                }
            }
        }
        if (b->life <= 0) fx_impact(b->pos, b->from_player);
    }

    /* --- 特效 --- */
    for (int i = 0; i < MAX_FX; i++) {
        Fx *f = &g_fx[i];
        if (f->age >= f->life) continue;
        f->age += dt;
        f->pos = vadd(f->pos, vmul(f->vel, dt));
    }

    /* 联机：广播本地状态（30Hz）；放最后，发出去的是本帧更新后的位置/朝向 */
    if (++g_net_tick % NET_SEND_EVERY == 0) net_send_state();
}

/* ============================================================
 * 绘制（全部用逻辑坐标，外层 rlScalef 缩放）
 * ============================================================ */

/* 枪精灵：绕 pivot 旋转 + 左右镜像对齐 pygame 版 Gun.draw */
static void draw_gun(Vector2 owner_pos, Vector2 aim, Gun *g) {
    if (!g || g->nframes <= 0) return;
    int tex = g->frames[0];
    if (tex < 0 || g_tex[tex].width <= 0) return;

    float th = atan2f(aim.y, aim.x) * 180.0f / PI;
    /* 实测确认：raylib 旋转顺时针为正、atan2 逆时针角，rot=th(右)/th-180(左镜像) 与 pygame 的 -angle/180-angle 等价，四象限枪口均对齐 */
    float draw_h = gun_draw_h(g);
    float draw_w = gun_draw_w(g);
    float px = g->pivot_x * draw_w;
    float py = g->pivot_y * draw_h;

    Vector2 hand = vadd(owner_pos, V2(aim.x * HAND_FWD * GUN_SCALE, HAND_Y * GUN_SCALE));
    Rectangle dest = {hand.x, hand.y, draw_w, draw_h};
    Vector2 origin;
    float rot;
    Rectangle src = {0, 0, (float)g_tex[tex].width, (float)g_tex[tex].height};
    if (aim.x < 0) {
        src.width = -(float)g_tex[tex].width;    /* raylib 负宽水平镜像 */
        origin = V2((1.0f - g->pivot_x) * draw_w, py);
        rot = th - 180.0f;
    } else {
        origin = V2(px, py);
        rot = th;
    }
    DrawTexturePro(g_tex[tex], src, dest, origin, rot, WHITE);
}

/* 玩家绘制：本地与远程共用，远程玩家用各自同步过来的武器 */
static void draw_player_at(Vector2 pos, Vector2 aim, Gun *gun, int is_local) {
    int tex = tex_find("soldier");
    if (tex >= 0 && g_tex[tex].width > 0) {
        float h = 64.0f;
        float w = (float)g_tex[tex].width * h / (float)g_tex[tex].height;
        Rectangle src = {0, 0, (float)g_tex[tex].width, (float)g_tex[tex].height};
        if (aim.x < -0.05f) src.width = -(float)g_tex[tex].width;
        Rectangle dst = {pos.x - w / 2, pos.y - h / 2, w, h};
        DrawTexturePro(g_tex[tex], src, dst, V2(0, 0), 0, WHITE);
    } else {
        DrawCircleV(pos, 16, is_local ? (Color){90,180,255,255} : (Color){255,150,90,255});
    }

    draw_gun(pos, aim, gun);

    /* 两只手：黑框纯白小圆，随枪一起缩放 */
    Vector2 perp = V2(-aim.y, aim.x);
    Vector2 base = vadd(vadd(pos, vmul(aim, HAND_FWD * GUN_SCALE)), V2(0, HAND_Y * GUN_SCALE));
    Vector2 rear = vadd(base, vmul(perp, 3 * GUN_SCALE));
    Vector2 front = vadd(vadd(base, vmul(aim, 32 * GUN_SCALE)), vmul(perp, 2 * GUN_SCALE));
    Vector2 hands[2] = {rear, front};
    for (int i = 0; i < 2; i++) {
        DrawCircleV(hands[i], 6 * GUN_SCALE, (Color){20,22,28,255});
        DrawCircleV(hands[i], 4 * GUN_SCALE, (Color){255,255,255,255});
    }
}

static void draw_player(void) {
    if (g_dead_timer > 0) return;   /* 倒地：隐藏模型，让死亡提示更清晰 */
    draw_player_at(g_player.pos, g_player.aim, g_player.gun, 1);
    draw_health_bar(g_player.pos, g_player.hp, g_player.pos.y - 54, 34);
}

static void draw_remote_players(void) {
    for (int i = 0; i < NET_MAX_REMOTE; i++) {
        RemotePlayer *r = &g_remote[i];
        if (!r->active) continue;
        Gun *gun = (r->weapon_index >= 0 && r->weapon_index < g_nguns)
                   ? &g_guns[r->weapon_index] : &g_guns[0];
        draw_player_at(r->pos, r->aim, gun, 0);
        /* 头顶 P2/P3… 标签，区分谁是谁 */
        char label[16];
        snprintf(label, sizeof(label), "P%u", (unsigned)(r->id % 100));
        Vector2 sz = MeasureTextEx(g_font, label, 12, 1);
        DrawTextEx(g_font, label, V2(r->pos.x - sz.x / 2, r->pos.y - 52), 12, 1,
                   (Color){255,190,110,255});
        if (r->hp > 0)
            draw_health_bar(r->pos, r->hp, r->pos.y - 66, 34);
        else {
            const char *down = "DOWN";
            Vector2 ds = MeasureTextEx(g_font, down, 10, 1);
            DrawTextEx(g_font, down, V2(r->pos.x - ds.x / 2, r->pos.y - 66), 10, 1,
                       (Color){255,110,110,255});
        }
    }
}

/* 颜色提亮：把子弹色混向白色，做射线亮核 */
static Color beam_core_color(Color c) {
    return (Color){(unsigned char)fminf(255, c.r * 0.5f + 128),
                   (unsigned char)fminf(255, c.g * 0.5f + 128),
                   (unsigned char)fminf(255, c.b * 0.5f + 128), 255};
}

/* 连续渐变射线：从弹头沿 -dir 拖出一条从亮到暗、逐渐收窄消失的光带。
 * 用顶点 alpha 插值做平滑衰减（分段三角带），取代离散采样短线造成的"一格一格"。 */
static void draw_beam_layer(Vector2 pos, Vector2 dir, Vector2 perp, Color col,
                            float speed, float radius, float width_scale, float alpha_scale) {
    float len = clampf(speed * 0.11f, 90.0f, 280.0f);
    float w0 = fmaxf(1.2f, radius * width_scale);
    const int SEG = 12;
    rlBegin(RL_TRIANGLES);
    for (int k = 0; k < SEG; k++) {
        float t0 = (float)k / SEG, t1 = (float)(k + 1) / SEG;
        unsigned char a0 = (unsigned char)(255.0f * powf(1.0f - t0, 1.8f) * alpha_scale);
        unsigned char a1 = (unsigned char)(255.0f * powf(1.0f - t1, 1.8f) * alpha_scale);
        float ww0 = w0 * (1.0f - t0), ww1 = w0 * (1.0f - t1);
        Vector2 p0 = vsub(pos, vmul(dir, len * t0));
        Vector2 p1 = vsub(pos, vmul(dir, len * t1));
        Vector2 A = vadd(p0, vmul(perp, ww0)), B = vsub(p0, vmul(perp, ww0));
        Vector2 C = vadd(p1, vmul(perp, ww1)), D = vsub(p1, vmul(perp, ww1));
        rlColor4ub(col.r, col.g, col.b, a0); rlVertex2f(A.x, A.y);
        rlColor4ub(col.r, col.g, col.b, a1); rlVertex2f(C.x, C.y);
        rlColor4ub(col.r, col.g, col.b, a1); rlVertex2f(D.x, D.y);
        rlColor4ub(col.r, col.g, col.b, a0); rlVertex2f(A.x, A.y);
        rlColor4ub(col.r, col.g, col.b, a1); rlVertex2f(D.x, D.y);
        rlColor4ub(col.r, col.g, col.b, a0); rlVertex2f(B.x, B.y);
    }
    rlEnd();
}

static void draw_bullets(void) {
    for (int i = 0; i < MAX_BULLETS; i++) {
        Bullet *b = &g_bullets[i];
        if (b->life <= 0) continue;
        Color col = b->from_player ? (Color){255,230,120,255} : (Color){255,120,200,255};
        Vector2 dir = vnorm(b->vel);
        Vector2 perp = V2(-dir.y, dir.x);

        /* 连续渐隐射线：外层柔光晕 + 内层提亮亮核，尾端收窄到 0 自然消失 */
        float speed = sqrtf(vlen2(b->vel));
        draw_beam_layer(b->pos, dir, perp, col, speed, b->radius, 2.2f, 0.35f);
        draw_beam_layer(b->pos, dir, perp, beam_core_color(col), speed, b->radius, 0.8f, 1.0f);

        /* 真实弹头：ogive 弧 + 等宽柱身 + 平底（凸多边形扇形） */
        float Lb = b->radius * 4.2f;
        float W = b->radius * 0.85f;
        float nose = Lb * 0.18f;
        Vector2 pts[9];
        int np = 0;
        for (int k = 0; k < 7; k++) {
            float a = -PI / 2 + PI * k / 6;
            float x = nose + (Lb * 0.5f - nose) * cosf(a);
            float y = W * sinf(a);
            pts[np++] = vadd(vadd(b->pos, vmul(dir, x)), vmul(perp, y));
        }
        pts[np++] = vadd(vsub(b->pos, vmul(dir, Lb * 0.5f)), vmul(perp, W));
        pts[np++] = vadd(vsub(b->pos, vmul(dir, Lb * 0.5f)), vmul(perp, -W));
        rlBegin(RL_TRIANGLES);
        rlColor4ub(col.r, col.g, col.b, 255);
        for (int k = 1; k < np - 1; k++) {
            rlVertex2f(pts[0].x, pts[0].y);
            rlVertex2f(pts[k].x, pts[k].y);
            rlVertex2f(pts[k+1].x, pts[k+1].y);
        }
        rlEnd();
        /* 弹头高光 */
        Color hi = (Color){(unsigned char)fminf(255, col.r*1.25f),
                           (unsigned char)fminf(255, col.g*1.25f),
                           (unsigned char)fminf(255, col.b*1.25f), 255};
        DrawLineEx(vadd(vadd(b->pos, vmul(dir, Lb*0.30f)), vmul(perp, W*0.35f)),
                   vadd(vadd(b->pos, vmul(dir, Lb*0.46f)), vmul(perp, W*0.12f)),
                   fmaxf(1, b->radius*0.25f), hi);
    }
}

static void draw_fx(void) {
    for (int i = 0; i < MAX_FX; i++) {
        Fx *f = &g_fx[i];
        if (f->age >= f->life) continue;
        float t = f->age / f->life;
        float a = 1.0f - t;
        Color col = cmul(f->color, a);
        if (f->kind == FX_FLASH) {
            DrawCircleV(f->pos, f->size * a, col);
            DrawCircleV(f->pos, f->size * 0.4f * a, (Color){255,255,255,255});
        } else if (f->kind == FX_SPARK) {
            DrawLineEx(f->pos, vsub(f->pos, vmul(f->vel, 0.02f)), fmaxf(1, f->size * a), col);
        } else if (f->kind == FX_RING) {
            float r = f->size + f->extra.x * t;
            float th = fmaxf(1, 3 * a);
            DrawRing(f->pos, fmaxf(0, r - th), r, 0, 360, 32, col);
        } else if (f->kind == FX_TRACER) {
            DrawLineEx(f->pos, f->extra, f->size * a, col);
        }
    }
}

static void draw_crosshair(Vector2 m) {
    float gap = CROSS_GAP_BASE + CROSS_GAP_KICK * g_cross_kick;
    float arm = CROSS_ARM_BASE + CROSS_ARM_KICK * g_cross_kick;
    float cx = (float)(int)m.x;
    float cy = (float)(int)(m.y - g_cross_rise);
    Vector2 segs[4][2] = {
        {V2(cx-gap-arm, cy), V2(cx-gap, cy)},
        {V2(cx+gap, cy), V2(cx+gap+arm, cy)},
        {V2(cx, cy-gap-arm), V2(cx, cy-gap)},
        {V2(cx, cy+gap), V2(cx, cy+gap+arm)},
    };
    for (int i = 0; i < 4; i++) {
        DrawLineEx(segs[i][0], segs[i][1], 5, CLR_BLACK);
        DrawLineEx(segs[i][0], segs[i][1], 2, CLR_WHITE);
    }
    DrawCircleV(V2(cx, cy), 1, (Color){255,90,70,255});
}

static void draw_reload_dial(Vector2 m) {
    Gun *g = g_player.gun;
    float cx = (float)(int)m.x;
    float cy = (float)(int)(m.y - g_cross_rise);
    float p = fminf(1.0f, g->reload_timer / fmaxf(g->reload_duration, 1e-6f));
    float R = 16.0f;
    DrawCircleV(V2(cx, cy), R + 3, CLR_BLACK);
    DrawRing(V2(cx, cy), R - 3, R, 0, 360, 32, (Color){72,78,90,255});

    /* 黄色进度弧：从正上方逆时针推进（自己逐段画，方向可控） */
    float start = -PI / 2;
    float end = start - 2 * PI * p;
    if (p > 0.001f) {
        int steps = fmaxf(2, p * 72);
        Vector2 prev = V2(cx + cosf(start) * R, cy + sinf(start) * R);
        for (int i = 1; i <= steps; i++) {
            float ang = start - 2 * PI * p * i / steps;
            Vector2 cur = V2(cx + cosf(ang) * R, cy + sinf(ang) * R);
            DrawLineEx(prev, cur, 4, (Color){255,205,90,255});
            prev = cur;
        }
    }
    /* 白色箭头：沿逆时针切线，与黄圈同向 */
    float ang = end;
    float ax = cx + cosf(ang) * R, ay = cy + sinf(ang) * R;
    float tx = sinf(ang), ty = -cosf(ang);
    float nx = cosf(ang), ny = sinf(ang);
    Vector2 tip = V2(ax + tx*11, ay + ty*11);
    Vector2 bl = V2(ax - tx*6 + nx*6, ay - ty*6 + ny*6);
    Vector2 br = V2(ax - tx*6 - nx*6, ay - ty*6 - ny*6);
    rlBegin(RL_TRIANGLES);
    rlColor4ub(10,10,12,255);
    rlVertex2f(tip.x,tip.y); rlVertex2f(bl.x,bl.y); rlVertex2f(br.x,br.y);
    rlColor4ub(255,255,255,255);
    Vector2 itip=V2(ax+tx*8, ay+ty*8);
    Vector2 ibl=V2(ax-tx*4+nx*4, ay-ty*4+ny*4);
    Vector2 ibr=V2(ax-tx*4-nx*4, ay-ty*4-ny*4);
    rlVertex2f(itip.x,itip.y); rlVertex2f(ibl.x,ibl.y); rlVertex2f(ibr.x,ibr.y);
    rlEnd();
}

static void draw_hud(void) {
    /* 用物理坐标画，字体按 g_scale 放大 → 全屏清晰 */
    Gun *g = g_player.gun;
    int precision = IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT);
    char netbuf[64];
    if (g_net_enabled && g_net_sock != NET_INVALID_SOCKET)
        snprintf(netbuf, sizeof(netbuf), "ONLINE 房间%d %d人", g_net_room, net_peer_count() + 1);
    else
        snprintf(netbuf, sizeof(netbuf), "OFFLINE");
    const char *ads = g_ads ? "ADS" : "";
    char buf[256];
    if (g->reloading)
        snprintf(buf, sizeof(buf), "HP %d %s RELOADING %s %s %s | Shift精准 右键开镜 R换弹 1-0/QE切枪 F全屏",
                 g_player.hp, g->name, precision ? "PRECISION" : "NORMAL", ads, netbuf);
    else
        snprintf(buf, sizeof(buf), "HP %d %s AMMO %d/%d %s %s %s | Shift精准 右键开镜 R换弹 1-0/QE切枪 F全屏",
                 g_player.hp, g->name, g->ammo, g->mag_size, precision ? "PRECISION" : "NORMAL", ads, netbuf);

    float fs = 20 * g_scale;
    Vector2 sz = MeasureTextEx(g_font, buf, fs, 1);
    float pad = 8 * g_scale;
    DrawRectangle((int)(4*g_scale), (int)(4*g_scale),
                  (int)(sz.x + pad*2), (int)(sz.y + pad), (Color){12,14,20,170});
    DrawTextEx(g_font, buf, V2(12*g_scale, 9*g_scale), fs, 1, (Color){230,230,230,255});

    /* HUD 血条 */
    float bar_w = 160 * g_scale, bar_h = 10 * g_scale;
    float bar_x = 10 * g_scale, bar_y = 44 * g_scale;
    DrawRectangle((int)bar_x, (int)bar_y, (int)bar_w, (int)bar_h, (Color){12,14,20,220});
    DrawRectangle((int)(bar_x + 1), (int)(bar_y + 1), (int)(bar_w - 2), (int)(bar_h - 2),
                  (Color){55,58,66,255});
    float hp_t = clampf((float)g_player.hp / (float)MAX_HP, 0.0f, 1.0f);
    if (hp_t > 0.0f)
        DrawRectangle((int)(bar_x + 1), (int)(bar_y + 1),
                      (int)((bar_w - 2) * hp_t), (int)(bar_h - 2), hp_color(g_player.hp));
    for (int i = 1; i < 5; i++)
        DrawRectangle((int)(bar_x + bar_w * i / 5), (int)bar_y,
                      (int)fmaxf(1.0f, g_scale), (int)bar_h, (Color){10,12,16,210});
    char hpbuf[32];
    if (g_dead_timer > 0) snprintf(hpbuf, sizeof(hpbuf), "DOWN %.1fs", g_dead_timer);
    else snprintf(hpbuf, sizeof(hpbuf), "%d/%d", g_player.hp, MAX_HP);
    DrawTextEx(g_font, hpbuf, V2(bar_x + bar_w + 6*g_scale, bar_y - 2*g_scale),
               14*g_scale, 1, hp_color(g_player.hp));

    /* 装填进度条 */
    if (g->reloading) {
        float p = fminf(1.0f, g->reload_timer / fmaxf(g->reload_duration, 1e-6f));
        DrawRectangle((int)(10*g_scale), (int)(60*g_scale), (int)(160*g_scale), (int)(8*g_scale), (Color){70,70,80,255});
        DrawRectangle((int)(10*g_scale), (int)(60*g_scale), (int)(160*g_scale*p), (int)(8*g_scale), (Color){255,200,80,255});
    }
}

static void render(void) {
    BeginDrawing();
    ClearBackground(BLACK);

    /* 世界层：缩放 + 开火振动 + 镜头偏移。振动只影响世界，不影响 HUD/准星。 */
    rlPushMatrix();
    float sx = 0, sy = 0;
    if (g_shake > 0) {
        sx = randf(-g_shake, g_shake) * g_scale;
        sy = randf(-g_shake, g_shake) * g_scale;
    }
    rlTranslatef(g_ox + sx, g_oy + sy, 0);
    rlScalef(g_scale * WORLD_ZOOM, g_scale * WORLD_ZOOM, 1);
    rlTranslatef(-g_camera.x, -g_camera.y, 0);

    /* 背景：按整个物理窗口换算可见世界范围，连 letterbox 黑边也铺上。
     * 世界内画 mmo 死亡公路地图，世界外仍是深色网格。sx/sy 是物理像素
     * 振动，世界层矩阵已含，这里反解时要减掉；世界层还额外放大了 WORLD_ZOOM。 */
    int rw = GetRenderWidth(), rh = GetRenderHeight();
    float wscale = g_scale * WORLD_ZOOM;
    float wx0 = g_camera.x + (0  - g_ox - sx) / wscale - 2.0f;
    float wy0 = g_camera.y + (0  - g_oy - sy) / wscale - 2.0f;
    float wx1 = g_camera.x + (rw - g_ox - sx) / wscale + 2.0f;
    float wy1 = g_camera.y + (rh - g_oy - sy) / wscale + 2.0f;
    int vx0 = (int)floorf(wx0), vy0 = (int)floorf(wy0);
    int vx1 = (int)ceilf(wx1),  vy1 = (int)ceilf(wy1);
    DrawRectangle(vx0, vy0, vx1 - vx0, vy1 - vy0, CLR_BG);
    /* 世界外的深色网格（letterbox / 相机越界区域仍铺满，避免黑边） */
    for (int x = (vx0 / 80) * 80; x <= vx1; x += 80)
        DrawLineEx(V2((float)x, (float)vy0), V2((float)x, (float)vy1), 1, CLR_GRID);
    for (int y = (vy0 / 80) * 80; y <= vy1; y += 80)
        DrawLineEx(V2((float)vx0, (float)y), V2((float)vx1, (float)y), 1, CLR_GRID);
    Color grid_major = (Color){46, 51, 59, 255};
    for (int x = (vx0 / 320) * 320; x <= vx1; x += 320)
        DrawLineEx(V2((float)x, (float)vy0), V2((float)x, (float)vy1), 1, grid_major);
    for (int y = (vy0 / 320) * 320; y <= vy1; y += 320)
        DrawLineEx(V2((float)vx0, (float)y), V2((float)vx1, (float)y), 1, grid_major);
    /* mmo 死亡公路地图：把 SVG 生成的高清 PNG 拉伸铺满世界 0..WORLD_W × 0..WORLD_H，
     * 与空气墙（可玩区边界）严格吻合。 */
    if (g_map_tex >= 0 && g_tex[g_map_tex].id) {
        DrawRectangle(0, 0, (int)WORLD_W, (int)WORLD_H, CLR_BG);
        DrawTexturePro(g_tex[g_map_tex],
                       (Rectangle){0, 0, (float)g_tex[g_map_tex].width, (float)g_tex[g_map_tex].height},
                       (Rectangle){0, 0, WORLD_W, WORLD_H},
                       V2(0, 0), 0, WHITE);
    }

    draw_bullets();
    draw_player();
    draw_remote_players();
    draw_fx();
    rlPopMatrix();

    /* 屏幕层：准星与装填环固定在屏幕上 */
    rlPushMatrix();
    rlTranslatef(g_ox, g_oy, 0);
    rlScalef(g_scale, g_scale, 1);
    Vector2 m = mouse_logical();
    if (g_player.gun->reloading) draw_reload_dial(m);
    else draw_crosshair(m);
    /* 命中标记：击中敌人时准星闪白 X */
    if (g_hit_marker > 0.0f) {
        unsigned char ha = (unsigned char)(g_hit_marker * 255);
        float r = 6.0f + (1.0f - g_hit_marker) * 6.0f;
        Color hc = (Color){255, 255, 255, ha};
        DrawLineEx(V2(m.x - r, m.y - r), V2(m.x - r*0.35f, m.y - r*0.35f), 2, hc);
        DrawLineEx(V2(m.x + r, m.y - r), V2(m.x + r*0.35f, m.y - r*0.35f), 2, hc);
        DrawLineEx(V2(m.x - r, m.y + r), V2(m.x - r*0.35f, m.y + r*0.35f), 2, hc);
        DrawLineEx(V2(m.x + r, m.y + r), V2(m.x + r*0.35f, m.y + r*0.35f), 2, hc);
    }
    rlPopMatrix();

    draw_hud();

    /* 受伤反馈：屏幕四边红色渐变闪烁 */
    if (g_damage_flash > 0.0f) {
        int rw = GetScreenWidth(), rh = GetScreenHeight();
        int band = (int)(rh * 0.20f);
        Color hot = (Color){210, 35, 45, (unsigned char)(g_damage_flash * 120)};
        Color clear = (Color){210, 35, 45, 0};
        DrawRectangleGradientV(0, 0, rw, band, hot, clear);
        DrawRectangleGradientV(0, rh - band, rw, band, clear, hot);
        DrawRectangleGradientH(0, 0, band, rh, hot, clear);
        DrawRectangleGradientH(rw - band, 0, band, rh, clear, hot);
    }

    /* 倒地：压暗全屏并提示重生倒计时 */
    if (g_dead_timer > 0.0f) {
        int rw = GetScreenWidth(), rh = GetScreenHeight();
        DrawRectangle(0, 0, rw, rh, (Color){8, 8, 12, 130});
        float fs = 44 * g_scale;
        const char *msg = "你被击倒";
        Vector2 ts = MeasureTextEx(g_font, msg, fs, 1);
        DrawTextEx(g_font, msg, V2((rw - ts.x)/2, rh/2 - 44*g_scale), fs, 1,
                   (Color){255, 95, 95, 255});
        char sub[32];
        snprintf(sub, sizeof(sub), "重生倒计时 %.1fs", g_dead_timer);
        float fs2 = 20 * g_scale;
        Vector2 ts2 = MeasureTextEx(g_font, sub, fs2, 1);
        DrawTextEx(g_font, sub, V2((rw - ts2.x)/2, rh/2 + 12*g_scale), fs2, 1,
                   (Color){235, 235, 235, 255});
    }
    EndDrawing();
}

/* ============================================================
 * 主循环
 * ============================================================ */
int main(int argc, char **argv) {
    const char *asset_dir = "assets";
    if (argc > 1 && argv[1][0] != '-') asset_dir = argv[1];

    int prepare_only = 0;
    int netstat_mode = 0, netstat_secs = 3;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--prepare") == 0) prepare_only = 1;
        else if (strcmp(argv[i], "--room") == 0 && i + 1 < argc) {
            g_net_room = atoi(argv[++i]);
            if (g_net_room < 1 || g_net_room > NET_ROOM_MAX) g_net_room = 1;
        } else if (strcmp(argv[i], "--offline") == 0) {
            g_net_enabled = 0;
        } else if (strcmp(argv[i], "--netstat") == 0 && i + 1 < argc) {
            netstat_mode = 1;
            netstat_secs = atoi(argv[++i]);
            if (netstat_secs < 1) netstat_secs = 1;
        }
    }

    /* 联机自检：不开窗口，跑 N 秒后报告房间内看到的玩家数，便于多实例验收 */
    if (netstat_mode) {
        srand((unsigned int)time(NULL));
        g_player.pos = V2(WORLD_W / 2, WORLD_H / 2);
        g_player.aim = V2(1, 0);
        g_player.hp = 100;
        g_player.weapon_index = 0;
        if (!g_net_enabled || !net_init(g_net_room)) return 2;
        double end = net_now() + netstat_secs;
        int last_peers = -1;
        while (net_now() < end) {
            net_poll();
            if (++g_net_tick % NET_SEND_EVERY == 0) net_send_state();
            int peers = net_peer_count();
            if (peers != last_peers) {
                printf("[netstat] room=%d id=%u peers=%d\n", g_net_room, g_net_id, peers);
                fflush(stdout);
                last_peers = peers;
            }
            NET_SLEEP_MS(16);   /* ~60Hz */
        }
        printf("[netstat] final room=%d id=%u peers=%d\n", g_net_room, g_net_id, net_peer_count());
        net_close();
        return 0;
    }

    /* 先把素材全部转好，再开窗口；缓存命中时几乎不耗时 */
    assets_prepare(asset_dir);
    if (prepare_only) return 0;

    SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_MSAA_4X_HINT);
    InitWindow((int)LOGICAL_W, (int)LOGICAL_H, "Last Stand - raylib C");
    SetTargetFPS(FPS);
    HideCursor();
    SetExitKey(KEY_ESCAPE);
    update_viewport();
    init_game(asset_dir);

    /* 验收模式：--shot <file> [frames] 渲染指定帧后截图退出 */
    int shot_mode = 0, shot_frames = 30;
    const char *shot_file = NULL;
    int selfcheck = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--selfcheck") == 0) selfcheck = 1;
        if (strcmp(argv[i], "--shot") == 0 && i + 1 < argc) {
            shot_mode = 1; shot_file = argv[++i];
        } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            shot_frames = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--demo") == 0) {
            g_demo_mode = 1;
        } else if (strcmp(argv[i], "--aim") == 0 && i + 2 < argc) {
            g_demo_aim = V2((float)atof(argv[i + 1]), (float)atof(argv[i + 2]));
            i += 2;
        } else if (strcmp(argv[i], "--walk") == 0) {
            g_walk_mode = 1; g_walk_ticks = 0;
        } else if (strcmp(argv[i], "--ads") == 0) {
            g_ads_forced = 1;
        } else if (strcmp(argv[i], "--weapon") == 0 && i + 1 < argc) {
            switch_weapon(atoi(argv[++i]));
        } else if (strcmp(argv[i], "--reload") == 0) {
            Gun *g = g_player.gun;
            if (!g->no_reload) { g->reloading = 1; g->reload_timer = g->reload_duration * 0.55f; }
        } else if (strcmp(argv[i], "--hp") == 0 && i + 1 < argc) {
            /* 验收用：设置初始血量并触发对应反馈（受伤红闪 / 倒地遮罩） */
            int v = atoi(argv[++i]);
            g_player.hp = (v < 0) ? 0 : (v > MAX_HP ? MAX_HP : v);
            if (g_player.hp == 0) g_dead_timer = 1.5f;
            else if (g_player.hp < MAX_HP) g_damage_flash = 0.9f;
        }
    }

    /* 大分辨率截图：--bigshot <file> 用 1920x1080 视口渲染，验证动态分辨率清晰 */
    int bigshot = 0;
    const char *bigshot_file = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--bigshot") == 0 && i + 1 < argc) {
            bigshot = 1; bigshot_file = argv[++i];
        }
    }
    if (bigshot) {
        /* 走正常主循环渲染，仅设置窗口尺寸 + 截图参数 */
        SetWindowSize(1920, 1080);
        shot_mode = 1;
        shot_file = bigshot_file;
        shot_frames = 8;
        g_demo_mode = 1;
        printf("[bigshot] 目标 1920x1080\n");
    }

    if (selfcheck) {
        int ok = 1;
        /* 玩家贴图：漏加载会降级成蓝色圆，这不是想要的复刻效果 */
        int soldier = tex_find("soldier");
        int soldier_ok = soldier >= 0 && g_tex[soldier].width > 0;
        printf("[selfcheck] 士兵贴图=%s\n", soldier_ok ? "OK" : "MISSING");
        if (!soldier_ok) ok = 0;
        printf("[selfcheck] 武器数=%d\n", g_nguns);
        for (int i = 0; i < g_nguns; i++) {
            Gun *g = &g_guns[i];
            int has_tex = g->nframes > 0 && g->frames[0] >= 0 && g_tex[g->frames[0]].width > 0;
            printf("  [%2d] %-18s frames=%d tex=%s ammo=%d muzzle=(%.2f,%.2f)\n",
                   i, g->name, g->nframes, has_tex ? "OK" : "MISSING", g->mag_size,
                   g_tex_muzzle_x[g->frames[0]], g_tex_muzzle_y[g->frames[0]]);
            if (!has_tex) ok = 0;
        }
        printf("[selfcheck] 音效=%d/%d 设备=%s\n", g_sfx_loaded, SFX_COUNT,
               g_sfx_ready ? "OK" : "无(静默降级)");
        printf("[selfcheck] SVG→PNG 缓存贴图数=%d 缓存目录=%s\n",
               g_tex_n, g_cache_dir);
        /* 死亡公路地图背景贴图必须已加载（尺寸 > 0），否则背景会退回纯网格 */
        {
            int map_ok = (g_map_tex >= 0 && g_map_tex < g_tex_n &&
                          g_tex[g_map_tex].width > 0 && g_tex[g_map_tex].height > 0);
            printf("[selfcheck] 死亡公路地图贴图: idx=%d %dx%d OK=%d\n",
                   g_map_tex, map_ok ? g_tex[g_map_tex].width : 0,
                   map_ok ? g_tex[g_map_tex].height : 0, map_ok);
            if (!map_ok) ok = 0;
        }

        /* 镜头阻尼跟随：模拟向右移动 30 帧后应跟出初始位置且不越界 */
        Vector2 old_pos = g_player.pos, old_vel = g_player.vel, old_cam = g_camera;
        g_player.pos = V2(600, 300);
        g_player.vel = V2(4, 0);
        g_camera = V2(0, 0);
        for (int i = 0; i < 30; i++) camera_step(1.0f / FPS);
        printf("[selfcheck] 镜头阻尼=%.1f camera.x=%.1f (0<%.1f<=%.1f)\n",
               CAMERA_DAMP, g_camera.x, g_camera.x, WORLD_W - VIEW_W);
        if (!(g_camera.x > 0 && g_camera.x <= WORLD_W - VIEW_W)) ok = 0;
        g_player.pos = old_pos; g_player.vel = old_vel; g_camera = old_cam;

        /* mmo 死亡公路地图尺寸 + AABB 空气墙碰撞：
         * 世界 1500×958；高速斜向撞墙不能穿出，且撞墙轴速度清零、另一轴仍可滑动。 */
        printf("[selfcheck] 地图尺寸=%.0fx%.0f (mmo死亡公路 1500x958)\n", WORLD_W, WORLD_H);
        if (!(WORLD_W == 1500.0f && WORLD_H == 958.0f)) ok = 0;
        {
            Vector2 p0 = g_player.pos, v0 = g_player.vel;
            float hw = PLAYER_HIT_W * 0.5f, hh = PLAYER_HIT_H * 0.5f;
            /* 从右上角高速冲向右下角：应被空气墙钳制在边界内 */
            g_player.pos = V2(WORLD_W - hw - 1.0f, WORLD_H - hh - 1.0f);
            Vector2 vel = V2(4000, 4000);          /* 一帧巨大位移，模拟高速穿墙 */
            Vector2 moved = move_with_collision(g_player.pos, vel, &vel);
            int inside = (moved.x >= hw && moved.x <= WORLD_W - hw &&
                          moved.y >= hh && moved.y <= WORLD_H - hh);
            int stopped = (vel.x == 0 && vel.y == 0);
            printf("[selfcheck] AABB空气墙: 撞墙后位置(%.1f,%.1f) 内=%d 速度清零=%d\n",
                   moved.x, moved.y, inside, stopped);
            if (!(inside && stopped)) ok = 0;
            /* 贴右墙时给一个纯向上速度：应仍能沿墙滑动（y 减少、x 不变） */
            g_player.pos = moved;
            Vector2 vel2 = V2(0, -100);
            Vector2 slid = move_with_collision(g_player.pos, vel2, &vel2);
            int slid_ok = (slid.y < moved.y - 1.0f && fabsf(slid.x - moved.x) < 0.01f);
            printf("[selfcheck] 贴墙滑动: y %.1f->%.1f x不变=%d\n", moved.y, slid.y, slid_ok);
            if (!slid_ok) ok = 0;
            /* 绕行：贴右墙给斜向速度，x 被挡但 y 必须继续（"x 不能动就只动 y"）。
             * 复用上面已验证可沿墙滑动的 moved 位置，只把纯 y 速度换成斜向速度。 */
            g_player.pos = moved;
            Vector2 vel3 = V2(4000, -100);
            Vector2 around = move_with_collision(g_player.pos, vel3, &vel3);
            /* 断言核心：x 被挡清零、y 仍能推进（"x 不能动就只动 y"）。
             * 不要求 vel3.y 非零——y 途中若撞到像素障碍被清零属正常。 */
            int around_ok = (around.y < moved.y - 1.0f && vel3.x == 0);
            printf("[selfcheck] 撞墙绕行: x被挡=%d y继续=%.1f->%.1f 绕行OK=%d\n",
                   vel3.x == 0, moved.y, around.y, around_ok);
            if (!around_ok) ok = 0;
            /* 斜面绕行：纯 x 前进被挡、但侧移能通时，应自动侧移一个 step（y 变化），
             * 且速度大小保持（转到 y 轴）。动态搜索满足条件的点。 */
            int slope_found = 0;
            for (float ty = 100.0f; ty < 850.0f && !slope_found; ty += 11.0f) {
                for (float tx = 100.0f; tx < 1400.0f; tx += 11.0f) {
                    Vector2 c = V2(tx, ty);
                    if (aabb_blocked(c, hw, hh)) continue;
                    if (!world_solid(tx + hw + MOVE_STEP_MAX, ty)) continue;   /* 右方被挡 */
                    if (slide_direction(c, 0, MOVE_STEP_MAX, hw, hh) == 0) continue; /* 侧移可绕 */
                    Vector2 v = V2(60, 0);
                    Vector2 r = move_with_collision(c, v, &v);
                    int slid_y = fabsf(r.y - ty) > 0.5f;   /* 核心：纯 x 被挡时自动侧移绕行 */
                    printf("[selfcheck] 斜面绕行: (%.0f,%.0f)→(%.0f,%.0f) 侧移绕行=%d 末速(%.0f,%.0f)\n",
                           tx, ty, r.x, r.y, slid_y, v.x, v.y);
                    if (!slid_y) ok = 0;
                    slope_found = 1; break;
                }
            }
            if (!slope_found) printf("[selfcheck] 斜面绕行: 未找到测试点（跳过）\n");
            g_player.pos = p0; g_player.vel = v0;
        }

        /* scratch 视野：逻辑 800×600 但世界窗口=480×360，放大 1.667 倍 */
        {
            int zoom_ok = (fabsf(VIEW_W - 480.0f) < 0.01f && fabsf(VIEW_H - 360.0f) < 0.01f
                           && WORLD_ZOOM > 1.6f && WORLD_ZOOM < 1.7f);
            /* 鼠标屏幕中心换算到世界应落在相机 + 240/180 */
            Vector2 mo0 = g_mouse_override;
            g_mouse_override = V2(LOGICAL_W / 2, LOGICAL_H / 2);
            Vector2 wc = mouse_world();
            Vector2 expect = vadd(g_camera, V2(VIEW_W / 2, VIEW_H / 2));
            float mr = sqrtf(vlen2(vsub(wc, expect)));
            g_mouse_override = mo0;
            printf("[selfcheck] scratch视野=%.0fx%.0f 放大=%.3f 鼠标中心→世界误差=%.3f\n",
                   VIEW_W, VIEW_H, WORLD_ZOOM, mr);
            if (!(zoom_ok && mr < 0.5f)) ok = 0;
        }

        /* 像素碰撞：碰撞箱 PNG 已加载；出生点可通行；障碍点 world_solid=1 */
        {
            int col_ok = (g_col_mask != NULL && g_col_w > 0 && g_col_h > 0);
            Vector2 spawn = safe_spawn();
            int spawn_free = !aabb_blocked(spawn, PLAYER_HIT_W * 0.5f, PLAYER_HIT_H * 0.5f);
            int road_free = !world_solid(400, 300);
            /* 视觉图与碰撞图共享原始坐标系、viewBox 不同；映射修正后同一坐标点两图对齐：
             * 世界中心 (750,479) 在视觉图是公路，碰撞图也不该再误判为障碍。 */
            int center_clear = !world_solid(750, 479);
            /* 动态找一个真实障碍像素，确认 world_solid 能识别（映射没把障碍整体挪走） */
            int found_obstacle = 0;
            for (float ty = 100.0f; ty < 850.0f && !found_obstacle; ty += 13.0f)
                for (float tx = 100.0f; tx < 1400.0f; tx += 13.0f)
                    if (world_solid(tx, ty)) { found_obstacle = 1; break; }
            printf("[selfcheck] 像素碰撞: 位图=%dx%d 加载=%d 出生点通=%d(%.0f,%.0f) 公路通=%d 中心通=%d 障碍可识别=%d\n",
                   g_col_w, g_col_h, col_ok, spawn_free, spawn.x, spawn.y,
                   road_free, center_clear, found_obstacle);
            if (!(col_ok && spawn_free && road_free && center_clear && found_obstacle)) ok = 0;
        }

        /* 开镜：镜头焦点应往鼠标方向平移，鼠标越靠边偏移越大（有上限） */
        {
            Vector2 p0 = g_player.pos, v0 = g_player.vel, c0 = g_camera;
            int ads0 = g_ads; Vector2 mo0 = g_mouse_override;
            g_ads = 1; g_mouse_override = V2(0, 0);
            g_player.pos = V2(WORLD_W / 2, WORLD_H / 2); g_player.vel = V2(0, 0);
            /* 鼠标在屏幕中心：镜头应基本居中（玩家居中） */
            g_mouse_override = V2(LOGICAL_W / 2, LOGICAL_H / 2);
            Vector2 t_center = camera_target();
            /* 鼠标在屏幕右侧：镜头焦点应往右移 */
            g_mouse_override = V2(LOGICAL_W - 1, LOGICAL_H / 2);
            Vector2 t_right = camera_target();
            /* 鼠标在屏幕底部：镜头焦点应往下移 */
            g_mouse_override = V2(LOGICAL_W / 2, LOGICAL_H - 1);
            Vector2 t_down = camera_target();
            float dx = t_right.x - t_center.x, dy = t_down.y - t_center.y;
            printf("[selfcheck] 开镜镜头: 鼠标右移 dx=%.1f 鼠标下移 dy=%.1f (期望 >0，上限<=%.0f)\n",
                   dx, dy, LOGICAL_W * ADS_CAM_MAX / WORLD_ZOOM);
            if (!(dx > 1.0f && dy > 1.0f
                  && dx <= LOGICAL_W * ADS_CAM_MAX / WORLD_ZOOM + 1.0f
                  && dy <= LOGICAL_H * ADS_CAM_MAX / WORLD_ZOOM + 1.0f)) ok = 0;
            g_player.pos = p0; g_player.vel = v0; g_camera = c0;
            g_ads = ads0; g_mouse_override = mo0;
        }

        /* 后坐力：玩家位移永久保留（不回弹），准星 kick 会衰减归位；且不能把玩家推进墙里 */
        {
            Vector2 p0 = g_player.pos, a0 = g_player.aim;
            float cr0 = g_cross_rise, ck0 = g_cross_kick;
            float hw = PLAYER_HIT_W * 0.5f, hh = PLAYER_HIT_H * 0.5f;
            /* 选一个四周可通行的公路点（世界中心是障碍车辆，不能用） */
            Vector2 start = V2(SPAWN_X, SPAWN_Y);
            for (int try_n = 0; try_n < 400 && aabb_blocked(start, hw, hh); try_n++)
                start.y -= 4.0f;
            g_player.pos = start;
            g_player.aim = V2(1, 0);
            on_fired();
            float pushed = start.x - g_player.pos.x;             /* 应后退 RECOIL_PUSH */
            int not_in_wall = !aabb_blocked(g_player.pos, hw, hh);
            for (int i = 0; i < 120; i++) {                      /* 模拟 2 秒衰减 */
                float decay = powf(0.94f, 1.0f);
                g_cross_rise *= decay; g_cross_kick *= decay;
                if (g_cross_kick < 0.01f) { g_cross_rise = 0; g_cross_kick = 0; }
            }
            float stayed = start.x - g_player.pos.x;             /* 位移应原地保持 */
            printf("[selfcheck] 后坐力: 推开=%.1f 残留=%.1f (期望 %.1f/%.1f) 不进墙=%d 准星归位=%s\n",
                   pushed, stayed, RECOIL_PUSH, RECOIL_PUSH, not_in_wall,
                   g_cross_kick < 0.01f ? "OK" : "FAIL");
            if (!(fabsf(pushed - RECOIL_PUSH) < 0.01f && fabsf(stayed - RECOIL_PUSH) < 0.01f
                  && not_in_wall && g_cross_kick < 0.01f)) ok = 0;

            /* 朝墙后退：动态搜索一个右侧紧邻障碍、且自身可通行的点，朝左射击
             * （aim=-x → 后坐力 +x 推进障碍），必须被像素障碍挡住、不能进墙。 */
            Vector2 wp = V2(0, 0);
            int found = 0;
            for (float ty = 200.0f; ty < 700.0f && !found; ty += 7.0f) {
                for (float tx = 100.0f; tx < 1400.0f; tx += 7.0f) {
                    Vector2 cand = V2(tx, ty);
                    if (!aabb_blocked(cand, hw, hh) && world_solid(tx + hw + 6.0f, ty)) {
                        wp = cand; found = 1; break;
                    }
                }
            }
            if (found) {
                g_player.pos = wp;
                g_player.aim = V2(-1, 0);                /* 朝左射 → 右退 → 撞障碍 */
                on_fired();
                int wall_safe = !aabb_blocked(g_player.pos, hw, hh);
                printf("[selfcheck] 后坐力撞墙: 起点(%.0f,%.0f)→(%.0f,%.0f) 不进墙=%d\n",
                       wp.x, wp.y, g_player.pos.x, g_player.pos.y, wall_safe);
                if (!wall_safe) ok = 0;
            } else {
                printf("[selfcheck] 后坐力撞墙: 未找到测试点（跳过）\n");
            }
            g_player.pos = p0; g_player.aim = a0; g_cross_rise = cr0; g_cross_kick = ck0;
        }

        /* 枪口：应落在玩家身前、距离约等于枪宽，且左右朝向对称 */
        {
            Vector2 p0 = g_player.pos, a0 = g_player.aim;
            g_player.pos = V2(WORLD_W / 2, WORLD_H / 2);
            g_player.aim = V2(1, 0);
            Vector2 mr = gun_muzzle_world(g_player.pos, g_player.aim, g_player.gun);
            g_player.aim = V2(-1, 0);
            Vector2 ml = gun_muzzle_world(g_player.pos, g_player.aim, g_player.gun);
            float dr = mr.x - g_player.pos.x, dl = g_player.pos.x - ml.x;
            float gw = gun_draw_w(g_player.gun);
            printf("[selfcheck] 枪口: 右=%.1f 左=%.1f 枪宽=%.1f (应 0<距离<枪宽+握把前移)\n", dr, dl, gw);
            if (!(dr > 0 && dl > 0 && dr < gw + 16 && dl < gw + 16)) ok = 0;

            /* 斜向瞄准：枪口相对玩家的偏移必须与 aim 同向（点积>0），
             * 且垂直于 aim 的分量很小。这条专门防"朝左斜瞄时枪口 y 翻转"的回归。 */
            float worst_cos = 2.0f;
            const float diagonals[4][2] = {{0.707f,0.707f},{0.707f,-0.707f},
                                            {-0.707f,0.707f},{-0.707f,-0.707f}};
            for (int k = 0; k < 4; k++) {
                Vector2 a = V2(diagonals[k][0], diagonals[k][1]);
                g_player.aim = a;
                Vector2 m = gun_muzzle_world(g_player.pos, a, g_player.gun);
                Vector2 off = vsub(m, g_player.pos);
                float ca = vdot(vnorm(off), a);   /* 与瞄准方向的夹角余弦，应接近 1 */
                if (ca < worst_cos) worst_cos = ca;
            }
            printf("[selfcheck] 枪口斜向对齐: 最小余弦=%.3f (应 >0.9)\n", worst_cos);
            if (!(worst_cos > 0.9f)) ok = 0;
            g_player.pos = p0; g_player.aim = a0;
        }

        /* 血量：连续扣血递减、归零触发倒地、重生满血、血色随血量变化 */
        {
            int hp0 = g_player.hp;
            float dead0 = g_dead_timer;
            Vector2 p0 = g_player.pos, v0 = g_player.vel, c0 = g_camera;
            g_player.hp = MAX_HP; g_dead_timer = 0;
            damage_local(30);
            int h1 = g_player.hp;
            damage_local(40);
            int h2 = g_player.hp;
            damage_local(50);
            int h3 = g_player.hp;
            float dead = g_dead_timer;
            Color full = hp_color(MAX_HP), low = hp_color(10);
            respawn_player();
            int hr = g_player.hp;
            printf("[selfcheck] 血量: %d→%d→%d→%d 倒地=%.1fs 重生=%d 满绿=%s 低红=%s\n",
                   MAX_HP, h1, h2, h3, dead, hr,
                   full.g > full.r ? "OK" : "FAIL", low.r > low.g ? "OK" : "FAIL");
            if (!(h1 == 70 && h2 == 30 && h3 == 0 && dead > 0 && hr == MAX_HP &&
                  full.g > full.r && low.r > low.g)) ok = 0;
            g_player.hp = hp0; g_dead_timer = dead0;
            g_player.pos = p0; g_player.vel = v0; g_camera = c0;
            g_damage_flash = 0; g_hit_marker = 0;

            /* 远程扣血：本地子弹命中后的镜像扣血 + 网络覆盖保护期 */
            RemotePlayer rr;
            memset(&rr, 0, sizeof(rr));
            rr.active = 1; rr.hp = MAX_HP; rr.last_seen = net_now();
            damage_remote(&rr, 25);
            int rhp = rr.hp;
            int locked = rr.hp_lock_until > net_now();
            printf("[selfcheck] 远程扣血: %d→%d 保护期=%s\n", MAX_HP, rhp,
                   locked ? "OK" : "FAIL");
            if (!(rhp == 75 && locked)) ok = 0;
            g_hit_marker = 0;
        }

        /* 联机：网络包字节序往返（float 位模式 + 武器/血量打包） */
        {
            NetState p;
            memset(&p, 0, sizeof(p));
            p.magic = htonl(NET_MAGIC);
            p.id = htonl(0x12345678u);
            p.x = net_pack_f(123.5f);
            p.y = net_pack_f(-45.25f);
            p.weapon_hp = htonl(((uint32_t)7 << 16) | (uint32_t)88);
            p.fire_seq = htonl(42);
            uint32_t wh = ntohl(p.weapon_hp);
            int net_ok = (ntohl(p.magic) == NET_MAGIC) &&
                         (ntohl(p.id) == 0x12345678u) &&
                         (fabsf(net_unpack_f(p.x) - 123.5f) < 1e-4f) &&
                         (fabsf(net_unpack_f(p.y) + 45.25f) < 1e-4f) &&
                         ((wh >> 16) == 7) && ((wh & 0xFFFFu) == 88) &&
                         (ntohl(p.fire_seq) == 42);
            printf("[selfcheck] 联机包=%zuB 字节序往返=%s 房间上限=%d\n",
                   sizeof(NetState), net_ok ? "OK" : "FAIL", NET_ROOM_MAX);
            if (!net_ok) ok = 0;
        }

        /* 动态分辨率：直接验证缩放公式（不依赖 SetWindowSize 的异步生效） */
        float sc; int ox, oy;
        compute_viewport(1920, 1080, &sc, &ox, &oy);
        printf("[selfcheck] 1920x1080: scale=%.3f offset=(%d,%d)\n", sc, ox, oy);
        if (sc < 1.5f) ok = 0;
        /* 背景覆盖：可见世界范围按整个窗口算，letterbox 黑边也要铺网格 */
        float bg_w = 1920.0f / sc, bg_h = 1080.0f / sc;
        printf("[selfcheck] 背景覆盖=%.0fx%.0f 世界单位 (逻辑 %.0fx%.0f, 黑边=%s)\n",
               bg_w, bg_h, LOGICAL_W, LOGICAL_H, (ox > 0 || oy > 0) ? "有" : "无");
        if (!(bg_w >= LOGICAL_W && bg_h >= LOGICAL_H)) ok = 0;
        printf("[selfcheck] %s\n", ok ? "ALL PASS" : "FAIL");
        for (int i = 0; i < g_tex_n; i++) if (g_tex[i].id) UnloadTexture(g_tex[i]);
        if (g_font_loaded) UnloadFont(g_font);
        sfx_close();
        CloseWindow();
        return ok ? 0 : 1;
    }

    /* 联机：初始化失败时降级为单机，不影响游戏 */
    if (g_net_enabled && !net_init(g_net_room)) g_net_enabled = 0;

    while (!WindowShouldClose()) {
        /* F 全屏切换 */
        if (IsKeyPressed(KEY_F)) {
            g_fullscreen = !g_fullscreen;
            ToggleFullscreen();
            update_viewport();
        }
        /* 数字键直选 */
        for (int i = 0; i < 9; i++) {
            if (IsKeyPressed(KEY_ONE + i)) switch_weapon(i);
        }
        if (IsKeyPressed(KEY_ZERO)) switch_weapon(9);
        if (IsKeyPressed(KEY_Q)) switch_weapon((g_weapon_index - 1 + g_nguns) % g_nguns);
        if (IsKeyPressed(KEY_E)) switch_weapon((g_weapon_index + 1) % g_nguns);
        if (IsKeyPressed(KEY_R)) {
            Gun *g = g_player.gun;
            if (!g->no_reload && !g->reloading && g->ammo < g->mag_size) {
                g->reloading = 1; g->reload_timer = 0;
                sfx_play(g->sfx_reload);
            }
        }
        /* 视口自适应：每帧刷新（开销极小，且不依赖 resize 事件） */
        update_viewport();

        update_game(GetFrameTime());
        render();

        if (shot_mode) {
            /* bigshot：等渲染缓冲真正到 1920 再计帧，避开 resize 异步 */
            if (bigshot && GetRenderWidth() < 1900) continue;
            shot_frames--;
            if (shot_frames <= 0) {
                TakeScreenshot(shot_file);
                printf("[shot] saved %s (%dx%d)\n", shot_file, GetRenderWidth(), GetRenderHeight());
                if (g_walk_mode)
                    printf("[walk] player=(%.1f,%.1f) camera=(%.1f,%.1f)\n",
                           g_player.pos.x, g_player.pos.y, g_camera.x, g_camera.y);
                break;
            }
        }
    }

    net_close();
    for (int i = 0; i < g_tex_n; i++) if (g_tex[i].id) UnloadTexture(g_tex[i]);
    if (g_font_loaded) UnloadFont(g_font);
    sfx_close();
    CloseWindow();
    return 0;
}
