// PKG Queue — select PKGs on USB with checkboxes, set order, install like Debug Settings.
// Build: OpenOrbis PS4 toolchain (C only). Jailbreak: libjbc (sleirsgoevy). Install: BGFT (as flatz RPI / IPI).

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>

#include <orbis/libkernel.h>
#include <orbis/Sysmodule.h>
#include <orbis/SystemService.h>
#include <orbis/UserService.h>
#include <orbis/VideoOut.h>
#include <orbis/Pad.h>
#include <orbis/Bgft.h>

#include "font8x8_basic.h"
/* libjbc API (declared here to avoid its defs.h clashing with musl types) */
struct jbc_cred {
    uint32_t uid, ruid, svuid, rgid, svgid;
    uintptr_t prison, cdir, rdir, jdir;
    uint64_t sceProcType, sonyCred, sceProcCap;
};
int jbc_get_cred(struct jbc_cred*);
int jbc_jailbreak_cred(struct jbc_cred*);
int jbc_set_cred(const struct jbc_cred*);

#define APP_NAME "PKG QUEUE"
#define APP_VER  "1.0"

/* ------------------------------------------------------------------ */
/* Video                                                               */
/* ------------------------------------------------------------------ */
#define SCR_W 1920
#define SCR_H 1080
#define FB_SIZE_ALIGNED 0x800000 /* 1920*1080*4 = 0x7E9000 -> 8 MiB */

static int g_video = -1;
static uint32_t* g_fb[2];
static int g_fbi = 0;
static OrbisKernelEqueue g_flipq;
static int64_t g_frame = 0;

static int video_init(void) {
    g_video = sceVideoOutOpen(255 /* ORBIS_VIDEO_USER_MAIN */, 0 /* BUS_MAIN */, 0, NULL);
    if (g_video < 0) return -1;

    off_t off = 0;
    size_t total = FB_SIZE_ALIGNED * 2;
    if (sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(), total, 0x200000, 3, &off)) return -2;
    void* mem = NULL;
    if (sceKernelMapDirectMemory(&mem, total, 0x33, 0, off, 0x200000)) return -3;
    g_fb[0] = (uint32_t*)mem;
    g_fb[1] = (uint32_t*)((uint8_t*)mem + FB_SIZE_ALIGNED);

    if (sceKernelCreateEqueue(&g_flipq, "pkgq flip")) return -4;
    sceVideoOutAddFlipEvent(g_flipq, g_video, NULL);
    sceVideoOutSetFlipRate(g_video, 0);

    OrbisVideoOutBufferAttribute attr;
    sceVideoOutSetBufferAttribute(&attr, 0x80000000, 1, 0, SCR_W, SCR_H, SCR_W);
    if (sceVideoOutRegisterBuffers(g_video, 0, (void* const*)g_fb, 2, &attr)) return -5;
    return 0;
}

static void video_flip(void) {
    sceVideoOutSubmitFlip(g_video, g_fbi, 1 /* VSYNC */, g_frame);
    for (;;) {
        OrbisVideoOutFlipStatus st;
        sceVideoOutGetFlipStatus(g_video, &st);
        if (st.flipArg == g_frame) break;
        OrbisKernelEvent ev; int n;
        if (sceKernelWaitEqueue(g_flipq, &ev, 1, &n, 0)) break;
    }
    g_frame++;
    g_fbi ^= 1;
}

/* ------------------------------------------------------------------ */
/* Drawing                                                             */
/* ------------------------------------------------------------------ */
#define C_BG     0xFF0E0F13
#define C_PANEL  0xFF181A21
#define C_SEL    0xFF2B3A67
#define C_TEXT   0xFFE8E8EC
#define C_DIM    0xFF8A8D98
#define C_ACC    0xFF5B8CFF
#define C_OK     0xFF39C97A
#define C_WARN   0xFFFFB547
#define C_ERR    0xFFFF5B5B

static void fill(int x, int y, int w, int h, uint32_t c) {
    uint32_t* fb = g_fb[g_fbi];
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > SCR_W) w = SCR_W - x;
    if (y + h > SCR_H) h = SCR_H - y;
    for (int j = 0; j < h; j++) {
        uint32_t* row = fb + (y + j) * SCR_W + x;
        for (int i = 0; i < w; i++) row[i] = c;
    }
}

static int text(int x, int y, int s, uint32_t c, const char* str) {
    uint32_t* fb = g_fb[g_fbi];
    for (; *str; str++) {
        unsigned ch = (unsigned char)*str;
        if (ch >= 128) ch = '?';
        const unsigned char* g = (const unsigned char*)font8x8_basic[ch];
        for (int ry = 0; ry < 8; ry++)
            for (int rx = 0; rx < 8; rx++)
                if (g[ry] & (1 << rx))
                    for (int sy = 0; sy < s; sy++) {
                        int py = y + ry * s + sy;
                        if (py < 0 || py >= SCR_H) continue;
                        for (int sx = 0; sx < s; sx++) {
                            int px = x + rx * s + sx;
                            if (px >= 0 && px < SCR_W) fb[py * SCR_W + px] = c;
                        }
                    }
        x += 8 * s;
    }
    return x;
}

/* draw text truncated to max chars */
static int textn(int x, int y, int s, uint32_t c, const char* str, int maxc) {
    char buf[256];
    int n = (int)strlen(str);
    if (maxc > 255) maxc = 255;
    if (n > maxc) { memcpy(buf, str, maxc - 2); buf[maxc - 2] = '.'; buf[maxc - 1] = '.'; buf[maxc] = 0; }
    else { memcpy(buf, str, n + 1); }
    return text(x, y, s, c, buf);
}

/* ------------------------------------------------------------------ */
/* Notifications                                                       */
/* ------------------------------------------------------------------ */
static void notify(const char* msg) {
    OrbisNotificationRequest req;
    memset(&req, 0, sizeof(req));
    req.type = NotificationRequest;
    req.targetId = -1;
    strncpy(req.message, msg, sizeof(req.message) - 1);
    sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
}

/* ------------------------------------------------------------------ */
/* PKG parsing                                                         */
/* ------------------------------------------------------------------ */
enum { KIND_GAME = 0, KIND_PATCH = 1, KIND_DLC = 2, KIND_OTHER = 3 };
static const char* kind_name[] = { "GAME", "UPD ", "DLC ", "??? " };
static const uint32_t kind_col[] = { C_OK, C_WARN, C_ACC, C_DIM };

typedef struct {
    char path[512];
    char file[256];
    char title[128];
    char title_id[16];
    char content_id[40];
    char version[16];
    uint32_t content_type;
    uint64_t size;
    int kind;
    bool checked;
    /* install state */
    int state;      /* 0 none, 1 queued, 2 installing, 3 done, 4 error, 5 already */
    int err;
    int task;
} Pkg;

#define MAX_PKGS 512
static Pkg g_pkgs[MAX_PKGS];
static int g_count = 0;

static uint32_t be32(const uint8_t* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static uint32_t le32(const uint8_t* p) { return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint16_t le16(const uint8_t* p) { return p[0] | (p[1] << 8); }

static int pread_all(int fd, void* buf, size_t len, off_t off) {
    if (lseek(fd, off, SEEK_SET) != off) return -1;
    size_t got = 0;
    while (got < len) {
        ssize_t r = read(fd, (uint8_t*)buf + got, len - got);
        if (r <= 0) return -1;
        got += (size_t)r;
    }
    return 0;
}

static void sfo_get(const uint8_t* sfo, uint32_t sz, const char* key, char* out, size_t outsz) {
    out[0] = 0;
    if (sz < 20 || memcmp(sfo, "\0PSF", 4)) return;
    uint32_t kt = le32(sfo + 8), dt = le32(sfo + 12), n = le32(sfo + 16);
    for (uint32_t i = 0; i < n && 20 + i * 16 + 16 <= sz; i++) {
        const uint8_t* e = sfo + 20 + i * 16;
        uint32_t ko = kt + le16(e), len = le32(e + 4), dof = dt + le32(e + 12);
        if (ko >= sz || dof >= sz) continue;
        if (strcmp((const char*)sfo + ko, key)) continue;
        if (dof + len > sz) len = sz - dof;
        size_t c = len < outsz - 1 ? len : outsz - 1;
        memcpy(out, sfo + dof, c);
        out[c] = 0;
        return;
    }
}

static void ascii_clean(char* s) {
    int bad = 0, n = 0;
    for (char* p = s; *p; p++, n++) if ((unsigned char)*p >= 128 || (unsigned char)*p < 32) { *p = '?'; bad++; }
    if (n && bad * 2 > n) s[0] = 0; /* mostly non-latin -> fall back to file name */
}

static bool pkg_read_info(Pkg* p) {
    int fd = open(p->path, O_RDONLY, 0);
    if (fd < 0) return false;
    uint8_t hdr[0x80];
    memset(hdr, 0, sizeof(hdr));
    bool ok = false;
    uint8_t* tbl = NULL; uint8_t* sfo = NULL;
    if (pread_all(fd, hdr, sizeof(hdr), 0)) goto out;
    if (be32(hdr) != 0x7F434E54) goto out;
    p->content_type = be32(hdr + 0x74);
    uint32_t cnt = be32(hdr + 0x10), toff = be32(hdr + 0x18);
    if (cnt == 0 || cnt > 4096) goto out;
    tbl = malloc(cnt * 32);
    if (!tbl || pread_all(fd, tbl, cnt * 32, toff)) goto out;
    for (uint32_t i = 0; i < cnt; i++) {
        const uint8_t* e = tbl + i * 32;
        if (be32(e) != 0x1000) continue; /* param.sfo */
        uint32_t off = be32(e + 16), sz = be32(e + 20);
        if (sz == 0 || sz > 0x10000) break;
        sfo = malloc(sz);
        if (!sfo || pread_all(fd, sfo, sz, off)) break;
        char cat[8];
        sfo_get(sfo, sz, "TITLE", p->title, sizeof(p->title));
        sfo_get(sfo, sz, "TITLE_ID", p->title_id, sizeof(p->title_id));
        sfo_get(sfo, sz, "CONTENT_ID", p->content_id, sizeof(p->content_id));
        sfo_get(sfo, sz, "APP_VER", p->version, sizeof(p->version));
        if (!p->version[0]) sfo_get(sfo, sz, "VERSION", p->version, sizeof(p->version));
        sfo_get(sfo, sz, "CATEGORY", cat, sizeof(cat));
        if (!strncmp(cat, "gd", 2)) p->kind = KIND_GAME;
        else if (!strncmp(cat, "gp", 2)) p->kind = KIND_PATCH;
        else if (!strncmp(cat, "ac", 2)) p->kind = KIND_DLC;
        else p->kind = KIND_OTHER;
        ascii_clean(p->title);
        ok = true;
        break;
    }
out:
    free(tbl); free(sfo);
    close(fd);
    if (!p->content_id[0] && be32(hdr) == 0x7F434E54) { /* content id is also in header at 0x40 */
        memcpy(p->content_id, hdr + 0x40, 36); p->content_id[36] = 0;
    }
    return ok;
}

static bool ends_pkg(const char* n) {
    size_t l = strlen(n);
    if (l < 4) return false;
    const char* e = n + l - 4;
    return (e[0] == '.') && (e[1] == 'p' || e[1] == 'P') && (e[2] == 'k' || e[2] == 'K') && (e[3] == 'g' || e[3] == 'G');
}

static void scan_dir(const char* dir, int depth) {
    DIR* d = opendir(dir);
    if (!d) return;
    struct dirent* e;
    while ((e = readdir(d)) && g_count < MAX_PKGS) {
        if (e->d_name[0] == '.') continue;
        char path[512];
        snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
        if (e->d_type == DT_DIR) {
            if (depth > 0 && strcmp(e->d_name, "$RECYCLE.BIN") && strcmp(e->d_name, "System Volume Information"))
                scan_dir(path, depth - 1);
            continue;
        }
        if (!ends_pkg(e->d_name)) continue;
        Pkg* p = &g_pkgs[g_count];
        memset(p, 0, sizeof(*p));
        strncpy(p->path, path, sizeof(p->path) - 1);
        strncpy(p->file, e->d_name, sizeof(p->file) - 1);
        struct stat st;
        if (stat(path, &st) == 0) p->size = (uint64_t)st.st_size;
        p->kind = KIND_OTHER;
        p->task = -1;
        if (!pkg_read_info(p)) p->kind = KIND_OTHER;
        if (!p->title[0]) { strncpy(p->title, p->file, sizeof(p->title) - 1); ascii_clean(p->title); }
        g_count++;
    }
    closedir(d);
}

static void scan_all(void) {
    g_count = 0;
    char m[32];
    for (int i = 0; i < 8; i++) {
        snprintf(m, sizeof(m), "/mnt/usb%d", i);
        scan_dir(m, 2);
    }
    scan_dir("/data/pkg", 1);
}

static int cmp_default(const void* a, const void* b) {
    const Pkg* x = a; const Pkg* y = b;
    if (x->kind != y->kind) return x->kind - y->kind; /* games, updates, dlc */
    int c = strcmp(x->title_id, y->title_id);
    if (c) return c;
    c = strcmp(x->version, y->version);
    if (c) return c;
    return strcmp(x->file, y->file);
}

/* ------------------------------------------------------------------ */
/* BGFT install                                                        */
/* ------------------------------------------------------------------ */
/* Same layout as OrbisBgftDownloadParam but packageSize as 64-bit (as in flatz RPI);
   it is the last field and sits in the struct's tail padding either way. */
typedef struct {
    int32_t userId;
    int32_t entitlementType;
    const char* id;
    const char* contentUrl;
    const char* contentExUrl;
    const char* contentName;
    const char* iconPath;
    const char* skuId;
    int32_t option;
    const char* playgoScenarioId;
    const char* releaseDate;
    const char* packageType;
    const char* packageSubType;
    uint64_t packageSize;
} DlParam;
typedef struct { DlParam p; uint32_t slot; } DlParamEx;

#define BGFT_ERR_ALREADY 0x80990088

static OrbisBgftInitParams g_bgft;
static int32_t g_user = -1;

static int bgft_start(void) {
    memset(&g_bgft, 0, sizeof(g_bgft));
    g_bgft.heapSize = 1 * 1024 * 1024;
    g_bgft.heap = malloc(g_bgft.heapSize);
    if (!g_bgft.heap) return -1;
    memset(g_bgft.heap, 0, g_bgft.heapSize);
    return sceBgftServiceIntInit(&g_bgft);
}

static int install_one(Pkg* p) {
    const char* ptype = NULL;
    switch (p->content_type) {
        case 0x1A: ptype = "PS4GD"; break;
        case 0x1B: ptype = "PS4AC"; break;
        case 0x1C: ptype = "PS4AL"; break;
        case 0x1E: ptype = "PS4DP"; break;
    }
    DlParamEx ex;
    memset(&ex, 0, sizeof(ex));
    ex.p.userId = g_user;
    ex.p.entitlementType = 5;
    ex.p.id = p->content_id;
    ex.p.contentUrl = p->path;
    ex.p.contentName = p->title;
    ex.p.iconPath = "";
    ex.p.playgoScenarioId = "0";
    ex.p.option = ORBIS_BGFT_TASK_OPT_DISABLE_CDN_QUERY_PARAM;
    ex.p.packageType = ptype;
    ex.p.packageSubType = "";
    ex.p.packageSize = p->size;
    ex.slot = 0;

    int task = -1;
    int ret = sceBgftServiceIntDownloadRegisterTaskByStorageEx((OrbisBgftDownloadParamEx*)&ex, &task);
    if (ret && ret != (int)BGFT_ERR_ALREADY && p->kind == KIND_PATCH) {
        task = -1;
        ret = sceBgftServiceIntDebugDownloadRegisterPkg((OrbisBgftDownloadParam*)&ex.p, &task);
    }
    if (ret && ret != (int)BGFT_ERR_ALREADY) {
        task = -1;
        ret = sceBgftServiceIntDownloadRegisterTask((OrbisBgftDownloadParam*)&ex.p, &task);
    }
    if (ret == (int)BGFT_ERR_ALREADY) { p->state = 5; p->err = ret; return 1; }
    if (ret) { p->state = 4; p->err = ret; return -1; }

    ret = sceBgftServiceDownloadStartTask(task);
    if (ret) ret = sceBgftServiceIntDownloadStartTask(task);
    if (ret) { p->state = 4; p->err = ret; return -1; }
    p->task = task;
    p->state = 2;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Input                                                               */
/* ------------------------------------------------------------------ */
static int g_pad = -1;
static uint32_t g_prev = 0, g_held_ms = 0;

/* returns newly pressed buttons (with auto-repeat for d-pad) */
static uint32_t pad_poll(uint32_t* held_out) {
    OrbisPadData d;
    memset(&d, 0, sizeof(d));
    if (scePadReadState(g_pad, &d) || !d.connected) { if (held_out) *held_out = 0; return 0; }
    uint32_t now = d.buttons;
    uint32_t pressed = now & ~g_prev;
    const uint32_t rep = ORBIS_PAD_BUTTON_UP | ORBIS_PAD_BUTTON_DOWN | ORBIS_PAD_BUTTON_L1 | ORBIS_PAD_BUTTON_R1;
    if ((now & rep) && (now & rep) == (g_prev & rep)) {
        g_held_ms += 16;
        if (g_held_ms > 350 && (g_held_ms % 64) < 16) pressed |= now & rep;
    } else g_held_ms = 0;
    g_prev = now;
    if (held_out) *held_out = now;
    return pressed;
}

/* ------------------------------------------------------------------ */
/* UI                                                                  */
/* ------------------------------------------------------------------ */
#define ROW_H 40
#define LIST_Y 170
#define ROWS 20

static int g_cur = 0, g_top = 0;
static bool g_seq = true; /* one-by-one: wait for each install to finish */
static char g_status[256] = "";

static int checked_count(uint64_t* bytes) {
    int n = 0; uint64_t b = 0;
    for (int i = 0; i < g_count; i++) if (g_pkgs[i].checked) { n++; b += g_pkgs[i].size; }
    if (bytes) *bytes = b;
    return n;
}

static void fmt_size(uint64_t b, char* out, size_t n) {
    if (b >= (1ULL << 30)) snprintf(out, n, "%.2f GB", (double)b / (double)(1ULL << 30));
    else snprintf(out, n, "%.0f MB", (double)b / (double)(1ULL << 20));
}

static void draw_header(const char* sub) {
    fill(0, 0, SCR_W, SCR_H, C_BG);
    fill(0, 0, SCR_W, 120, C_PANEL);
    text(60, 30, 5, C_TEXT, APP_NAME);
    text(60 + 10 * 40 + 20, 54, 2, C_DIM, "v" APP_VER);
    text(60, 90, 2, C_DIM, sub);
}

static void draw_list(void) {
    uint64_t bytes; int n = checked_count(&bytes);
    char sub[160], sz[32];
    fmt_size(bytes, sz, sizeof(sz));
    snprintf(sub, sizeof(sub), "%d PKG found  |  %d selected (%s)  |  order = top to bottom", g_count, n, sz);
    draw_header(sub);

    if (g_count == 0) {
        text(60, 300, 4, C_TEXT, "No .pkg files found.");
        text(60, 380, 3, C_DIM, "Plug in USB (exFAT/FAT32) with .pkg files, then press TRIANGLE");
        text(60, 430, 3, C_DIM, "Scanned: /mnt/usb0-7 (2 folders deep), /data/pkg");
    }

    if (g_cur < g_top) g_top = g_cur;
    if (g_cur >= g_top + ROWS) g_top = g_cur - ROWS + 1;

    int order = 0;
    for (int i = 0; i < g_top; i++) if (g_pkgs[i].checked) order++;

    for (int r = 0; r < ROWS && g_top + r < g_count; r++) {
        int i = g_top + r;
        Pkg* p = &g_pkgs[i];
        int y = LIST_Y + r * ROW_H;
        if (i == g_cur) fill(40, y - 6, SCR_W - 80, ROW_H, C_SEL);
        if (p->checked) order++;

        /* checkbox */
        fill(60, y, 24, 24, p->checked ? C_ACC : C_DIM);
        if (!p->checked) fill(63, y + 3, 18, 18, i == g_cur ? C_SEL : C_BG);
        char num[8] = "";
        if (p->checked) snprintf(num, sizeof(num), "%d", order);
        text(100, y, 3, C_ACC, num);

        text(190, y, 3, kind_col[p->kind], kind_name[p->kind]);
        textn(320, y, 3, C_TEXT, p->title, 46);
        text(1450, y, 3, C_DIM, p->title_id);
        char s2[32]; fmt_size(p->size, s2, sizeof(s2));
        text(1700, y + 4, 2, C_DIM, s2);
    }
    if (g_count > ROWS) {
        int bar_h = (ROWS * ROW_H) * ROWS / g_count;
        int bar_y = LIST_Y + (ROWS * ROW_H - bar_h) * g_top / (g_count - ROWS);
        fill(SCR_W - 30, bar_y, 6, bar_h, C_DIM);
    }

    if (g_count > 0) {
        Pkg* p = &g_pkgs[g_cur];
        textn(60, 990, 2, C_DIM, p->path, 110);
        char v[64]; snprintf(v, sizeof(v), "ver %s", p->version[0] ? p->version : "-");
        text(1600, 990, 2, C_DIM, v);
    }
    fill(0, 1020, SCR_W, 60, C_PANEL);
    text(40, 1038, 2, C_TEXT,
         "X check   SQUARE all/none   L1/R1 move up/down   TRIANGLE rescan+sort   R2 mode   OPTIONS install   CIRCLE exit");
    text(1480, 140, 2, g_seq ? C_OK : C_WARN, g_seq ? "MODE: ONE BY ONE" : "MODE: ALL TO QUEUE");
    if (g_status[0]) text(60, 140, 2, C_WARN, g_status);
}

static const char* state_txt(int s) {
    switch (s) {
        case 1: return "WAITING";
        case 2: return "INSTALLING";
        case 3: return "DONE";
        case 4: return "ERROR";
        case 5: return "ALREADY INSTALLED";
    }
    return "";
}
static uint32_t state_col(int s) {
    switch (s) { case 2: return C_ACC; case 3: return C_OK; case 4: return C_ERR; case 5: return C_WARN; }
    return C_DIM;
}

static void draw_install(int* q, int qn, int active, const char* line) {
    char sub[128];
    int done = 0;
    for (int k = 0; k < qn; k++) if (g_pkgs[q[k]].state >= 3) done++;
    snprintf(sub, sizeof(sub), "Installing %d/%d  |  %s", done, qn, g_seq ? "one by one" : "all queued");
    draw_header(sub);
    int start = active - ROWS / 2; if (start < 0) start = 0;
    for (int r = 0; r < ROWS && start + r < qn; r++) {
        Pkg* p = &g_pkgs[q[start + r]];
        int y = LIST_Y + r * ROW_H;
        if (start + r == active) fill(40, y - 6, SCR_W - 80, ROW_H, C_SEL);
        char num[8]; snprintf(num, sizeof(num), "%d", start + r + 1);
        text(60, y, 3, C_ACC, num);
        text(150, y, 3, kind_col[p->kind], kind_name[p->kind]);
        textn(280, y, 3, C_TEXT, p->title, 40);
        text(1290, y, 3, state_col(p->state), state_txt(p->state));
        if (p->state == 4 || p->state == 5) {
            char e[16]; snprintf(e, sizeof(e), "%08X", (unsigned)p->err);
            text(1700, y + 4, 2, C_DIM, e);
        }
    }
    if (line) text(60, 990, 2, C_TEXT, line);
    fill(0, 1020, SCR_W, 60, C_PANEL);
    text(40, 1038, 2, C_TEXT, "CIRCLE: stop waiting and push the rest to the download queue now   |   progress also in Notifications > Downloads");
}

/* wait until a task completes; returns 0 done, 1 error, 2 user skipped, 3 can't track */
static int wait_task(Pkg* p, int* q, int qn, int active) {
    int fails = 0;
    for (;;) {
        uint8_t raw[256];
        memset(raw, 0, sizeof(raw));
        OrbisBgftTaskProgress* pr = (OrbisBgftTaskProgress*)raw;
        int ret = sceBgftServiceDownloadGetProgress(p->task, pr);
        if (ret) ret = sceBgftServiceIntDownloadGetProgress(p->task, pr);
        char line[200];
        if (ret) {
            if (++fails > 10) return 3;
            snprintf(line, sizeof(line), "progress unavailable (0x%08X)...", (unsigned)ret);
        } else {
            fails = 0;
            if (pr->errorResult) { p->err = pr->errorResult; return 1; }
            uint32_t tot = pr->lengthTotal ? pr->lengthTotal : pr->length;
            uint32_t cur = pr->lengthTotal ? pr->transferredTotal : pr->transferred;
            int pct = tot ? (int)((uint64_t)cur * 100 / tot) : 0;
            if (pr->localCopyPercent > pct) pct = pr->localCopyPercent;
            snprintf(line, sizeof(line), "%s  -  %d%%   (prep %d%%)", p->title, pct, pr->preparingPercent);
            if ((tot && cur >= tot) || pr->localCopyPercent >= 100) return 0;
        }
        draw_install(q, qn, active, line);
        video_flip();
        for (int t = 0; t < 30; t++) { /* ~0.5s, keep reading pad */
            uint32_t pr2 = pad_poll(NULL);
            if (pr2 & ORBIS_PAD_BUTTON_CIRCLE) return 2;
            sceKernelUsleep(16000);
        }
    }
}

static void run_install(void) {
    static int q[MAX_PKGS];
    int qn = 0;
    for (int i = 0; i < g_count; i++) if (g_pkgs[i].checked) { q[qn++] = i; g_pkgs[i].state = 1; g_pkgs[i].err = 0; }
    if (!qn) { snprintf(g_status, sizeof(g_status), "Nothing selected"); return; }

    bool seq = g_seq;
    int ok = 0, bad = 0;
    for (int k = 0; k < qn; k++) {
        Pkg* p = &g_pkgs[q[k]];
        draw_install(q, qn, k, "registering task...");
        video_flip();
        int r = install_one(p);
        if (r < 0) { bad++; continue; }
        if (r > 0) continue; /* already installed */
        if (seq) {
            int w = wait_task(p, q, qn, k);
            if (w == 0) { p->state = 3; ok++; }
            else if (w == 1) { p->state = 4; bad++; }
            else if (w == 2) { seq = false; }           /* rest go straight to queue */
            else { p->state = 2; seq = false; }         /* can't track -> queue the rest */
        } else ok++;
    }
    char msg[128];
    snprintf(msg, sizeof(msg), "PKG Queue: %d started/done, %d errors", ok, bad);
    notify(msg);
    for (;;) {
        draw_install(q, qn, qn - 1, "Finished registering. Press X / CIRCLE to return.");
        video_flip();
        uint32_t pr = pad_poll(NULL);
        if (pr & (ORBIS_PAD_BUTTON_CROSS | ORBIS_PAD_BUTTON_CIRCLE)) break;
        sceKernelUsleep(16000);
    }
    for (int k = 0; k < qn; k++) g_pkgs[q[k]].checked = false;
}

/* Fallback for the host launcher: if the web browser (NPXS20001) is still open, close it. */
static void close_browser(void) {
    int h = sceKernelLoadStartModule("/system/common/lib/libSceSystemService.sprx", 0, NULL, 0, NULL, NULL);
    if (h <= 0) return;
    int (*getAppId)(const char*) = NULL;
    int (*killApp)(int, int, int, int) = NULL;
    sceKernelDlsym(h, "sceLncUtilGetAppId", (void**)&getAppId);
    sceKernelDlsym(h, "sceSystemServiceKillApp", (void**)&killApp);
    if (!getAppId || !killApp) return;
    int id = getAppId("NPXS20001");
    if (id > 0) killApp(id, -1, 0, 0);
}

static void fatal(const char* msg, int code) {
    char b[256];
    snprintf(b, sizeof(b), "PKG Queue error: %s (0x%08X)", msg, (unsigned)code);
    notify(b);
    if (g_video >= 0) {
        for (int i = 0; i < 300; i++) {
            fill(0, 0, SCR_W, SCR_H, C_BG);
            text(60, 400, 4, C_ERR, "ERROR");
            text(60, 480, 3, C_TEXT, b);
            text(60, 540, 3, C_DIM, "Is GoldHEN loaded? Exiting in a few seconds...");
            video_flip();
        }
    }
    sceSystemServiceLoadExec("exit", NULL);
    for (;;) sceKernelUsleep(1000000);
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);

    int rv = video_init();
    if (rv) { notify("PKG Queue: video init failed"); sceSystemServiceLoadExec("exit", NULL); return 0; }

    fill(0, 0, SCR_W, SCR_H, C_BG); text(60, 500, 4, C_TEXT, "Loading..."); video_flip();

    sceUserServiceInitialize(NULL);
    sceUserServiceGetInitialUser(&g_user);
    scePadInit();
    g_pad = scePadOpen(g_user, 0, 0, NULL);
    if (g_pad < 0) fatal("pad open", g_pad);

    rv = sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_BGFT);
    if (rv) fatal("load BGFT module", rv);

    struct jbc_cred cred;
    if (jbc_get_cred(&cred) || jbc_jailbreak_cred(&cred) || jbc_set_cred(&cred))
        fatal("sandbox escape (jailbreak) failed", -1);

    close_browser();

    rv = bgft_start();
    if (rv) fatal("BGFT init", rv);

    scan_all();
    qsort(g_pkgs, g_count, sizeof(Pkg), cmp_default);

    for (;;) {
        draw_list();
        video_flip();
        uint32_t b = pad_poll(NULL);
        if (!b) { sceKernelUsleep(8000); continue; }
        g_status[0] = 0;

        if (b & ORBIS_PAD_BUTTON_DOWN && g_count) g_cur = (g_cur + 1) % g_count;
        if (b & ORBIS_PAD_BUTTON_UP && g_count) g_cur = (g_cur + g_count - 1) % g_count;
        if (b & ORBIS_PAD_BUTTON_RIGHT && g_count) { g_cur += ROWS; if (g_cur >= g_count) g_cur = g_count - 1; }
        if (b & ORBIS_PAD_BUTTON_LEFT && g_count) { g_cur -= ROWS; if (g_cur < 0) g_cur = 0; }
        if (b & ORBIS_PAD_BUTTON_CROSS && g_count) g_pkgs[g_cur].checked = !g_pkgs[g_cur].checked;
        if (b & ORBIS_PAD_BUTTON_SQUARE && g_count) {
            bool any = checked_count(NULL) > 0;
            for (int i = 0; i < g_count; i++) g_pkgs[i].checked = !any;
        }
        if (b & ORBIS_PAD_BUTTON_L1 && g_cur > 0) {
            Pkg t = g_pkgs[g_cur]; g_pkgs[g_cur] = g_pkgs[g_cur - 1]; g_pkgs[g_cur - 1] = t; g_cur--;
        }
        if (b & ORBIS_PAD_BUTTON_R1 && g_cur < g_count - 1) {
            Pkg t = g_pkgs[g_cur]; g_pkgs[g_cur] = g_pkgs[g_cur + 1]; g_pkgs[g_cur + 1] = t; g_cur++;
        }
        if (b & ORBIS_PAD_BUTTON_TRIANGLE) {
            fill(0, 0, SCR_W, SCR_H, C_BG); text(60, 500, 4, C_TEXT, "Scanning..."); video_flip();
            scan_all();
            qsort(g_pkgs, g_count, sizeof(Pkg), cmp_default);
            g_cur = 0; g_top = 0;
        }
        if (b & ORBIS_PAD_BUTTON_R2) g_seq = !g_seq;
        if (b & ORBIS_PAD_BUTTON_OPTIONS) run_install();
        if (b & ORBIS_PAD_BUTTON_CIRCLE) break;
    }

    sceBgftServiceIntTerm();
    sceSystemServiceLoadExec("exit", NULL);
    return 0;
}
