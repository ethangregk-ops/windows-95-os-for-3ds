/*
 * Panes 95 - a Windows 95-style desktop shell for the Nintendo 3DS (homebrew)
 *
 * Top screen:    the desktop - icons, every window, the taskbar and Start menu, with a
 *                Circle Pad mouse pointer (A clicks). Also the boot / shutdown screens.
 * Bottom screen: a touch panel - the active program enlarged for the stylus, its title
 *                strip, a taskbar and Start menu, and a launcher when nothing is open.
 *
 * All graphics (icons, logo) and sounds are generated in code - no asset files are
 * needed. Optional theme files in sdmc:/panes95/theme/ replace them at runtime
 * (see README.md).
 */
#define _GNU_SOURCE
#include <3ds.h>
#include <citro2d.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <math.h>
#include <dirent.h>
#include <sys/stat.h>
#include <ctype.h>

#define STBI_ONLY_PNG
#define STBI_ONLY_BMP
#define STBI_ONLY_JPEG
#define STBI_ONLY_GIF
#define STB_IMAGE_IMPLEMENTATION
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "stb_image.h"
#pragma GCC diagnostic pop
#include "startup_bin.h"
#include "shutdown_bin.h"

#define TOP_W   400
#define BOT_W   320
#define SCR_H   240
#define TASK_H  24
#define DESK_H  (SCR_H - TASK_H)
#define TITLE_H 16

#define COLA(r,g,b,a) ((u32)(r) | ((u32)(g) << 8) | ((u32)(b) << 16) | ((u32)(a) << 24))
#define COL(r,g,b)    COLA(r,g,b,255)
#define K_BLACK  COL(0,0,0)
#define K_WHITE  COL(255,255,255)
#define K_FACE   COL(192,192,192)
#define K_SHADOW COL(128,128,128)
#define K_LIGHT  COL(223,223,223)
#define K_NAVY   COL(0,0,128)
#define K_TIP    COL(255,255,225)
#define K_RED    COL(255,0,0)

#define Z     0.5f
#define S_UI  0.42f
#define S_SM  0.36f

#define DATA_DIR "sdmc:/panes95"
#define THEME_DIR DATA_DIR "/theme"

static char g_osName[40] = "Panes 95";

/* Theme files are looked up on the SD card first, then in the app's own RomFS
 * (a personal build can bundle a theme inside the .3dsx). */
static bool themeFind(char *out, int sz, const char *rel)
{
    static const char *dirs[2] = {THEME_DIR, "romfs:/theme"};
    struct stat st;
    for (int i = 0; i < 2; i++) {
        snprintf(out, sz, "%s/%s", dirs[i], rel);
        if (stat(out, &st) == 0) return true;
    }
    return false;
}
static FILE *themeOpen(const char *rel)
{
    char path[192];
    return themeFind(path, sizeof(path), rel) ? fopen(path, "r") : NULL;
}

/* ------------------------------------------------------------------ globals */
static C3D_RenderTarget *g_top, *g_bot;
static C2D_TextBuf g_tbuf;
static CFNT_s *g_font;
static float g_lineFeed = 30.0f;
static u64 g_now, g_bootTime;
static u32 g_kDown, g_kHeld;
static bool g_quit = false;
static bool g_new3ds = false;

typedef struct { int x, y; bool down; } Ptr;
static Ptr g_ptr;
static float g_curX = 200, g_curY = 120;
enum { SRC_TOP, SRC_BOT };             /* where the current press came from */
static int g_src = SRC_BOT;
static bool g_menuOpen = false, g_subOpen = false, g_menuBot = true;

/* settings */
static int  g_deskIdx = 0;
static bool g_24h = false;
static const struct { const char *name; u8 r, g, b; } DESKCOLS[] = {
    {"Teal", 0, 128, 128}, {"Blue", 58, 110, 165}, {"Navy", 0, 0, 128}, {"Forest", 0, 96, 48},
    {"Plum", 128, 0, 128}, {"Maroon", 128, 0, 0}, {"Slate", 72, 84, 96}, {"Black", 0, 0, 0},
};
#define NDESK ((int)(sizeof(DESKCOLS) / sizeof(DESKCOLS[0])))
static u32 deskColor(void) { return COL(DESKCOLS[g_deskIdx].r, DESKCOLS[g_deskIdx].g, DESKCOLS[g_deskIdx].b); }

/* ------------------------------------------------------------------ audio */
#define SND_RATE 22050
#define SND_MAX  (SND_RATE * 3)
static bool g_audio = false;
static s16 *g_snd;
static ndspWaveBuf g_wave;

static void audioInit(void)
{
    if (R_FAILED(ndspInit())) return; /* needs dspfirm.cdc; just stay silent without it */
    g_snd = (s16 *)linearAlloc(SND_MAX * sizeof(s16));
    if (!g_snd) { ndspExit(); return; }
    g_audio = true;
    ndspSetOutputMode(NDSP_OUTPUT_STEREO);
    ndspChnReset(0);
    ndspChnSetInterp(0, NDSP_INTERP_LINEAR);
    ndspChnSetRate(0, SND_RATE);
    ndspChnSetFormat(0, NDSP_FORMAT_MONO_PCM16);
    float mix[12];
    memset(mix, 0, sizeof(mix));
    mix[0] = mix[1] = 1.0f;
    ndspChnSetMix(0, mix);
}

static void playNotes(const float *freq, const float *start, int n, float dur, float decay)
{
    if (!g_audio) return;
    ndspChnWaveBufClear(0);
    ndspChnSetRate(0, SND_RATE);
    ndspChnSetFormat(0, NDSP_FORMAT_MONO_PCM16);
    int N = (int)(dur * SND_RATE);
    if (N > SND_MAX) N = SND_MAX;
    int fadeN = SND_RATE / 10;
    for (int i = 0; i < N; i++) {
        float t = (float)i / SND_RATE, v = 0;
        for (int k = 0; k < n; k++) {
            float tt = t - start[k];
            if (tt < 0) continue;
            float env = expf(-decay * tt) * (tt < 0.01f ? tt / 0.01f : 1.0f);
            float ph = 2.0f * (float)M_PI * freq[k] * tt;
            v += env * (sinf(ph) + 0.3f * sinf(2 * ph) * expf(-3 * tt) + 0.12f * sinf(3 * ph) * expf(-6 * tt));
        }
        if (i > N - fadeN) v *= (float)(N - i) / fadeN;
        v *= 0.2f;
        if (v > 1) v = 1;
        if (v < -1) v = -1;
        g_snd[i] = (s16)(v * 32000);
    }
    DSP_FlushDataCache(g_snd, N * sizeof(s16));
    memset(&g_wave, 0, sizeof(g_wave));
    g_wave.data_vaddr = g_snd;
    g_wave.nsamples = N;
    ndspChnWaveBufAdd(0, &g_wave);
}

/* WAV files from the theme folder (PCM 8/16-bit, mono/stereo, any rate) */
typedef struct { s16 *data; u32 frames; int ch; int rate; } Snd;
enum { SF_STARTUP, SF_SHUTDOWN, SF_DING, SF_TADA, SF_COUNT };
static Snd g_sndFile[SF_COUNT];
static bool loadWav(Snd *out, const char *path)
{
    memset(out, 0, sizeof(*out));
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 44 || sz > 16 * 1024 * 1024) { fclose(f); return false; }
    u8 *d = malloc(sz);
    if (!d || fread(d, 1, sz, f) != (size_t)sz) { fclose(f); free(d); return false; }
    fclose(f);
    bool ok = false;
    if (!memcmp(d, "RIFF", 4) && !memcmp(d + 8, "WAVE", 4)) {
        int fmt = 0, ch = 0, rate = 0, bits = 0;
        u8 *data = NULL;
        u32 dlen = 0;
        long i = 12;
        while (i + 8 <= sz) {
            u32 n = d[i + 4] | (d[i + 5] << 8) | (d[i + 6] << 16) | ((u32)d[i + 7] << 24);
            u8 *c = d + i + 8;
            if (!memcmp(d + i, "fmt ", 4) && n >= 16) {
                fmt = c[0] | (c[1] << 8);
                ch = c[2] | (c[3] << 8);
                rate = c[4] | (c[5] << 8) | (c[6] << 16) | ((u32)c[7] << 24);
                bits = c[14] | (c[15] << 8);
            } else if (!memcmp(d + i, "data", 4)) {
                data = c;
                dlen = n;
                if (i + 8 + (long)dlen > sz) dlen = sz - i - 8;
            }
            i += 8 + n + (n & 1);
        }
        if (data && (fmt == 1 || fmt == 0xFFFE) && (ch == 1 || ch == 2) && (bits == 8 || bits == 16) && rate > 0) {
            u32 frames = dlen / (ch * bits / 8);
            u32 maxFrames = (u32)rate * 30; /* cap at 30 seconds */
            if (frames > maxFrames) frames = maxFrames;
            s16 *buf = linearAlloc(frames * ch * sizeof(s16));
            if (buf && frames) {
                for (u32 k = 0; k < frames * ch; k++)
                    buf[k] = bits == 8 ? (s16)(((int)data[k] - 128) << 8) : (s16)(data[k * 2] | (data[k * 2 + 1] << 8));
                DSP_FlushDataCache(buf, frames * ch * sizeof(s16));
                out->data = buf; out->frames = frames; out->ch = ch; out->rate = rate;
                ok = true;
            } else if (buf) linearFree(buf);
        }
    }
    free(d);
    return ok;
}
static Snd g_sndBuiltin[SF_COUNT];
static void loadBuiltinSnd(int id, const u8 *pcm, u32 bytes)
{
    s16 *buf = linearAlloc(bytes); /* the DSP can only read linear memory */
    if (!buf) return;
    memcpy(buf, pcm, bytes);
    DSP_FlushDataCache(buf, bytes);
    g_sndBuiltin[id] = (Snd){buf, bytes / 2, 1, 22050};
}
static bool playSnd(int id)
{
    Snd *s = g_sndFile[id].data ? &g_sndFile[id] : &g_sndBuiltin[id];
    if (!g_audio || !s->data) return false;
    ndspChnWaveBufClear(0);
    ndspChnSetRate(0, s->rate);
    ndspChnSetFormat(0, s->ch == 2 ? NDSP_FORMAT_STEREO_PCM16 : NDSP_FORMAT_MONO_PCM16);
    memset(&g_wave, 0, sizeof(g_wave));
    g_wave.data_vaddr = s->data;
    g_wave.nsamples = s->frames;
    ndspChnWaveBufAdd(0, &g_wave);
    return true;
}

static void sndStartup(void)
{
    if (playSnd(SF_STARTUP)) return;
    static const float f[] = {207.65f, 311.13f, 415.30f, 523.25f, 622.25f, 830.61f};
    static const float s[] = {0.00f, 0.16f, 0.32f, 0.48f, 0.64f, 0.90f};
    playNotes(f, s, 6, 2.9f, 1.6f);
}
static void sndShutdown(void)
{
    if (playSnd(SF_SHUTDOWN)) return;
    static const float f[] = {622.25f, 523.25f, 415.30f, 311.13f, 207.65f};
    static const float s[] = {0.0f, 0.2f, 0.4f, 0.6f, 0.8f};
    playNotes(f, s, 5, 2.4f, 2.0f);
}
static void sndDing(void)
{
    if (playSnd(SF_DING)) return;
    static const float f[] = {880.0f, 659.25f};
    static const float s[] = {0.0f, 0.09f};
    playNotes(f, s, 2, 0.7f, 6.0f);
}
static void sndTada(void)
{
    if (playSnd(SF_TADA)) return;
    static const float f[] = {523.25f, 659.25f, 783.99f, 1046.5f};
    static const float s[] = {0.0f, 0.08f, 0.16f, 0.24f};
    playNotes(f, s, 4, 1.2f, 3.5f);
}

/* ------------------------------------------------------------------ textures */
static inline u32 tileOff(u32 x, u32 y, u32 w)
{
    return ((((y >> 3) * (w >> 3) + (x >> 3)) << 6) +
            ((x & 1) | ((y & 1) << 1) | ((x & 2) << 1) | ((y & 2) << 2) | ((x & 4) << 2) | ((y & 4) << 3)));
}
static inline u32 texCol(u8 r, u8 g, u8 b, u8 a) { return ((u32)r << 24) | ((u32)g << 16) | ((u32)b << 8) | a; }

/* pictures loaded from the theme folder */
typedef struct { C3D_Tex tex; Tex3DS_SubTexture sub; bool ok; int w, h; } Pic;
static bool loadPic(Pic *p, const char *path)
{
    memset(p, 0, sizeof(*p));
    int w, h, n;
    u8 *d = stbi_load(path, &w, &h, &n, 4);
    if (!d) return false;
    int step = 1; /* downscale anything bigger than the GPU's 1024 limit */
    while (w / step > 1024 || h / step > 1024) step++;
    int dw = w / step, dh = h / step;
    int tw = 8, th = 8;
    while (tw < dw) tw <<= 1;
    while (th < dh) th <<= 1;
    if (!C3D_TexInit(&p->tex, tw, th, GPU_RGBA8)) { stbi_image_free(d); return false; }
    u32 *px = (u32 *)p->tex.data;
    memset(px, 0, tw * th * 4);
    for (int y = 0; y < dh; y++)
        for (int x = 0; x < dw; x++) {
            const u8 *c = d + ((y * step) * w + x * step) * 4;
            px[tileOff(x, y, tw)] = texCol(c[0], c[1], c[2], c[3]);
        }
    stbi_image_free(d);
    C3D_TexFlush(&p->tex);
    C3D_TexSetFilter(&p->tex, GPU_LINEAR, GPU_LINEAR);
    p->sub.width = dw;
    p->sub.height = dh;
    p->sub.left = 0;
    p->sub.top = 1.0f;
    p->sub.right = (float)dw / tw;
    p->sub.bottom = 1.0f - (float)dh / th;
    p->w = dw;
    p->h = dh;
    p->ok = true;
    return true;
}
/* tries name.png, name.bmp, name.jpg, name.gif in the theme folder */
static bool loadThemePic(Pic *p, const char *name)
{
    static const char *ext[] = {"png", "bmp", "jpg", "gif"};
    char rel[128], path[192];
    for (int i = 0; i < 4; i++) {
        snprintf(rel, sizeof(rel), "%s.%s", name, ext[i]);
        if (themeFind(path, sizeof(path), rel) && loadPic(p, path)) return true;
    }
    return false;
}
static void drawPic(Pic *p, float x, float y, float w, float h)
{
    C2D_Image img = {&p->tex, &p->sub};
    C2D_DrawImageAt(img, x, y, 0.5f, NULL, w / p->w, h / p->h);
}
static void drawPicFit(Pic *p, float x, float y, float bw, float bh)
{
    float s = fminf(bw / p->w, bh / p->h);
    drawPic(p, x + (bw - p->w * s) / 2, y + (bh - p->h * s) / 2, p->w * s, p->h * s);
}

/* ------------------------------------------------------------------ icons */
enum {
    IC_COMPUTER, IC_RECYCLE, IC_NOTEPAD, IC_PAINT, IC_MINES, IC_CALC, IC_CLOCK, IC_FOLDER,
    IC_FILE, IC_TEXTFILE, IC_DRIVE, IC_FLOPPY, IC_LOGO, IC_SHUTDOWN, IC_SETTINGS, IC_HELP,
    IC_PROGRAMS, IC_DOCS, IC_PENCIL, IC_BRUSH, IC_ERASER, IC_BUCKET, IC_FLAG, IC_PRINTER,
    IC_BROWSER, IC_TASKMGR, IC_COUNT
};

static const char *ICONART[IC_COUNT][16] = {
    [IC_COMPUTER] = {
        "................", ".kkkkkkkkkkkkk..", ".kgggggggggggdk.", ".kgkkkkkkkkkgdk.",
        ".kgkbbbbbbbkgdk.", ".kgkbCCbbbbkgdk.", ".kgkbCbbbbbkgdk.", ".kgkbbbbbbbkgdk.",
        ".kgkbbbbbbbkgdk.", ".kgwwwwwwwwwgdk.", ".kgggggggggggdk.", ".kkkkkkkkkkkkkk.",
        ".....kdddddk....", "..kkkkkkkkkkkk..", "..kwgggggggGgk..", "..kkkkkkkkkkkk.."},
    [IC_RECYCLE] = {
        "................", "......kkkk......", "..kkkkkddkkkkk..", "..kwwwwwwwwwwk..",
        "..kkkkkkkkkkkk..", "...kwgwgwgwgk...", "...kwgeeewgwk...", "...kwgwgweewk...",
        "...kwewgwgewk...", "...kweewgwgwk...", "...kwgwgwgwek...", "...kwgweeegwk...",
        "...kwgwgwgwgk...", "...kwgwgwgwgk...", "....kkkkkkkk....", "................"},
    [IC_NOTEPAD] = {
        "................", "..BBBBBBBBBBB...", "..BkwkwkwkwkB...", "..kwwwwwwwwwkd..",
        "..kwkkkkkkwwkd..", "..kwwwwwwwwwkd..", "..kwkkkkkkkwkd..", "..kwwwwwwwwwkd..",
        "..kwkkkkkwwwkd..", "..kwwwwwwwwwkd..", "..kwkkkkkkkwkd..", "..kwwwwwwwwwkd..",
        "..kwkkkkwwwwkd..", "..kwwwwwwwwwkd..", "..kkkkkkkkkkkd..", "...dddddddddd..."},
    [IC_PAINT] = {
        "................", "..........kk....", ".........kYk....", "....kkkk.kYk....",
        "..kkwwwwkkYkk...", ".kwwrrwwkYYk....", ".kwwrrwwwkkwk...", "kwwwwwwBBwwwwk..",
        "kwGGwwwBBwwwwk..", "kwGGwwwwwwkkwk..", "kwwwwwyywk..kk..", ".kwwwwyywwkkwk..",
        ".kwwwwwwwwwwk...", "..kkwwwwwwkk....", "....kkkkkk......", "................"},
    [IC_MINES] = {
        "................", "...........y....", "........k.y.y...", ".......k...y....",
        ".......k........", ".....kkkkk......", "....kkkkkkk.....", "...kkwwkkkkk....",
        "...kkwkkkkkk....", "...kkkkkkkkk....", "...kkkkkkkkk....", "...kkkkkkkkk....",
        "....kkkkkkk.....", ".....kkkkk......", "................", "................"},
    [IC_CALC] = {
        "...kkkkkkkkkk...", "...kggggggggkd..", "...kgkkkkkkgkd..", "...kgkGGGGkgkd..",
        "...kgkkkkkkgkd..", "...kggggggggkd..", "...kgwkwkwkgkd..", "...kggggggggkd..",
        "...kgwkwkwkgkd..", "...kggggggggkd..", "...kgwkwkwkgkd..", "...kggggggggkd..",
        "...kgwkwkrkgkd..", "...kggggggggkd..", "...kkkkkkkkkkd..", "....dddddddddd.."},
    [IC_CLOCK] = {
        "................", ".....kkkkkk.....", "...kkwwwwwwkk...", "..kwwwwkwwwwwk..",
        "..kwwwwkwwwwwk..", ".kwwwwwkwwwwwwk.", ".kwwwwwkwwwwwwk.", ".kwkwwwkwwwwkwk.",
        ".kwwwwwkkkkwwwk.", ".kwwwwwwwwwwwwk.", ".kwwwwwwwwwwwwk.", "..kwwwwwwwwwwk..",
        "..kwwwwkwwwwwk..", "...kkwwwwwwkk...", ".....kkkkkk.....", "................"},
    [IC_FOLDER] = {
        "................", "................", ".kkkkk..........", "kyyyyyk.........",
        "kywwwwykkkkkkk..", "kwyyyyyyyyyyyYk.", "kwyyyyyyyyyyyYk.", "kwyyyyyyyyyyyYk.",
        "kwyyyyyyyyyyyYk.", "kwyyyyyyyyyyyYk.", "kwyyyyyyyyyyyYk.", "kwyyyyyyyyyyyYk.",
        "kYYYYYYYYYYYYYk.", "kkkkkkkkkkkkkkk.", "................", "................"},
    [IC_FILE] = {
        "................", "..kkkkkkkk......", "..kwwwwwwkk.....", "..kwwwwwwkwk....",
        "..kwwwwwwkkkk...", "..kwwwwwwwwwk...", "..kwwwwwwwwwk...", "..kwwwwwwwwwk...",
        "..kwwwwwwwwwk...", "..kwwwwwwwwwk...", "..kwwwwwwwwwk...", "..kwwwwwwwwwk...",
        "..kwwwwwwwwwk...", "..kwwwwwwwwwk...", "..kkkkkkkkkkk...", "................"},
    [IC_TEXTFILE] = {
        "................", "..kkkkkkkk......", "..kwwwwwwkk.....", "..kwkkkkwkwk....",
        "..kwwwwwwkkkk...", "..kwkkkkkkwwk...", "..kwwwwwwwwwk...", "..kwkkkkkkkwk...",
        "..kwwwwwwwwwk...", "..kwkkkkkwwwk...", "..kwwwwwwwwwk...", "..kwkkkkkkkwk...",
        "..kwwwwwwwwwk...", "..kwwwwwwwwwk...", "..kkkkkkkkkkk...", "................"},
    [IC_DRIVE] = {
        "................", "................", "................", "................",
        "................", "..kkkkkkkkkkkk..", ".kwwwwwwwwwwwdk.", ".kwggggggggggdk.",
        ".kwggggggggGgdk.", ".kwggggggggggdk.", ".kddddddddddddk.", "..kkkkkkkkkkkk..",
        "................", "................", "................", "................"},
    [IC_FLOPPY] = {
        "................", ".kkkkkkkkkkkkk..", ".kbbgggggggbbk..", ".kbbgggggkgbbk..",
        ".kbbgggggkgbbk..", ".kbbgggggggbbk..", ".kbbbbbbbbbbbk..", ".kbbwwwwwwwwbk..",
        ".kbbwkkkkkkwbk..", ".kbbwwwwwwwwbk..", ".kbbwkkkkkkwbk..", ".kbbwwwwwwwwbk..",
        ".kbbwwwwwwwwbk..", ".kkkkkkkkkkkkk..", "................", "................"},
    [IC_LOGO] = {
        "................", ".kkkkkkkkkkkkkk.", ".kCCCCCCkBBBBBBk", ".kCwwCCCkBBBBBBk",
        ".kCwCCCCkBBBBBBk", ".kCCCCCCkBBBBBBk", ".kCCCCCCkBBBBBBk", ".kCCCCCCkBBBBBBk",
        ".kkkkkkkkkkkkkkk", ".kBBBBBBkCCCCCCk", ".kBBBBBBkCCCCCCk", ".kBBBBBBkCCCCCCk",
        ".kBBBBBBkCCCCCCk", ".kBBBBBBkCCCCCCk", ".kkkkkkkkkkkkkkk", "................"},
    [IC_SHUTDOWN] = {
        "................", ".......rr.......", "...rr..rr..rr...", "..rr...rr...rr..",
        ".rr....rr....rr.", ".rr....rr....rr.", ".rr..........rr.", ".rr..........rr.",
        "..rr........rr..", "...rrr....rrr...", ".....rrrrrr.....", "................",
        "................", "................", "................", "................"},
    [IC_SETTINGS] = {
        "................", ".kkkkkkkkkkkkkk.", ".kggggggggggggk.", ".kgkkkkkkkkkkgk.",
        ".kgkrrrrGGGGkgk.", ".kgkrrrrGGGGkgk.", ".kgkBBBByyyykgk.", ".kgkBBBByyyykgk.",
        ".kgkkkkkkkkkkgk.", ".kggggggggggggk.", ".kkkkkkkkkkkkkk.", "......kggk......",
        "....kkkkkkkk....", "....kddddddk....", "....kkkkkkkk....", "................"},
    [IC_HELP] = {
        "................", "..kkkkkkkkkkk...", ".kBBBBBBBBBBk...", ".kBBBBwwwBBBkk..",
        ".kBBBwBBBwBBkw..", ".kBBBBBBBwBBkw..", ".kBBBBBBwBBBkw..", ".kBBBBBwBBBBkw..",
        ".kBBBBBwBBBBkw..", ".kBBBBBBBBBBkw..", ".kBBBBBwBBBBkw..", ".kBBBBBBBBBBkw..",
        ".kkkkkkkkkkkkw..", "..kwwwwwwwwwwk..", "...kkkkkkkkkkk..", "................"},
    [IC_PROGRAMS] = {
        "................", "................", ".kkkkk..........", "kyyyyyk.........",
        "kywwwwykkkkkkk..", "kwyyyyyyyyyyyYk.", "kwyykkkkkkkyyYk.", "kwyykbbbbbkyyYk.",
        "kwyykwwwwwkyyYk.", "kwyykwwwwwkyyYk.", "kwyykkkkkkkyyYk.", "kwyyyyyyyyyyyYk.",
        "kYYYYYYYYYYYYYk.", "kkkkkkkkkkkkkkk.", "................", "................"},
    [IC_DOCS] = {
        "................", "................", ".kkkkk..kkkkk...", "kyyyyyk.kwwwkk..",
        "kywwwwykkwkkwkk.", "kwyyyyyykwwwwwk.", "kwyyyyyykwkkkwk.", "kwyyyyyykwwwwwk.",
        "kwyyyyyykwkkkwk.", "kwyyyyyykwwwwwk.", "kwyyyyyykkkkkkk.", "kwyyyyyyyyyyyYk.",
        "kYYYYYYYYYYYYYk.", "kkkkkkkkkkkkkkk.", "................", "................"},
    [IC_PENCIL] = {
        "................", "............kk..", "...........krrk.", "..........kyrrk.",
        ".........kyyyk..", "........kyyyk...", ".......kyyyk....", "......kyyyk.....",
        ".....kyyyk......", "....kyyyk.......", "...kwyyk........", "...kwwk.........",
        "..kkwk..........", "..kkk...........", "................", "................"},
    [IC_BRUSH] = {
        "................", "...........kk...", "..........knnk..", ".........knnk...",
        "........knnk....", ".......knnk.....", "......kgggk.....", ".....kgggk......",
        "....kBBBk.......", "...kBBBBk.......", "..kBBBBk........", "..kBBBk.........",
        ".kBBk...........", ".kk.............", "................", "................"},
    [IC_ERASER] = {
        "................", "................", "................", ".......kkkkkkk..",
        "......kpppppkk..", ".....kpppppkpk..", "....kpppppkppk..", "...kkkkkkkpppk..",
        "...kwwwwwkpppk..", "...kwwwwwkppk...", "...kwwwwwkpk....", "...kwwwwwkk.....",
        "...kkkkkkk......", "................", "................", "................"},
    [IC_BUCKET] = {
        "................", "......kk........", ".....k..k.......", ".....k..k.......",
        "....kkkkkk......", "...kwwwwwwk.....", "..kwwwwwwwwk....", ".kwwwwwwwwwwkBB.",
        "..kwwwwwwwwkBBB.", "...kwwwwwwkBBBB.", "....kwwwwk.BBBB.", ".....kwwk...BB..",
        "......kk........", "................", "................", "................"},
    [IC_FLAG] = {
        "................", "................", "......krr.......", "......krrrr.....",
        "......krrrrrr...", "......krrrr.....", "......krr.......", "......k.........",
        "......k.........", "....kkkkk.......", "..kkkkkkkkk.....", "................",
        "................", "................", "................", "................"},
    [IC_PRINTER] = {
        "................", "................", "....kkkkkkkk....", "....kwwwwwwk....",
        "....kwkkkkwk....", "....kwwwwwwk....", "..kkkkkkkkkkkk..", ".kggggggggggggk.",
        ".kwwwwwwwwwwGgk.", ".kggggggggggggk.", ".kddddddddddddk.", "..kkkkkkkkkkkk..",
        "...kwwwwwwwwk...", "...kkkkkkkkkk...", "................", "................"},
    [IC_BROWSER] = {
        "................", ".....kkkkkk.....", "...kkBBeeBBkk...", "..kBCBeeeeBBBk..",
        "..kCBeeeeBBBeek.", ".kBBBBeeBBBeeeek", ".kBBBBBeBBBeeeBk", ".kBBBBBBBBBeeBBk",
        ".kBBBBBeeBBBBBBk", ".kBBBBeeeeBBBBBk", ".kBBBBBeeeBBBBBk", "..kBBBBBeeBBBBk.",
        "..kBBBBBBeBBBBk.", "...kkBBBBBBkk...", ".....kkkkkk.....", "................"},
    [IC_TASKMGR] = {
        "................", ".kkkkkkkkkkkkkk.", ".kgggggggggggdk.", ".kgkkkkkkkkkgdk.",
        ".kgkkkkkkkGkgdk.", ".kgkkkkkkGkkgdk.", ".kgkkGkkGkkkgdk.", ".kgkGkGGkkkkgdk.",
        ".kgkGkkkkkkkgdk.", ".kgkkkkkkkkkgdk.", ".kgggggggggggdk.", ".kkkkkkkkkkkkkk.",
        "......kddk......", "....kkkkkkkk....", "................", "................"},
};

static C3D_Tex g_iconTex;
static Tex3DS_SubTexture g_iconSub[IC_COUNT];
/* theme/icons/<name>.png replaces an icon; <name>_16.png is used for small sizes */
static const char *ICON_NAMES[IC_COUNT] = {
    "computer", "recycle", "notepad", "paint", "mines", "calc", "clock", "folder",
    "file", "textfile", "drive", "floppy", "start", "shutdown", "settings", "help",
    "programs", "documents", "pencil", "brush", "eraser", "bucket", "flag", "printer",
    "browser", "taskmgr"};
static Pic g_icoBig[IC_COUNT], g_icoSmall[IC_COUNT];

static u32 artColor(char c)
{
    switch (c) {
    case 'k': return texCol(0, 0, 0, 255);
    case 'w': return texCol(255, 255, 255, 255);
    case 'g': return texCol(192, 192, 192, 255);
    case 'd': return texCol(128, 128, 128, 255);
    case 'b': return texCol(0, 0, 128, 255);
    case 'B': return texCol(0, 0, 255, 255);
    case 'c': return texCol(0, 128, 128, 255);
    case 'C': return texCol(0, 255, 255, 255);
    case 'y': return texCol(255, 255, 0, 255);
    case 'Y': return texCol(128, 128, 0, 255);
    case 'r': return texCol(255, 0, 0, 255);
    case 'R': return texCol(128, 0, 0, 255);
    case 'G': return texCol(0, 255, 0, 255);
    case 'e': return texCol(0, 128, 0, 255);
    case 'n': return texCol(128, 64, 0, 255);
    case 'p': return texCol(255, 176, 176, 255);
    default:  return 0;
    }
}

static void buildIcons(void)
{
    C3D_TexInit(&g_iconTex, 256, 256, GPU_RGBA8);
    C3D_TexSetFilter(&g_iconTex, GPU_NEAREST, GPU_NEAREST);
    u32 *px = (u32 *)g_iconTex.data;
    memset(px, 0, 256 * 256 * 4);
    for (int i = 0; i < IC_COUNT; i++) {
        int ox = (i % 16) * 16, oy = (i / 16) * 16;
        for (int y = 0; y < 16; y++) {
            const char *row = ICONART[i][y];
            if (!row) continue;
            int len = strlen(row);
            for (int x = 0; x < 16 && x < len; x++)
                px[tileOff(ox + x, oy + y, 256)] = artColor(row[x]);
        }
        g_iconSub[i].width = 16;
        g_iconSub[i].height = 16;
        g_iconSub[i].left = ox / 256.0f;
        g_iconSub[i].right = (ox + 16) / 256.0f;
        g_iconSub[i].top = 1.0f - oy / 256.0f;
        g_iconSub[i].bottom = 1.0f - (oy + 16) / 256.0f;
    }
    C3D_TexFlush(&g_iconTex);
}

static void drawIconTint(int id, float x, float y, float sc, u32 col, float amt)
{
    C2D_ImageTint tint, *tp = NULL;
    if (amt > 0) { C2D_PlainImageTint(&tint, col, amt); tp = &tint; }
    Pic *p = NULL;
    if (sc <= 1 && g_icoSmall[id].ok) p = &g_icoSmall[id];
    else if (g_icoBig[id].ok) p = &g_icoBig[id];
    else if (g_icoSmall[id].ok) p = &g_icoSmall[id];
    if (p) {
        float s = 16 * sc / (p->w > p->h ? p->w : p->h);
        C2D_Image img = {&p->tex, &p->sub};
        C2D_DrawImageAt(img, x, y, Z, tp, s, s);
        return;
    }
    C2D_Image img = {&g_iconTex, &g_iconSub[id]};
    C2D_DrawImageAt(img, x, y, Z, tp, sc, sc);
}
static void drawIcon(int id, float x, float y, float sc) { drawIconTint(id, x, y, sc, 0, 0); }

/* ------------------------------------------------------------------ draw helpers */
static void fill(float x, float y, float w, float h, u32 c)
{
    if (w <= 0 || h <= 0) return;
    C2D_DrawRectSolid(x, y, Z, w, h, c);
}
static void frame4(int x, int y, int w, int h, u32 tlo, u32 bro, u32 tli, u32 bri)
{
    fill(x, y, w, 1, tlo);
    fill(x, y, 1, h, tlo);
    fill(x + 1, y + 1, w - 2, 1, tli);
    fill(x + 1, y + 1, 1, h - 2, tli);
    fill(x, y + h - 1, w, 1, bro);
    fill(x + w - 1, y, 1, h, bro);
    fill(x + 1, y + h - 2, w - 2, 1, bri);
    fill(x + w - 2, y + 1, 1, h - 2, bri);
}
static void raised(int x, int y, int w, int h)  { fill(x, y, w, h, K_FACE); frame4(x, y, w, h, K_WHITE, K_BLACK, K_LIGHT, K_SHADOW); }
static void pressedB(int x, int y, int w, int h){ fill(x, y, w, h, K_FACE); frame4(x, y, w, h, K_BLACK, K_WHITE, K_SHADOW, K_LIGHT); }
static void winFrame(int x, int y, int w, int h){ fill(x, y, w, h, K_FACE); frame4(x, y, w, h, K_LIGHT, K_BLACK, K_WHITE, K_SHADOW); }
static void sunken(int x, int y, int w, int h, u32 face) { fill(x, y, w, h, face); frame4(x, y, w, h, K_SHADOW, K_WHITE, K_BLACK, K_LIGHT); }
static void thinSunken(int x, int y, int w, int h)
{
    fill(x, y, w, 1, K_SHADOW); fill(x, y, 1, h, K_SHADOW);
    fill(x, y + h - 1, w, 1, K_WHITE); fill(x + w - 1, y, 1, h, K_WHITE);
}
static void etchedH(int x, int y, int w) { fill(x, y, w, 1, K_SHADOW); fill(x, y + 1, w, 1, K_WHITE); }

static float charW(u32 cp, float sc)
{
    int gi = fontGlyphIndexFromCodePoint(g_font, cp);
    charWidthInfo_s *cw = fontGetCharWidthInfo(g_font, gi);
    return cw ? cw->charWidth * sc : 6 * sc;
}
static float textWn(const char *s, int n, float sc)
{
    float w = 0;
    const u8 *p = (const u8 *)s, *end = p + n;
    while (p < end && *p) {
        u32 cp;
        ssize_t k = decode_utf8(&cp, p);
        if (k <= 0) { p++; continue; }
        if (cp == '\n') break;
        w += charW(cp, sc);
        p += k;
    }
    return w;
}
static float textW(const char *s, float sc) { return textWn(s, strlen(s), sc); }
static float lineH(float sc) { return g_lineFeed * sc; }

static void text(float x, float y, float sc, u32 c, const char *s)
{
    if (!s || !*s) return;
    C2D_Text t;
    C2D_TextFontParse(&t, NULL, g_tbuf, s);
    C2D_TextOptimize(&t);
    C2D_DrawText(&t, C2D_WithColor, x, y, Z, sc, sc, c);
}
static void textB(float x, float y, float sc, u32 c, const char *s) { text(x, y, sc, c, s); text(x + 0.8f, y, sc, c, s); }
static void textC(float cx, float y, float sc, u32 c, const char *s) { text(cx - textW(s, sc) / 2, y, sc, c, s); }
static void textR(float rx, float y, float sc, u32 c, const char *s) { text(rx - textW(s, sc), y, sc, c, s); }
static void textf(float x, float y, float sc, u32 c, const char *fmt, ...)
{
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    text(x, y, sc, c, buf);
}
/* fit text into maxw, adding "..." if needed */
static void fitText(char *out, int outsz, const char *in, float sc, float maxw)
{
    snprintf(out, outsz, "%s", in);
    if (textW(out, sc) <= maxw) return;
    int n = strlen(out);
    while (n > 0) {
        n--;
        while (n > 0 && ((u8)out[n] & 0xC0) == 0x80) n--;
        out[n] = 0;
        char tmp[256];
        snprintf(tmp, sizeof(tmp), "%s...", out);
        if (textW(tmp, sc) <= maxw || n == 0) { snprintf(out, outsz, "%s", tmp); return; }
    }
}

static bool in(int px, int py, int x, int y, int w, int h) { return px >= x && py >= y && px < x + w && py < y + h; }

/* word wrap: fills start/len arrays, returns number of lines */
static int wrapText(const char *s, float sc, float maxw, int *st, int *ln, int maxLines)
{
    int n = 0, i = 0, len = strlen(s);
    while (n < maxLines) {
        int ls = i, sp = -1;
        float w = 0;
        bool wrapped = false;
        while (i < len && s[i] != '\n') {
            u32 cp;
            ssize_t k = decode_utf8(&cp, (const u8 *)s + i);
            if (k <= 0) { k = 1; cp = '?'; }
            float cw = charW(cp, sc);
            if (w + cw > maxw && i > ls) {
                st[n] = ls;
                if (sp > ls) { ln[n] = sp - ls; i = sp + 1; }
                else ln[n] = i - ls;
                wrapped = true;
                break;
            }
            if (cp == ' ') sp = i;
            w += cw;
            i += k;
        }
        if (wrapped) { n++; continue; }
        st[n] = ls;
        ln[n] = i - ls;
        n++;
        if (i >= len) break;
        i++;
    }
    return n;
}
static void drawWrapped(float x, float y, float sc, u32 c, const char *s, float maxw, float lh)
{
    int st[64], ln[64];
    int n = wrapText(s, sc, maxw, st, ln, 64);
    char tmp[256];
    for (int i = 0; i < n; i++) {
        int l = ln[i] > 255 ? 255 : ln[i];
        memcpy(tmp, s + st[i], l);
        tmp[l] = 0;
        text(x, y + i * lh, sc, c, tmp);
    }
}

static void drawLogo(float x, float y, float s)
{
    /* four panes in a frame, slightly offset like a window flapping open */
    float p = s / 2;
    fill(x - 1, y - 1, s + 3, s + 3, K_BLACK);
    C2D_DrawRectangle(x, y, Z, p - 1, p - 1, COL(0, 230, 255), COL(0, 170, 220), COL(0, 170, 220), COL(0, 120, 190));
    C2D_DrawRectangle(x + p + 1, y, Z, p - 1, p - 1, COL(70, 120, 255), COL(30, 70, 220), COL(30, 70, 220), COL(10, 40, 170));
    C2D_DrawRectangle(x, y + p + 1, Z, p - 1, p - 1, COL(70, 120, 255), COL(30, 70, 220), COL(30, 70, 220), COL(10, 40, 170));
    C2D_DrawRectangle(x + p + 1, y + p + 1, Z, p - 1, p - 1, COL(0, 230, 255), COL(0, 170, 220), COL(0, 170, 220), COL(0, 120, 190));
    fill(x + 2, y + 2, p * 0.4f, 2, COLA(255, 255, 255, 200));
    fill(x + 2, y + 2, 2, p * 0.4f, COLA(255, 255, 255, 200));
}

/* the classic arrow pointer: white with a black outline and a drop shadow, drawn pixel for
 * pixel from a small texture so it stays sharp. The hotspot is the tip (top-left). */
static const char *CURSOR_ART[19] = {
    "k...........", "kk..........", "kwk.........", "kwwk........", "kwwwk.......",
    "kwwwwk......", "kwwwwwk.....", "kwwwwwwk....", "kwwwwwwwk...", "kwwwwwwwwk..",
    "kwwwwwwwwwk.", "kwwwwwwkkkkk", "kwwwkwwk....", "kwwkkwwk....", "kwk..kwwk...",
    "kk...kwwk...", "k.....kwwk..", "......kwwk..", ".......kk...",
};
static C3D_Tex g_cursorTex;
static Tex3DS_SubTexture g_cursorSub = {16, 24, 0.0f, 1.0f, 0.5f, 1.0f - 24 / 32.0f};
static void buildCursor(void)
{
    C3D_TexInit(&g_cursorTex, 32, 32, GPU_RGBA8);
    C3D_TexSetFilter(&g_cursorTex, GPU_NEAREST, GPU_NEAREST);
    u32 *px = (u32 *)g_cursorTex.data;
    memset(px, 0, 32 * 32 * 4);
    /* shadow: the arrow's shape, offset down and to the right */
    static const struct { int d; u8 a; } SH[2] = {{2, 60}, {1, 200}};
    for (int k = 0; k < 2; k++)
        for (int y = 0; y < 19; y++)
            for (int x = 0; x < 12; x++)
                if (CURSOR_ART[y][x] != '.') px[tileOff(x + SH[k].d, y + SH[k].d, 32)] = texCol(0, 0, 0, SH[k].a);
    for (int y = 0; y < 19; y++)
        for (int x = 0; x < 12; x++) {
            char c = CURSOR_ART[y][x];
            if (c == 'k') px[tileOff(x, y, 32)] = texCol(0, 0, 0, 255);
            else if (c == 'w') px[tileOff(x, y, 32)] = texCol(255, 255, 255, 255);
        }
    C3D_TexFlush(&g_cursorTex);
}
static void drawCursor(float x, float y)
{
    C2D_Image img = {&g_cursorTex, &g_cursorSub};
    C2D_DrawImageAt(img, floorf(x), floorf(y), Z, NULL, 1, 1);
}

static void timeStr(char *out, int sz, bool secs)
{
    time_t t = time(NULL);
    struct tm *tm = gmtime(&t);
    if (g_24h) {
        if (secs) snprintf(out, sz, "%02d:%02d:%02d", tm->tm_hour, tm->tm_min, tm->tm_sec);
        else snprintf(out, sz, "%02d:%02d", tm->tm_hour, tm->tm_min);
    } else {
        int h = tm->tm_hour % 12;
        if (!h) h = 12;
        const char *ap = tm->tm_hour < 12 ? "AM" : "PM";
        if (secs) snprintf(out, sz, "%d:%02d:%02d %s", h, tm->tm_min, tm->tm_sec, ap);
        else snprintf(out, sz, "%d:%02d %s", h, tm->tm_min, ap);
    }
}
static const char *MONTHS[] = {"January", "February", "March", "April", "May", "June", "July",
                               "August", "September", "October", "November", "December"};
static const char *WDAYS[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};

/* ------------------------------------------------------------------ windows */
enum { W_MYCOMP, W_EXPLORER, W_NOTEPAD, W_CALC, W_MINES, W_PAINT, W_CLOCK, W_DISPLAY,
       W_ABOUT, W_RECYCLE, W_WELCOME, W_BROWSER, W_TASKMGR, W_SHUTDOWN, W_MSG, NUM_W };

typedef struct { const char *title; int icon; int cw, ch; bool modal; bool minimizable; } WinDef;
static const WinDef WDEF[NUM_W] = {
    [W_MYCOMP]   = {"My Computer", IC_COMPUTER, 236, 104, false, true},
    [W_EXPLORER] = {"Explorer", IC_FOLDER, 300, 168, false, true},
    [W_NOTEPAD]  = {"Untitled - Notepad", IC_NOTEPAD, 300, 168, false, true},
    [W_CALC]     = {"Calculator", IC_CALC, 130, 146, false, true},
    [W_MINES]    = {"Mines", IC_MINES, 130, 148, false, true},
    [W_PAINT]    = {"untitled - Paint", IC_PAINT, 196, 136, false, true},
    [W_CLOCK]    = {"Date/Time", IC_CLOCK, 250, 118, false, true},
    [W_DISPLAY]  = {"Display Properties", IC_SETTINGS, 214, 132, false, true},
    [W_ABOUT]    = {"About Panes 95", IC_HELP, 236, 116, false, false},
    [W_RECYCLE]  = {"Recycle Bin", IC_RECYCLE, 200, 84, false, true},
    [W_WELCOME]  = {"Welcome", IC_LOGO, 270, 132, false, false},
    [W_BROWSER]  = {"Web Explorer", IC_BROWSER, 316, 184, false, true},
    [W_TASKMGR]  = {"Task Manager", IC_TASKMGR, 290, 172, false, true},
    [W_SHUTDOWN] = {"Shut Down Panes", IC_SHUTDOWN, 250, 100, true, false},
    [W_MSG]      = {"Message", IC_HELP, 236, 84, true, false},
};

typedef struct { bool open, min; int x, y, w, h; char title[64]; } Win;
static Win W[NUM_W];
static int zord[NUM_W], zn = 0;     /* bottom .. top */
static int taskOrd[NUM_W], tn = 0;
static int g_cascade = 0;

#define CX(t) (W[t].x + 3)
#define CY(t) (W[t].y + TITLE_H + 4)
#define CW(t) (W[t].w - 6)
#define CH(t) (W[t].h - TITLE_H - 7)

static void listRemove(int *arr, int *n, int v)
{
    for (int i = 0; i < *n; i++)
        if (arr[i] == v) {
            memmove(arr + i, arr + i + 1, (*n - i - 1) * sizeof(int));
            (*n)--;
            return;
        }
}
static void bringTop(int t) { listRemove(zord, &zn, t); zord[zn++] = t; }
static int topWin(void)
{
    for (int i = zn - 1; i >= 0; i--)
        if (!W[zord[i]].min) return zord[i];
    return -1;
}
static int topModal(void)
{
    for (int i = zn - 1; i >= 0; i--)
        if (WDEF[zord[i]].modal) return zord[i];
    return -1;
}

static void appInit(int t);
static void openWin(int t)
{
    Win *w = &W[t];
    if (!w->open) {
        w->open = true;
        w->min = false;
        w->w = WDEF[t].cw + 6;
        w->h = WDEF[t].ch + TITLE_H + 7;
        if (WDEF[t].modal) {
            w->x = (TOP_W - w->w) / 2;
            w->y = (DESK_H - w->h) / 2;
        } else {
            w->x = 60 + (g_cascade * 14) % 84;
            w->y = 4 + (g_cascade * 12) % 48;
            g_cascade++;
            if (w->x + w->w > TOP_W) w->x = TOP_W - w->w;
            if (w->x < 0) w->x = 0;
            if (w->y + w->h > DESK_H) w->y = DESK_H - w->h;
            if (w->y < 0) w->y = 0;
        }
        snprintf(w->title, sizeof(w->title), "%s", WDEF[t].title);
        if (!WDEF[t].modal) taskOrd[tn++] = t;
        appInit(t);
    }
    w->min = false;
    bringTop(t);
}
static void closeWin(int t)
{
    if (!W[t].open) return;
    W[t].open = false;
    listRemove(zord, &zn, t);
    listRemove(taskOrd, &tn, t);
}
static void closeAll(void)
{
    for (int t = 0; t < NUM_W; t++) closeWin(t);
    g_cascade = 0;
}

/* message box */
static char g_msgText[256];
static int g_msgType; /* 0 info, 1 error */
static void msgBox(const char *title, const char *txt, int type)
{
    closeWin(W_MSG);
    snprintf(g_msgText, sizeof(g_msgText), "%s", txt);
    g_msgType = type;
    openWin(W_MSG);
    snprintf(W[W_MSG].title, sizeof(W[W_MSG].title), "%s", title);
    sndDing();
}

/* double-tap detection */
static int g_lastTapId = -1;
static u64 g_lastTapTime = 0;
static bool dblTap(int id)
{
    bool d = (id == g_lastTapId && g_now - g_lastTapTime < 500);
    g_lastTapId = d ? -1 : id;
    g_lastTapTime = g_now;
    return d;
}

/* capture state for pointer drags */
enum { CAP_NONE, CAP_DRAG, CAP_APP, CAP_TITLEBTN, CAP_OTHER };
static int g_cap = CAP_NONE, g_capWin = -1, g_capBtn = 0, g_dragDX, g_dragDY;
static bool hot(int t, int x, int y, int w, int h)
{
    return g_ptr.down && g_cap == CAP_APP && g_capWin == t && in(g_ptr.x, g_ptr.y, x, y, w, h);
}
static void button(int t, int x, int y, int w, int h, const char *label, float sc, u32 col)
{
    bool d = hot(t, x, y, w, h);
    if (d) pressedB(x, y, w, h); else raised(x, y, w, h);
    textC(x + w / 2.0f + d, y + (h - lineH(sc)) / 2 + d, sc, col, label);
}

/* generic vertical scrollbar; returns part hit: 0 none 1 up 2 down 3 page up 4 page down */
static void drawVScroll(int x, int y, int h, int total, int vis, int pos)
{
    fill(x, y, 13, h, COL(224, 224, 224));
    raised(x, y, 13, 13);
    raised(x, y + h - 13, 13, 13);
    C2D_DrawTriangle(x + 6.5f, y + 4, K_BLACK, x + 3, y + 8, K_BLACK, x + 10, y + 8, K_BLACK, Z);
    C2D_DrawTriangle(x + 3, y + h - 9, K_BLACK, x + 10, y + h - 9, K_BLACK, x + 6.5f, y + h - 5, K_BLACK, Z);
    int track = h - 26;
    if (total > vis && track > 8) {
        int th = track * vis / total;
        if (th < 8) th = 8;
        int ty = y + 13 + (track - th) * pos / (total - vis);
        raised(x, ty, 13, th);
    }
}
static int scrollHit(int px, int py, int x, int y, int h, int total, int vis, int pos)
{
    if (!in(px, py, x, y, 13, h)) return 0;
    if (py < y + 13) return 1;
    if (py >= y + h - 13) return 2;
    int track = h - 26;
    if (total <= vis) return 0;
    int th = track * vis / total;
    if (th < 8) th = 8;
    int ty = y + 13 + (track - th) * pos / (total - vis);
    if (py < ty) return 3;
    if (py >= ty + th) return 4;
    return 0;
}

/* ------------------------------------------------------------------ settings */
static void saveSettings(void)
{
    mkdir(DATA_DIR, 0777);
    FILE *f = fopen(DATA_DIR "/settings.cfg", "w");
    if (!f) return;
    fprintf(f, "color=%d\nclock24=%d\n", g_deskIdx, g_24h ? 1 : 0);
    fclose(f);
}
static void loadSettings(void)
{
    FILE *f = fopen(DATA_DIR "/settings.cfg", "r");
    if (!f) return;
    char line[64];
    while (fgets(line, sizeof(line), f)) {
        int v;
        if (sscanf(line, "color=%d", &v) == 1 && v >= 0 && v < NDESK) g_deskIdx = v;
        if (sscanf(line, "clock24=%d", &v) == 1) g_24h = v != 0;
    }
    fclose(f);
}

/* ================================================================== APPS */

/* ------------------------------------------------------------------ Explorer */
#define EX_MAX 256
typedef struct { char name[96]; bool dir; u32 size; } ExEnt;
static ExEnt ex_ent[EX_MAX];
static int ex_n, ex_scroll, ex_sel;
static char ex_path[256] = "sdmc:/";
static bool ex_truncated;
#define EX_ROWH 15

static int exCmp(const void *a, const void *b)
{
    const ExEnt *x = a, *y = b;
    if (x->dir != y->dir) return x->dir ? -1 : 1;
    return strcasecmp(x->name, y->name);
}
static void exLoad(void)
{
    ex_n = 0; ex_scroll = 0; ex_sel = -1; ex_truncated = false;
    DIR *d = opendir(ex_path);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (ex_n >= EX_MAX) { ex_truncated = true; break; }
        ExEnt *x = &ex_ent[ex_n++];
        snprintf(x->name, sizeof(x->name), "%s", e->d_name);
        char full[512];
        snprintf(full, sizeof(full), "%s%s", ex_path, e->d_name);
        struct stat st;
        if (e->d_type == DT_DIR) { x->dir = true; x->size = 0; }
        else if (stat(full, &st) == 0) { x->dir = S_ISDIR(st.st_mode); x->size = st.st_size; }
        else { x->dir = false; x->size = 0; }
    }
    closedir(d);
    qsort(ex_ent, ex_n, sizeof(ExEnt), exCmp);
}
static void exSetTitle(void)
{
    snprintf(W[W_EXPLORER].title, sizeof(W[W_EXPLORER].title), "Exploring - %s", ex_path);
}
static void explorerOpen(const char *path)
{
    snprintf(ex_path, sizeof(ex_path), "%s", path);
    int l = strlen(ex_path);
    if (l && ex_path[l - 1] != '/' && l < 254) strcat(ex_path, "/");
    bool wasOpen = W[W_EXPLORER].open;
    openWin(W_EXPLORER);
    if (wasOpen) exLoad();
    exSetTitle();
}
static void exUp(void)
{
    int l = strlen(ex_path);
    if (l <= 6) return; /* "sdmc:/" */
    ex_path[l - 1] = 0;
    char *s = strrchr(ex_path, '/');
    if (s) s[1] = 0;
    exLoad();
    exSetTitle();
}
static void notepadLoad(const char *path);
static void exOpenEnt(int i)
{
    ExEnt *e = &ex_ent[i];
    if (e->dir) {
        if (strlen(ex_path) + strlen(e->name) + 2 < sizeof(ex_path)) {
            strcat(ex_path, e->name);
            strcat(ex_path, "/");
            exLoad();
            exSetTitle();
        }
        return;
    }
    const char *dot = strrchr(e->name, '.');
    char full[512];
    snprintf(full, sizeof(full), "%s%s", ex_path, e->name);
    if (dot && (!strcasecmp(dot, ".txt") || !strcasecmp(dot, ".ini") || !strcasecmp(dot, ".cfg") ||
                !strcasecmp(dot, ".log") || !strcasecmp(dot, ".md") || !strcasecmp(dot, ".json") ||
                !strcasecmp(dot, ".xml"))) {
        notepadLoad(full);
        return;
    }
    char msg[200];
    snprintf(msg, sizeof(msg), "%s cannot open this file:\n%s", g_osName, e->name);
    msgBox("Open With", msg, 1);
}
static void sizeStr(char *out, int sz, u64 b)
{
    if (b < 1024) snprintf(out, sz, "%lluB", (unsigned long long)b);
    else if (b < 1024 * 1024) snprintf(out, sz, "%lluKB", (unsigned long long)((b + 1023) / 1024));
    else if (b < 1024ULL * 1024 * 1024) snprintf(out, sz, "%.1fMB", b / 1048576.0);
    else snprintf(out, sz, "%.2fGB", b / 1073741824.0);
}
static int exListH(int ch) { return ch - 22 - 18; }
static int exVis(int ch) { return (exListH(ch) - 4) / EX_ROWH; }

static void exDraw(int t, int cx, int cy, int cw, int ch)
{
    button(t, cx + 2, cy + 2, 30, 16, "Up", S_UI, K_BLACK);
    sunken(cx + 36, cy + 2, cw - 38, 16, K_WHITE);
    char tmp[128];
    fitText(tmp, sizeof(tmp), ex_path, S_UI, cw - 46);
    text(cx + 40, cy + 2 + (16 - lineH(S_UI)) / 2, S_UI, K_BLACK, tmp);

    int ly = cy + 22, lh = exListH(ch);
    sunken(cx + 2, ly, cw - 4, lh, K_WHITE);
    int vis = exVis(ch);
    int sbx = cx + cw - 2 - 2 - 13;
    drawVScroll(sbx, ly + 2, lh - 4, ex_n, vis, ex_scroll);
    if (ex_n == 0) text(cx + 8, ly + 4, S_UI, K_SHADOW, "(This folder is empty)");
    for (int r = 0; r < vis && ex_scroll + r < ex_n; r++) {
        int i = ex_scroll + r;
        int ry = ly + 2 + r * EX_ROWH;
        ExEnt *e = &ex_ent[i];
        bool sel = (i == ex_sel);
        drawIcon(e->dir ? IC_FOLDER : (strcasestr(e->name, ".txt") ? IC_TEXTFILE : IC_FILE), cx + 5, ry - 1, 1);
        char sz[24] = "";
        if (!e->dir) sizeStr(sz, sizeof(sz), e->size);
        float szw = textW(sz, S_SM);
        float nameMax = sbx - (cx + 24) - szw - 8;
        fitText(tmp, sizeof(tmp), e->name, S_UI, nameMax);
        float nw = textW(tmp, S_UI);
        if (sel) fill(cx + 23, ry, nw + 4, EX_ROWH - 1, K_NAVY);
        text(cx + 25, ry + 1, S_UI, sel ? K_WHITE : K_BLACK, tmp);
        if (sz[0]) textR(sbx - 4, ry + 2, S_SM, K_BLACK, sz);
    }
    int sy = cy + ch - 16;
    thinSunken(cx + 2, sy, cw - 4, 15);
    if (ex_sel >= 0 && !ex_ent[ex_sel].dir) {
        char sz[24];
        sizeStr(sz, sizeof(sz), ex_ent[ex_sel].size);
        textf(cx + 6, sy + 1, S_SM, K_BLACK, "1 object selected  (%s)", sz);
    } else
        textf(cx + 6, sy + 1, S_SM, K_BLACK, "%d object(s)%s", ex_n, ex_truncated ? " (list truncated)" : "");
}
static int ex_capPart = 0;
static u64 ex_repeatT = 0;
static void exScroll(int d, int ch)
{
    int vis = exVis(ch), mx = ex_n - vis;
    if (mx < 0) mx = 0;
    ex_scroll += d;
    if (ex_scroll > mx) ex_scroll = mx;
    if (ex_scroll < 0) ex_scroll = 0;
}
static void exPress(int t, int lx, int ly)
{
    int cw = CW(t), ch = CH(t);
    ex_capPart = 0;
    if (in(lx, ly, 2, 2, 30, 16)) { exUp(); return; }
    int lyy = 22, lh = exListH(ch), vis = exVis(ch);
    int sbx = cw - 2 - 2 - 13;
    int part = scrollHit(lx, ly, sbx, lyy + 2, lh - 4, ex_n, vis, ex_scroll);
    if (part) {
        ex_capPart = part;
        ex_repeatT = g_now + 350;
        exScroll(part == 1 ? -1 : part == 2 ? 1 : part == 3 ? -vis : vis, ch);
        return;
    }
    if (in(lx, ly, 2, lyy, sbx - 2, lh)) {
        int r = (ly - lyy - 2) / EX_ROWH;
        int i = ex_scroll + r;
        if (r >= 0 && r < vis && i < ex_n) {
            ex_sel = i;
            if (dblTap(W_EXPLORER * 1000 + i)) exOpenEnt(i);
        } else ex_sel = -1;
    }
}
static void exHold(int t, int lx, int ly)
{
    (void)lx; (void)ly;
    if ((ex_capPart == 1 || ex_capPart == 2) && g_now > ex_repeatT) {
        ex_repeatT = g_now + 70;
        exScroll(ex_capPart == 1 ? -1 : 1, CH(t));
    }
}

/* ------------------------------------------------------------------ Notepad */
#define NP_MAX 1500
static char np_text[NP_MAX + 1];
static char np_path[256];
static bool np_ro, np_dirty;
static int np_scroll;
static bool g_pendingKbd = false;

static void npSetTitle(void)
{
    const char *base = "Untitled";
    if (np_path[0]) {
        const char *s = strrchr(np_path, '/');
        base = s ? s + 1 : np_path;
    }
    snprintf(W[W_NOTEPAD].title, sizeof(W[W_NOTEPAD].title), "%s%s - Notepad", base, np_ro ? " [read-only]" : "");
}
static void npNew(void)
{
    np_text[0] = 0; np_path[0] = 0; np_ro = false; np_dirty = false; np_scroll = 0;
    npSetTitle();
}
static void notepadLoad(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) { msgBox("Notepad", "Cannot open this file.", 1); return; }
    openWin(W_NOTEPAD);
    size_t n = fread(np_text, 1, NP_MAX, f);
    np_text[n] = 0;
    int extra = fgetc(f);
    fclose(f);
    /* strip CR and NUL */
    char *w = np_text;
    for (size_t i = 0; i < n; i++)
        if (np_text[i] != '\r' && np_text[i] != 0) *w++ = np_text[i];
    *w = 0;
    snprintf(np_path, sizeof(np_path), "%s", path);
    np_ro = (extra != EOF);
    np_dirty = false;
    np_scroll = 0;
    npSetTitle();
    if (np_ro) msgBox("Notepad", "This file is too large for Notepad. It is shown read-only (first 1500 bytes).", 0);
}
static void npSave(void)
{
    if (np_ro) { msgBox("Notepad", "This file was opened read-only because it is too large.", 1); return; }
    if (!np_path[0]) {
        mkdir(DATA_DIR, 0777);
        for (int i = 1; i < 1000; i++) {
            snprintf(np_path, sizeof(np_path), DATA_DIR "/note%d.txt", i);
            struct stat st;
            if (stat(np_path, &st) != 0) break;
        }
    }
    FILE *f = fopen(np_path, "wb");
    if (!f) { msgBox("Notepad", "Could not save the file.", 1); return; }
    fwrite(np_text, 1, strlen(np_text), f);
    fclose(f);
    np_dirty = false;
    npSetTitle();
    char msg[300];
    snprintf(msg, sizeof(msg), "Saved to:\n%s", np_path);
    msgBox("Notepad", msg, 0);
}
static void npKeyboard(void)
{
    static char buf[NP_MAX * 3 + 1];
    SwkbdState kb;
    swkbdInit(&kb, SWKBD_TYPE_NORMAL, 2, NP_MAX);
    swkbdSetInitialText(&kb, np_text);
    swkbdSetHintText(&kb, "Type your text");
    swkbdSetFeatures(&kb, SWKBD_MULTILINE);
    swkbdSetValidation(&kb, SWKBD_ANYTHING, 0, 0);
    swkbdSetButton(&kb, SWKBD_BUTTON_LEFT, "Cancel", false);
    swkbdSetButton(&kb, SWKBD_BUTTON_RIGHT, "Done", true);
    buf[0] = 0;
    SwkbdButton b = swkbdInputText(&kb, buf, sizeof(buf));
    if (b == SWKBD_BUTTON_RIGHT) {
        snprintf(np_text, sizeof(np_text), "%s", buf);
        np_dirty = true;
    }
}
#define NP_LH 13
static void npDraw(int t, int cx, int cy, int cw, int ch)
{
    button(t, cx + 2, cy + 2, 34, 16, "New", S_UI, K_BLACK);
    button(t, cx + 38, cy + 2, 40, 16, "Edit...", S_UI, K_BLACK);
    button(t, cx + 80, cy + 2, 36, 16, "Save", S_UI, K_BLACK);
    if (np_dirty) text(cx + 122, cy + 4, S_SM, K_SHADOW, "(modified)");
    int ay = cy + 20, ah = ch - 20;
    sunken(cx, ay, cw, ah, K_WHITE);
    int st[256], ln[256];
    float maxw = cw - 4 - 13 - 6;
    int n = wrapText(np_text, S_UI, maxw, st, ln, 256);
    int vis = (ah - 6) / NP_LH;
    if (np_scroll > n - vis) np_scroll = n - vis;
    if (np_scroll < 0) np_scroll = 0;
    drawVScroll(cx + cw - 2 - 13, ay + 2, ah - 4, n, vis, np_scroll);
    char tmp[256];
    for (int r = 0; r < vis && np_scroll + r < n; r++) {
        int i = np_scroll + r, l = ln[i] > 255 ? 255 : ln[i];
        memcpy(tmp, np_text + st[i], l);
        tmp[l] = 0;
        text(cx + 4, ay + 3 + r * NP_LH, S_UI, K_BLACK, tmp);
    }
    if (!np_text[0]) text(cx + 4, ay + 3, S_UI, K_SHADOW, "Tap here to type...");
}
static void npPress(int t, int lx, int ly)
{
    int cw = CW(t), ch = CH(t);
    if (in(lx, ly, 2, 2, 34, 16)) { npNew(); return; }
    if (in(lx, ly, 38, 2, 40, 16)) {
        if (np_ro) msgBox("Notepad", "This file is read-only because it is too large.", 1);
        else g_pendingKbd = true;
        return;
    }
    if (in(lx, ly, 80, 2, 36, 16)) { npSave(); return; }
    int ay = 20, ah = ch - 20;
    int part = scrollHit(lx, ly, cw - 2 - 13, ay + 2, ah - 4, 9999, 1, 0);
    if (part == 1 || part == 3) { np_scroll -= 3; return; }
    if (part == 2 || part == 4) { np_scroll += 3; return; }
    if (in(lx, ly, 0, ay, cw - 15, ah)) {
        if (np_ro) msgBox("Notepad", "This file is read-only because it is too large.", 1);
        else g_pendingKbd = true;
    }
}

/* ------------------------------------------------------------------ Calculator */
static char calc_disp[40] = "0";
static double calc_acc = 0;
static char calc_op = 0;
static bool calc_new = true, calc_err = false;
static const char *CALC_LBL[20] = {"C", "<-", "/", "*", "7", "8", "9", "-", "4", "5", "6", "+",
                                   "1", "2", "3", "=", "0", ".", "+/-", "sqrt"};
static void calcFmt(double v)
{
    if (isnan(v) || isinf(v)) { snprintf(calc_disp, sizeof(calc_disp), "Error"); calc_err = true; return; }
    snprintf(calc_disp, sizeof(calc_disp), "%.10g", v);
}
static void calcEval(void)
{
    double v = atof(calc_disp);
    switch (calc_op) {
    case '+': calc_acc += v; break;
    case '-': calc_acc -= v; break;
    case '*': calc_acc *= v; break;
    case '/':
        if (v == 0) { snprintf(calc_disp, sizeof(calc_disp), "Cannot divide by zero"); calc_err = true; return; }
        calc_acc /= v;
        break;
    default: calc_acc = v;
    }
    calcFmt(calc_acc);
}
static void calcKey(const char *k)
{
    if (calc_err && strcmp(k, "C")) return;
    if (!strcmp(k, "C")) { strcpy(calc_disp, "0"); calc_acc = 0; calc_op = 0; calc_new = true; calc_err = false; return; }
    if (k[0] >= '0' && k[0] <= '9') {
        if (calc_new || !strcmp(calc_disp, "0")) { calc_disp[0] = 0; calc_new = false; }
        if (strlen(calc_disp) < 14) strncat(calc_disp, k, 1);
        return;
    }
    if (!strcmp(k, ".")) {
        if (calc_new) { strcpy(calc_disp, "0"); calc_new = false; }
        if (!strchr(calc_disp, '.')) strcat(calc_disp, ".");
        return;
    }
    if (!strcmp(k, "<-")) {
        if (calc_new) return;
        int l = strlen(calc_disp);
        if (l > 1) calc_disp[l - 1] = 0; else strcpy(calc_disp, "0");
        return;
    }
    if (!strcmp(k, "+/-")) { calcFmt(-atof(calc_disp)); return; }
    if (!strcmp(k, "sqrt")) {
        double v = atof(calc_disp);
        if (v < 0) { snprintf(calc_disp, sizeof(calc_disp), "Invalid input"); calc_err = true; return; }
        calcFmt(sqrt(v));
        calc_new = true;
        return;
    }
    if (!strcmp(k, "=")) { calcEval(); calc_op = 0; calc_new = true; return; }
    /* operator */
    if (!(calc_new && calc_op)) calcEval();
    calc_op = k[0];
    calc_new = true;
}
static void calcBtnRect(int i, int *x, int *y) { *x = 6 + (i % 4) * 31; *y = 32 + (i / 4) * 23; }
static void calcDraw(int t, int cx, int cy, int cw, int ch)
{
    (void)ch;
    sunken(cx + 6, cy + 6, cw - 12, 20, K_WHITE);
    float sc = textW(calc_disp, 0.5f) > cw - 20 ? S_UI : 0.5f;
    textR(cx + cw - 10, cy + 6 + (20 - lineH(sc)) / 2, sc, K_BLACK, calc_disp);
    if (calc_op) text(cx + 9, cy + 8, S_SM, K_SHADOW, (char[]){calc_op, 0});
    for (int i = 0; i < 20; i++) {
        int x, y;
        calcBtnRect(i, &x, &y);
        const char *l = CALC_LBL[i];
        u32 c = (l[0] >= '0' && l[0] <= '9') || l[0] == '.' ? K_NAVY : COL(200, 0, 0);
        button(t, cx + x, cy + y, 27, 20, l, strlen(l) > 2 ? S_SM : S_UI, c);
    }
}
static void calcPress(int t, int lx, int ly)
{
    (void)t;
    for (int i = 0; i < 20; i++) {
        int x, y;
        calcBtnRect(i, &x, &y);
        if (in(lx, ly, x, y, 27, 20)) { calcKey(CALC_LBL[i]); return; }
    }
}

/* ------------------------------------------------------------------ Mines */
#define MN 9
#define MN_MINES 10
#define MN_CELL 12
static u8 mn_mine[MN][MN], mn_st[MN][MN], mn_adj[MN][MN];
static int mn_status, mn_flags, mn_dx, mn_dy, mn_revealed, mn_time;
static u64 mn_t0;
static bool mn_flagMode;
static void minesReset(void)
{
    memset(mn_mine, 0, sizeof(mn_mine));
    memset(mn_st, 0, sizeof(mn_st));
    memset(mn_adj, 0, sizeof(mn_adj));
    mn_status = 0; mn_flags = 0; mn_revealed = 0; mn_time = 0; mn_dx = mn_dy = -1;
}
static void minesPlace(int sx, int sy)
{
    int placed = 0;
    while (placed < MN_MINES) {
        int x = rand() % MN, y = rand() % MN;
        if (mn_mine[y][x] || (abs(x - sx) <= 1 && abs(y - sy) <= 1)) continue;
        mn_mine[y][x] = 1;
        placed++;
    }
    for (int y = 0; y < MN; y++)
        for (int x = 0; x < MN; x++) {
            int c = 0;
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++) {
                    int nx = x + dx, ny = y + dy;
                    if (nx >= 0 && ny >= 0 && nx < MN && ny < MN) c += mn_mine[ny][nx];
                }
            mn_adj[y][x] = c;
        }
}
static void minesReveal(int x, int y)
{
    if (x < 0 || y < 0 || x >= MN || y >= MN || mn_st[y][x] != 0) return;
    mn_st[y][x] = 1;
    mn_revealed++;
    if (mn_adj[y][x] == 0 && !mn_mine[y][x])
        for (int dy = -1; dy <= 1; dy++)
            for (int dx = -1; dx <= 1; dx++)
                if (dx || dy) minesReveal(x + dx, y + dy);
}
static void minesClick(int x, int y, bool flag)
{
    if (mn_status >= 2) return;
    if (flag) {
        if (mn_st[y][x] == 0) { mn_st[y][x] = 2; mn_flags++; }
        else if (mn_st[y][x] == 2) { mn_st[y][x] = 0; mn_flags--; }
        return;
    }
    if (mn_st[y][x] != 0) return;
    if (mn_status == 0) { minesPlace(x, y); mn_status = 1; mn_t0 = g_now; }
    if (mn_mine[y][x]) {
        mn_status = 2; mn_dx = x; mn_dy = y;
        for (int yy = 0; yy < MN; yy++)
            for (int xx = 0; xx < MN; xx++)
                if (mn_mine[yy][xx] && mn_st[yy][xx] == 0) mn_st[yy][xx] = 1;
        sndDing();
        return;
    }
    minesReveal(x, y);
    if (mn_revealed == MN * MN - MN_MINES) {
        mn_status = 3;
        for (int yy = 0; yy < MN; yy++)
            for (int xx = 0; xx < MN; xx++)
                if (mn_mine[yy][xx]) mn_st[yy][xx] = 2;
        mn_flags = MN_MINES;
        sndTada();
    }
}
static void drawFlag(float x, float y)
{
    C2D_DrawTriangle(x + 6, y + 1, K_RED, x + 6, y + 6, K_RED, x + 1.5f, y + 3.5f, K_RED, Z);
    fill(x + 6, y + 1, 1, 7, K_BLACK);
    fill(x + 3, y + 8, 6, 1, K_BLACK);
    fill(x + 2, y + 9, 8, 1, K_BLACK);
}
static void drawSmiley(float cx, float cy, int mood)
{
    C2D_DrawCircleSolid(cx, cy, Z, 7.5f, K_BLACK);
    C2D_DrawCircleSolid(cx, cy, Z, 6.5f, COL(255, 255, 0));
    if (mood == 2) { /* dead: x eyes */
        C2D_DrawLine(cx - 4, cy - 3, K_BLACK, cx - 2, cy - 1, K_BLACK, 1, Z);
        C2D_DrawLine(cx - 2, cy - 3, K_BLACK, cx - 4, cy - 1, K_BLACK, 1, Z);
        C2D_DrawLine(cx + 2, cy - 3, K_BLACK, cx + 4, cy - 1, K_BLACK, 1, Z);
        C2D_DrawLine(cx + 4, cy - 3, K_BLACK, cx + 2, cy - 1, K_BLACK, 1, Z);
        C2D_DrawLine(cx - 3, cy + 4, K_BLACK, cx, cy + 2.5f, K_BLACK, 1, Z);
        C2D_DrawLine(cx, cy + 2.5f, K_BLACK, cx + 3, cy + 4, K_BLACK, 1, Z);
    } else if (mood == 3) { /* cool */
        fill(cx - 5, cy - 3, 4, 2, K_BLACK);
        fill(cx + 1, cy - 3, 4, 2, K_BLACK);
        fill(cx - 5, cy - 3, 10, 1, K_BLACK);
        C2D_DrawLine(cx - 3, cy + 2, K_BLACK, cx, cy + 4, K_BLACK, 1, Z);
        C2D_DrawLine(cx, cy + 4, K_BLACK, cx + 3, cy + 2, K_BLACK, 1, Z);
    } else {
        fill(cx - 3, cy - 3, 1.5f, 2, K_BLACK);
        fill(cx + 1.5f, cy - 3, 1.5f, 2, K_BLACK);
        if (mood == 1) C2D_DrawCircleSolid(cx, cy + 2.5f, Z, 1.6f, K_BLACK); /* surprised */
        else {
            C2D_DrawLine(cx - 3, cy + 2, K_BLACK, cx, cy + 4, K_BLACK, 1, Z);
            C2D_DrawLine(cx, cy + 4, K_BLACK, cx + 3, cy + 2, K_BLACK, 1, Z);
        }
    }
}
static void ledNum(int x, int y, int v)
{
    fill(x, y, 30, 18, K_BLACK);
    char b[8];
    if (v < -99) v = -99;
    if (v > 999) v = 999;
    snprintf(b, sizeof(b), "%03d", v);
    textC(x + 15, y + 9 - lineH(0.5f) / 2, 0.5f, COL(255, 0, 0), b);
}
#define MN_GX 11
#define MN_GY 34
static void minesDraw(int t, int cx, int cy, int cw, int ch)
{
    (void)ch;
    if (mn_status == 1) {
        mn_time = (int)((g_now - mn_t0) / 1000);
        if (mn_time > 999) mn_time = 999;
    }
    sunken(cx + 2, cy + 2, cw - 4, 26, K_FACE);
    ledNum(cx + 6, cy + 6, MN_MINES - mn_flags);
    ledNum(cx + cw - 36, cy + 6, mn_time);
    int sx = cx + cw / 2 - 20;
    bool sd = hot(t, sx, cy + 4, 22, 22);
    if (sd) pressedB(sx, cy + 4, 22, 22); else raised(sx, cy + 4, 22, 22);
    int mood = mn_status == 2 ? 2 : mn_status == 3 ? 3 : (g_ptr.down && g_cap == CAP_APP && g_capWin == t) ? 1 : 0;
    drawSmiley(sx + 11 + sd, cy + 15 + sd, mood);
    int fx = sx + 24;
    if (mn_flagMode) pressedB(fx, cy + 4, 22, 22); else raised(fx, cy + 4, 22, 22);
    drawFlag(fx + 5 + mn_flagMode, cy + 9 + mn_flagMode);

    int gx = cx + MN_GX, gy = cy + MN_GY;
    sunken(gx - 3, gy - 3, MN * MN_CELL + 6, MN * MN_CELL + 6, K_FACE);
    static const u32 numc[9] = {0, COL(0, 0, 255), COL(0, 128, 0), COL(255, 0, 0), COL(0, 0, 128),
                                COL(128, 0, 0), COL(0, 128, 128), COL(0, 0, 0), COL(128, 128, 128)};
    for (int y = 0; y < MN; y++)
        for (int x = 0; x < MN; x++) {
            int px = gx + x * MN_CELL, py = gy + y * MN_CELL;
            if (mn_st[y][x] == 1) {
                fill(px, py, MN_CELL, MN_CELL, (x == mn_dx && y == mn_dy) ? K_RED : K_FACE);
                fill(px, py, MN_CELL, 1, K_SHADOW);
                fill(px, py, 1, MN_CELL, K_SHADOW);
                if (mn_mine[y][x]) {
                    C2D_DrawCircleSolid(px + 6.5f, py + 6.5f, Z, 3.6f, K_BLACK);
                    fill(px + 2, py + 6, 10, 1, K_BLACK);
                    fill(px + 6, py + 2, 1, 10, K_BLACK);
                    fill(px + 5, py + 5, 1.5f, 1.5f, K_WHITE);
                } else if (mn_adj[y][x]) {
                    char b[2] = {(char)('0' + mn_adj[y][x]), 0};
                    textB(px + 6 - textW(b, 0.4f) / 2, py + 6.5f - lineH(0.4f) / 2, 0.4f, numc[mn_adj[y][x]], b);
                }
            } else {
                fill(px, py, MN_CELL, MN_CELL, K_FACE);
                frame4(px, py, MN_CELL, MN_CELL, K_WHITE, K_SHADOW, K_WHITE, K_SHADOW);
                if (mn_st[y][x] == 2) drawFlag(px + 1, py + 1);
            }
        }
}
static void minesPress(int t, int lx, int ly)
{
    int cw = CW(t);
    int sx = cw / 2 - 20;
    if (in(lx, ly, sx, 4, 22, 22)) return; /* handled on release */
    if (in(lx, ly, sx + 24, 4, 22, 22)) { mn_flagMode = !mn_flagMode; return; }
}
static void minesRelease(int t, int lx, int ly)
{
    int cw = CW(t);
    int sx = cw / 2 - 20;
    if (in(lx, ly, sx, 4, 22, 22)) { minesReset(); return; }
    int gx = lx - MN_GX, gy = ly - MN_GY;
    if (gx < 0 || gy < 0) return;
    int x = gx / MN_CELL, y = gy / MN_CELL;
    if (x >= MN || y >= MN) return;
    bool flag = mn_flagMode || (g_kHeld & (KEY_L | KEY_R));
    minesClick(x, y, flag);
}

/* ------------------------------------------------------------------ Paint */
#define PW 160
#define PH 100
static u8 pt_pix[PH][PW];
static int pt_color = 0, pt_tool = 0, pt_lx = -1, pt_ly = -1;
static bool pt_dirty = true;
static C3D_Tex g_paintTex;
static Tex3DS_SubTexture g_paintSub;
static const u8 PALRGB[16][3] = {
    {0, 0, 0}, {128, 128, 128}, {128, 0, 0}, {128, 128, 0}, {0, 128, 0}, {0, 128, 128}, {0, 0, 128}, {128, 0, 128},
    {255, 255, 255}, {192, 192, 192}, {255, 0, 0}, {255, 255, 0}, {0, 255, 0}, {0, 255, 255}, {0, 0, 255}, {255, 0, 255},
};
static const int PT_TOOLICON[6] = {IC_PENCIL, IC_BRUSH, IC_ERASER, IC_BUCKET, IC_FILE, IC_FLOPPY};
static void paintInitTex(void)
{
    C3D_TexInit(&g_paintTex, 256, 128, GPU_RGBA8);
    C3D_TexSetFilter(&g_paintTex, GPU_NEAREST, GPU_NEAREST);
    g_paintSub.width = PW;
    g_paintSub.height = PH;
    g_paintSub.left = 0;
    g_paintSub.top = 1.0f;
    g_paintSub.right = PW / 256.0f;
    g_paintSub.bottom = 1.0f - PH / 128.0f;
    memset(pt_pix, 8, sizeof(pt_pix));
    pt_dirty = true;
}
static void paintSync(void)
{
    if (!pt_dirty) return;
    pt_dirty = false;
    u32 *px = (u32 *)g_paintTex.data;
    for (int y = 0; y < PH; y++)
        for (int x = 0; x < PW; x++) {
            const u8 *c = PALRGB[pt_pix[y][x]];
            px[tileOff(x, y, 256)] = texCol(c[0], c[1], c[2], 255);
        }
    C3D_TexFlush(&g_paintTex);
}
static void ptStamp(int x, int y, int r, u8 c)
{
    for (int dy = -r; dy <= r; dy++)
        for (int dx = -r; dx <= r; dx++) {
            int nx = x + dx, ny = y + dy;
            if (nx >= 0 && ny >= 0 && nx < PW && ny < PH) pt_pix[ny][nx] = c;
        }
}
static void ptLine(int x0, int y0, int x1, int y1, int r, u8 c)
{
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1, err = dx + dy;
    for (;;) {
        ptStamp(x0, y0, r, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
    pt_dirty = true;
}
static void ptFill(int x, int y, u8 nc)
{
    static u16 stk[PW * PH];
    u8 oc = pt_pix[y][x];
    if (oc == nc) return;
    int sp = 0;
    pt_pix[y][x] = nc;
    stk[sp++] = y * PW + x;
    while (sp) {
        int p = stk[--sp], px = p % PW, py = p / PW;
        static const int D[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
        for (int k = 0; k < 4; k++) {
            int nx = px + D[k][0], ny = py + D[k][1];
            if (nx >= 0 && ny >= 0 && nx < PW && ny < PH && pt_pix[ny][nx] == oc) {
                pt_pix[ny][nx] = nc;
                stk[sp++] = ny * PW + nx;
            }
        }
    }
    pt_dirty = true;
}
static void ptSave(void)
{
    mkdir(DATA_DIR, 0777);
    char path[128];
    for (int i = 1; i < 1000; i++) {
        snprintf(path, sizeof(path), DATA_DIR "/paint%d.bmp", i);
        struct stat st;
        if (stat(path, &st) != 0) break;
    }
    FILE *f = fopen(path, "wb");
    if (!f) { msgBox("Paint", "Could not save the picture.", 1); return; }
    u32 rowSize = PW * 3, dataSize = rowSize * PH, fileSize = 54 + dataSize;
    u8 hdr[54] = {'B', 'M'};
    #define P32(o, v) do { hdr[o] = (v) & 255; hdr[o + 1] = ((v) >> 8) & 255; hdr[o + 2] = ((v) >> 16) & 255; hdr[o + 3] = ((v) >> 24) & 255; } while (0)
    P32(2, fileSize); P32(10, 54); P32(14, 40); P32(18, PW); P32(22, PH);
    hdr[26] = 1; hdr[28] = 24; P32(34, dataSize); P32(38, 2835); P32(42, 2835);
    #undef P32
    fwrite(hdr, 1, 54, f);
    u8 row[PW * 3];
    for (int y = PH - 1; y >= 0; y--) {
        for (int x = 0; x < PW; x++) {
            const u8 *c = PALRGB[pt_pix[y][x]];
            row[x * 3] = c[2]; row[x * 3 + 1] = c[1]; row[x * 3 + 2] = c[0];
        }
        fwrite(row, 1, rowSize, f);
    }
    fclose(f);
    const char *base = strrchr(path, '/') + 1;
    snprintf(W[W_PAINT].title, sizeof(W[W_PAINT].title), "%s - Paint", base);
    char msg[200];
    snprintf(msg, sizeof(msg), "Picture saved to:\n%s", path);
    msgBox("Paint", msg, 0);
}
static void paintDraw(int t, int cx, int cy, int cw, int ch)
{
    (void)cw; (void)ch;
    for (int i = 0; i < 6; i++) {
        int bx = cx + 2, by = cy + 2 + i * 19;
        bool d = (i == pt_tool) || (i >= 4 && hot(t, bx, by, 20, 18));
        if (d) pressedB(bx, by, 20, 18); else raised(bx, by, 20, 18);
        drawIcon(PT_TOOLICON[i], bx + 2 + d, by + 1 + d, 1);
    }
    sunken(cx + 26, cy + 2, PW + 4, PH + 4, K_WHITE);
    C2D_Image img = {&g_paintTex, &g_paintSub};
    C2D_DrawImageAt(img, cx + 28, cy + 4, Z, NULL, 1, 1);
    /* palette */
    sunken(cx + 2, cy + 110, 22, 23, K_FACE);
    const u8 *fc = PALRGB[pt_color];
    fill(cx + 7, cy + 115, 12, 13, COL(fc[0], fc[1], fc[2]));
    frame4(cx + 7, cy + 115, 12, 13, K_BLACK, K_BLACK, K_BLACK, K_BLACK);
    for (int i = 0; i < 16; i++) {
        int x = cx + 28 + (i % 8) * 12, y = cy + 110 + (i / 8) * 12;
        sunken(x, y, 11, 11, COL(PALRGB[i][0], PALRGB[i][1], PALRGB[i][2]));
    }
    static const char *names[6] = {"Pencil", "Brush", "Eraser", "Fill", "New", "Save"};
    text(cx + 128, cy + 113, S_SM, K_BLACK, names[pt_tool]);
    text(cx + 128, cy + 123, S_SM, K_SHADOW, "160x100");
}
static void paintPress(int t, int lx, int ly)
{
    (void)t;
    pt_lx = -1;
    for (int i = 0; i < 6; i++)
        if (in(lx, ly, 2, 2 + i * 19, 20, 18)) {
            if (i == 4) { memset(pt_pix, 8, sizeof(pt_pix)); pt_dirty = true; snprintf(W[W_PAINT].title, sizeof(W[W_PAINT].title), "untitled - Paint"); }
            else if (i == 5) ptSave();
            else pt_tool = i;
            return;
        }
    for (int i = 0; i < 16; i++)
        if (in(lx, ly, 28 + (i % 8) * 12, 110 + (i / 8) * 12, 11, 11)) { pt_color = i; return; }
    int x = lx - 28, y = ly - 4;
    if (x >= 0 && y >= 0 && x < PW && y < PH) {
        if (pt_tool == 3) { ptFill(x, y, pt_color); return; }
        int r = pt_tool == 0 ? 0 : pt_tool == 1 ? 1 : 3;
        u8 c = pt_tool == 2 ? 8 : pt_color;
        ptLine(x, y, x, y, r, c);
        pt_lx = x; pt_ly = y;
    }
}
static void paintHold(int t, int lx, int ly)
{
    (void)t;
    if (pt_lx < 0 || pt_tool == 3) return;
    int x = lx - 28, y = ly - 4;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x >= PW) x = PW - 1;
    if (y >= PH) y = PH - 1;
    int r = pt_tool == 0 ? 0 : pt_tool == 1 ? 1 : 3;
    u8 c = pt_tool == 2 ? 8 : pt_color;
    if (x != pt_lx || y != pt_ly) ptLine(pt_lx, pt_ly, x, y, r, c);
    pt_lx = x; pt_ly = y;
}

/* ------------------------------------------------------------------ Clock */
static int daysIn(int m, int y)
{
    static const int d[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m == 1 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) return 29;
    return d[m];
}
static void drawAnalog(float cx, float cy, float r, struct tm *tm)
{
    C2D_DrawCircleSolid(cx, cy, Z, r + 1, K_SHADOW);
    C2D_DrawCircleSolid(cx, cy, Z, r, K_WHITE);
    for (int i = 0; i < 12; i++) {
        float a = i * (float)M_PI / 6;
        float x0 = cx + sinf(a) * (r - 2), y0 = cy - cosf(a) * (r - 2);
        float x1 = cx + sinf(a) * (r - (i % 3 ? 5 : 8)), y1 = cy - cosf(a) * (r - (i % 3 ? 5 : 8));
        C2D_DrawLine(x0, y0, K_BLACK, x1, y1, K_BLACK, i % 3 ? 1.0f : 2.0f, Z);
    }
    float ha = ((tm->tm_hour % 12) + tm->tm_min / 60.0f) * (float)M_PI / 6;
    float ma = (tm->tm_min + tm->tm_sec / 60.0f) * (float)M_PI / 30;
    float sa = tm->tm_sec * (float)M_PI / 30;
    C2D_DrawLine(cx, cy, K_BLACK, cx + sinf(ha) * r * 0.5f, cy - cosf(ha) * r * 0.5f, K_BLACK, 3, Z);
    C2D_DrawLine(cx, cy, K_BLACK, cx + sinf(ma) * r * 0.75f, cy - cosf(ma) * r * 0.75f, K_BLACK, 2, Z);
    C2D_DrawLine(cx, cy, K_RED, cx + sinf(sa) * r * 0.85f, cy - cosf(sa) * r * 0.85f, K_RED, 1, Z);
    C2D_DrawCircleSolid(cx, cy, Z, 2, K_BLACK);
}
static void clockDraw(int t, int cx, int cy, int cw, int ch)
{
    (void)t; (void)cw; (void)ch;
    time_t now = time(NULL);
    struct tm tmv = *gmtime(&now);
    sunken(cx + 4, cy + 4, 100, 110, K_FACE);
    drawAnalog(cx + 54, cy + 50, 42, &tmv);
    char ts[32];
    timeStr(ts, sizeof(ts), true);
    textC(cx + 54, cy + 96, S_UI, K_BLACK, ts);

    int px = cx + 110;
    char hdr[48];
    snprintf(hdr, sizeof(hdr), "%s %d", MONTHS[tmv.tm_mon], tmv.tm_year + 1900);
    sunken(px, cy + 4, 136, 110, K_WHITE);
    fill(px + 2, cy + 6, 132, 14, K_NAVY);
    textC(px + 68, cy + 6 + (14 - lineH(S_UI)) / 2, S_UI, K_WHITE, hdr);
    static const char *wd = "SMTWTFS";
    for (int i = 0; i < 7; i++) {
        char b[2] = {wd[i], 0};
        textC(px + 10 + i * 19, cy + 22, S_SM, i == 0 ? COL(200, 0, 0) : K_NAVY, b);
    }
    fill(px + 4, cy + 34, 128, 1, K_SHADOW);
    struct tm first = tmv;
    first.tm_mday = 1;
    time_t ft = mktime(&first);
    int wday0 = gmtime(&ft)->tm_wday;
    int nd = daysIn(tmv.tm_mon, tmv.tm_year + 1900);
    for (int d = 1; d <= nd; d++) {
        int slot = wday0 + d - 1;
        int col = slot % 7, row = slot / 7;
        float x = px + 10 + col * 19, y = cy + 37 + row * 12;
        char b[4];
        snprintf(b, sizeof(b), "%d", d);
        if (d == tmv.tm_mday) {
            fill(x - 8, y, 16, 12, K_NAVY);
            textC(x, y + 0.5f, S_SM, K_WHITE, b);
        } else textC(x, y + 0.5f, S_SM, K_BLACK, b);
    }
}

/* ------------------------------------------------------------------ Display properties */
static void displayDraw(int t, int cx, int cy, int cw, int ch)
{
    (void)t; (void)ch;
    /* monitor */
    raised(cx + 8, cy + 6, 92, 72);
    sunken(cx + 14, cy + 12, 80, 58, deskColor());
    fill(cx + 16, cy + 60, 76, 8, K_FACE);
    fill(cx + 17, cy + 61, 12, 6, K_LIGHT);
    winFrame(cx + 40, cy + 22, 40, 28);
    fill(cx + 42, cy + 24, 36, 5, K_NAVY);
    fill(cx + 22, cy + 18, 7, 6, K_WHITE);
    fill(cx + 22, cy + 30, 7, 6, K_WHITE);
    fill(cx + 44, cy + 78, 20, 5, K_FACE);
    raised(cx + 32, cy + 82, 44, 6);
    /* 24h checkbox */
    sunken(cx + 8, cy + 98, 12, 12, K_WHITE);
    if (g_24h) {
        C2D_DrawLine(cx + 10.5f, cy + 104, K_BLACK, cx + 13, cy + 107, K_BLACK, 2, Z);
        C2D_DrawLine(cx + 13, cy + 107, K_BLACK, cx + 18, cy + 101, K_BLACK, 2, Z);
    }
    text(cx + 24, cy + 98, S_UI, K_BLACK, "24-hour clock");
    text(cx + 8, cy + 116, S_SM, K_SHADOW, "Changes apply instantly.");
    /* color list */
    int lx = cx + 108, lw = cw - 112;
    text(lx, cy + 2, S_UI, K_BLACK, "Wallpaper color:");
    sunken(lx, cy + 16, lw, NDESK * 13 + 4, K_WHITE);
    for (int i = 0; i < NDESK; i++) {
        int y = cy + 18 + i * 13;
        bool sel = i == g_deskIdx;
        if (sel) fill(lx + 2, y, lw - 4, 13, K_NAVY);
        fill(lx + 5, y + 2, 14, 9, K_BLACK);
        fill(lx + 6, y + 3, 12, 7, COL(DESKCOLS[i].r, DESKCOLS[i].g, DESKCOLS[i].b));
        text(lx + 24, y, S_UI, sel ? K_WHITE : K_BLACK, DESKCOLS[i].name);
    }
}
static void displayPress(int t, int lx, int ly)
{
    int cw = CW(t);
    if (in(lx, ly, 6, 96, 100, 16)) { g_24h = !g_24h; saveSettings(); return; }
    int llx = 108, lw = cw - 112;
    for (int i = 0; i < NDESK; i++)
        if (in(lx, ly, llx, 18 + i * 13, lw, 13)) { g_deskIdx = i; saveSettings(); return; }
}

/* ------------------------------------------------------------------ My Computer */
static u64 mc_free, mc_total;
static int mc_sel = -1;
static const struct { int icon; const char *name; } MC_ITEMS[4] = {
    {IC_FLOPPY, "Floppy (A:)"}, {IC_DRIVE, "SD Card (C:)"}, {IC_SETTINGS, "Control Panel"}, {IC_PRINTER, "Printers"}};
static void mcInit(void)
{
    FS_ArchiveResource res;
    mc_free = mc_total = 0;
    if (R_SUCCEEDED(FSUSER_GetSdmcArchiveResource(&res))) {
        mc_free = (u64)res.freeClusters * res.clusterSize;
        mc_total = (u64)res.totalClusters * res.clusterSize;
    }
    mc_sel = -1;
}
static void mcDraw(int t, int cx, int cy, int cw, int ch)
{
    (void)t;
    sunken(cx, cy, cw, ch - 18, K_WHITE);
    for (int i = 0; i < 4; i++) {
        int x = cx + 6 + (i % 2) * 114, y = cy + 6 + (i / 2) * 40;
        bool sel = i == mc_sel;
        if (sel) drawIconTint(MC_ITEMS[i].icon, x, y, 2, K_NAVY, 0.45f);
        else drawIcon(MC_ITEMS[i].icon, x, y, 2);
        float w = textW(MC_ITEMS[i].name, S_UI);
        if (sel) fill(x + 34, y + 9, w + 4, 14, K_NAVY);
        text(x + 36, y + 10, S_UI, sel ? K_WHITE : K_BLACK, MC_ITEMS[i].name);
    }
    int sy = cy + ch - 16;
    thinSunken(cx, sy, cw, 15);
    char a[24], b[24];
    if (mc_sel == 1 && mc_total) {
        sizeStr(a, sizeof(a), mc_free);
        sizeStr(b, sizeof(b), mc_total);
        textf(cx + 4, sy + 1, S_SM, K_BLACK, "Free Space: %s, Capacity: %s", a, b);
    } else if (mc_sel >= 0) textf(cx + 4, sy + 1, S_SM, K_BLACK, "1 object(s) selected");
    else textf(cx + 4, sy + 1, S_SM, K_BLACK, "4 object(s)");
}
static void mcOpen(int i)
{
    switch (i) {
    case 0: msgBox("A:\\", "A:\\ is not accessible.\n\nThe device is not ready.", 1); break;
    case 1: explorerOpen("sdmc:/"); break;
    case 2: openWin(W_DISPLAY); break;
    case 3: msgBox("Printers", "No printers are installed.\nThe 3DS is not very good at printing.", 0); break;
    }
}
static void mcPress(int t, int lx, int ly)
{
    (void)t;
    for (int i = 0; i < 4; i++) {
        int x = 6 + (i % 2) * 114, y = 6 + (i / 2) * 40;
        if (in(lx, ly, x, y, 110, 34)) {
            mc_sel = i;
            if (dblTap(W_MYCOMP * 1000 + i)) mcOpen(i);
            return;
        }
    }
    mc_sel = -1;
}

/* ------------------------------------------------------------------ About / Recycle / Welcome / Shutdown / Msg */
static void aboutDraw(int t, int cx, int cy, int cw, int ch)
{
    drawLogo(cx + 12, cy + 12, 40);
    textB(cx + 66, cy + 6, 0.55f, K_BLACK, g_osName);
    text(cx + 66, cy + 24, S_UI, K_BLACK, "Version 4.00.950 for 3DS");
    textf(cx + 66, cy + 40, S_UI, K_BLACK, "Console: %s", g_new3ds ? "New Nintendo 3DS" : "Nintendo 3DS");
    textf(cx + 66, cy + 54, S_UI, K_BLACK, "Free app memory: %lu KB", (unsigned long)(osGetMemRegionFree(MEMREGION_APPLICATION) / 1024));
    text(cx + 66, cy + 68, S_SM, K_SHADOW, "A homebrew tribute to 90s desktops.");
    etchedH(cx + 6, cy + ch - 28, cw - 12);
    button(t, cx + cw - 70, cy + ch - 22, 64, 18, "OK", S_UI, K_BLACK);
}
static void aboutPress(int t, int lx, int ly)
{
    if (in(lx, ly, CW(t) - 70, CH(t) - 22, 64, 18)) closeWin(t);
}
static void recycleDraw(int t, int cx, int cy, int cw, int ch)
{
    (void)t;
    sunken(cx, cy, cw, ch - 18, K_WHITE);
    fill(cx + 2, cy + 2, cw - 4, 14, K_FACE);
    frame4(cx + 2, cy + 2, 110, 14, K_WHITE, K_BLACK, K_FACE, K_SHADOW);
    frame4(cx + 112, cy + 2, cw - 114, 14, K_WHITE, K_BLACK, K_FACE, K_SHADOW);
    text(cx + 6, cy + 3, S_SM, K_BLACK, "Name");
    text(cx + 116, cy + 3, S_SM, K_BLACK, "Original Location");
    textC(cx + cw / 2, cy + 32, S_UI, K_SHADOW, "The Recycle Bin is empty.");
    thinSunken(cx, cy + ch - 16, cw, 15);
    text(cx + 4, cy + ch - 15, S_SM, K_BLACK, "0 object(s)");
}
static const char *TIPS[] = {
    "The top screen is your desktop. The bottom screen shows the active program, big enough for the stylus.",
    "Use the Circle Pad to move the mouse pointer on the top screen, and press A to click.",
    "Double-click a desktop icon with A, or tap a program in the bottom-screen launcher, to open it.",
    "Drag a window by its title bar to move it around the desktop.",
    "Press START to open the Start menu. Press B to close menus and message boxes.",
    "Press SELECT to open the Task Manager, like pressing Ctrl+Alt+Del.",
    "Surf the pretend World Wide Web in the Web browser. Try searching on Searchy!",
    "In Mines, hold L or R while tapping a square (or use the flag button) to place a flag.",
    "Paint saves your pictures as BMP files in the panes95 folder on your SD card.",
    "Open .txt files from Explorer to read and edit them in Notepad.",
    "Pick a new wallpaper color in Start > Settings.",
};
#define NTIPS ((int)(sizeof(TIPS) / sizeof(TIPS[0])))
static int g_tip = 0;
static void welcomeDraw(int t, int cx, int cy, int cw, int ch)
{
    (void)ch;
    text(cx + 8, cy + 4, 0.6f, K_BLACK, "Welcome to");
    textB(cx + 8 + textW("Welcome to ", 0.6f), cy + 4, 0.6f, K_BLACK, g_osName);
    sunken(cx + 6, cy + 26, cw - 86, 98, K_TIP);
    drawIcon(IC_HELP, cx + 12, cy + 32, 1);
    textB(cx + 32, cy + 34, S_UI, K_BLACK, "Did you know...");
    drawWrapped(cx + 14, cy + 54, S_UI, K_BLACK, TIPS[g_tip], cw - 106, 14);
    button(t, cx + cw - 74, cy + 26, 68, 20, "Next Tip", S_UI, K_BLACK);
    button(t, cx + cw - 74, cy + 50, 68, 20, "About...", S_UI, K_BLACK);
    button(t, cx + cw - 74, cy + 104, 68, 20, "Close", S_UI, K_BLACK);
}
static void welcomePress(int t, int lx, int ly)
{
    int cw = CW(t);
    if (in(lx, ly, cw - 74, 26, 68, 20)) g_tip = (g_tip + 1) % NTIPS;
    else if (in(lx, ly, cw - 74, 50, 68, 20)) openWin(W_ABOUT);
    else if (in(lx, ly, cw - 74, 104, 68, 20)) closeWin(t);
}

static int sd_choice = 0;
enum { ST_POST, ST_SPLASH, ST_DESK, ST_SHUTWAIT, ST_SAFE };
static int g_state = ST_POST;
static u64 g_stateT = 0;
static int g_afterShut = 0; /* 0 safe screen, 1 restart, 2 exit to HOME */
static void setState(int s) { g_state = s; g_stateT = g_now; }

static void shutdownDraw(int t, int cx, int cy, int cw, int ch)
{
    drawIcon(IC_SHUTDOWN, cx + 8, cy + 8, 2);
    text(cx + 50, cy + 4, S_UI, K_BLACK, "Are you sure you want to:");
    static const char *opts[3] = {"Shut down the computer?", "Restart the computer?", "Return to the HOME Menu?"};
    for (int i = 0; i < 3; i++) {
        int y = cy + 22 + i * 16;
        C2D_DrawCircleSolid(cx + 57, y + 6, Z, 5.5f, K_SHADOW);
        C2D_DrawCircleSolid(cx + 57.5f, y + 6.5f, Z, 4.8f, K_WHITE);
        if (i == sd_choice) C2D_DrawCircleSolid(cx + 57.5f, y + 6.5f, Z, 2, K_BLACK);
        text(cx + 66, y, S_UI, K_BLACK, opts[i]);
    }
    button(t, cx + cw / 2 - 70, cy + ch - 24, 64, 20, "Yes", S_UI, K_BLACK);
    button(t, cx + cw / 2 + 6, cy + ch - 24, 64, 20, "No", S_UI, K_BLACK);
}
static void shutdownPress(int t, int lx, int ly)
{
    int cw = CW(t), ch = CH(t);
    for (int i = 0; i < 3; i++)
        if (in(lx, ly, 48, 20 + i * 16, 180, 16)) { sd_choice = i; return; }
    if (in(lx, ly, cw / 2 - 70, ch - 24, 64, 20)) {
        closeWin(t);
        g_afterShut = sd_choice;
        if (sd_choice == 2) { g_quit = true; return; }
        setState(ST_SHUTWAIT);
        sndShutdown();
        return;
    }
    if (in(lx, ly, cw / 2 + 6, ch - 24, 64, 20)) closeWin(t);
}
static void msgDraw(int t, int cx, int cy, int cw, int ch)
{
    if (g_msgType == 1) {
        C2D_DrawCircleSolid(cx + 22, cy + 20, Z, 13, K_BLACK);
        C2D_DrawCircleSolid(cx + 21, cy + 19, Z, 12, K_RED);
        C2D_DrawLine(cx + 16, cy + 14, K_WHITE, cx + 26, cy + 24, K_WHITE, 2.5f, Z);
        C2D_DrawLine(cx + 26, cy + 14, K_WHITE, cx + 16, cy + 24, K_WHITE, 2.5f, Z);
    } else {
        C2D_DrawCircleSolid(cx + 22, cy + 20, Z, 13, K_BLACK);
        C2D_DrawCircleSolid(cx + 21, cy + 19, Z, 12, K_WHITE);
        textB(cx + 21 - textW("i", 0.6f) / 2, cy + 19 - lineH(0.6f) / 2, 0.6f, COL(0, 0, 255), "i");
    }
    drawWrapped(cx + 44, cy + 6, S_UI, K_BLACK, g_msgText, cw - 50, 13);
    button(t, cx + cw / 2 - 32, cy + ch - 22, 64, 18, "OK", S_UI, K_BLACK);
}
static void msgPress(int t, int lx, int ly)
{
    if (in(lx, ly, CW(t) / 2 - 32, CH(t) - 22, 64, 18)) closeWin(t);
}

/* ------------------------------------------------------------------ Web browser
 * A pretend web browser with a small, made-up 90s World Wide Web. Every page is a list of
 * markup lines:
 *   T:title  BG:/FG:/LK:r,g,b  H1:  H2:  P:  C: (centered)  BL: (blinking)  LI: (bullet)
 *   L:url|text (link)  LL:url|text (bulleted link)  BTN:url|text  HR  GAP  MQ: (marquee)
 *   IMG:name  SEARCH  ROW:a|b|c (table row)  CHATROOM  GUESTBOOK
 * Tokens such as {DATE}, {TIME}, {NAME}, {BROWSER} are filled in when a page is laid out.
 * Link targets "app:<name>" open programs, "act:<name>" run browser actions. */
static char g_browserName[40] = "Web Explorer";
static void drawWaveLogo(float X, float Y, float W, float H, float ph);

static const char *PG_HOME[] = {
    "T:{NAME} Network - Home",
    "IMG:logo",
    "H1:Welcome to the {NAME} Network!",
    "C:Today is {DATE}. It is {TIME} on your 3DS.",
    "MQ:*** Welcome to the World Wide Web! *** You are surfing the Web on a 3DS! *** Don't forget to add this page to your Favorites! ***",
    "SEARCH",
    "HR",
    "H2:Cool places to visit",
    "LL:www.searchy.web|Searchy! - search the whole Web",
    "LL:www.dailybyte.news|The Daily Byte - today's tech news",
    "LL:www.weathernow.web|WeatherNow - your local forecast",
    "LL:www.chatcafe.web|The Chat Cafe - chat live with real* people",
    "LL:www.coolgames.web|The Cool Games Zone",
    "LL:www.bytejokes.web|Byte-Sized Jokes",
    "LL:www.homepagehut.web/~pixelpal|PixelPal's Totally Rad Home Page",
    "LL:www.3dsfans.web|The 3DS Fan Club",
    "HR",
    "IMG:rainbow",
    "C:You are visitor number",
    "IMG:counter",
    "C:This site is best viewed with {BROWSER} on a 3DS.",
    "C:* People not guaranteed to be real.",
    NULL};

static const char *PG_SEARCHY[] = {
    "T:Searchy! The Web Search Engine",
    "IMG:searchy",
    "C:Search over 12 web pages in under 3 seconds!",
    "SEARCH",
    "HR",
    "H2:Browse by category",
    "LL:www.dailybyte.news|News & Technology",
    "LL:www.weathernow.web|Weather",
    "LL:www.coolgames.web|Games",
    "LL:www.bytejokes.web|Humor",
    "LL:www.chatcafe.web|Chat & Community",
    "LL:www.homepagehut.web/~pixelpal|Personal Home Pages",
    "LL:www.3dsfans.web|Fan Clubs",
    "HR",
    "C:Searchy! - Finding stuff since 1995",
    NULL};

static const char *PG_NEWS[] = {
    "T:The Daily Byte",
    "BG:255,255,240",
    "H1:The Daily Byte",
    "C:All the news that fits in 640K - {DATE}",
    "HR",
    "H2:Two-Screen Computer Fits in Your Pocket",
    "P:Engineers have built a computer with not one but TWO screens, and the bottom one responds to a tiny plastic stick. \"We call it a stylus,\" said one engineer, who then lost it under the couch.",
    "L:www.dailybyte.news/twoscreens|Read the full story...",
    "H2:Man Downloads 1MB File in Under 10 Minutes",
    "P:Using a brand-new 28.8k modem, a local man downloaded a file the size of a whole floppy disk before his coffee got cold. Neighbors gathered to watch the progress bar.",
    "L:www.dailybyte.news/modem|Read the full story...",
    "H2:Survey: Most Homes Still Can't Set the VCR Clock",
    "P:A new survey finds that 9 out of 10 homes have a VCR blinking 12:00. Experts recommend a small piece of electrical tape.",
    "H2:Officials Warn of Information Superhighway Traffic",
    "P:With millions of people expected online by the year 2000, officials suggest surfing during off-peak hours and keeping both hands on the mouse.",
    "HR",
    "LL:www.panes95.com|Back to the home page",
    NULL};

static const char *PG_NEWS_TWO[] = {
    "T:Two-Screen Computer Fits in Your Pocket - The Daily Byte",
    "BG:255,255,240",
    "H1:Two-Screen Computer Fits in Your Pocket",
    "C:By our Gadgets Reporter - {DATE}",
    "HR",
    "P:It folds like a clamshell. It has a screen on the top AND a screen on the bottom. You can poke the bottom one with a little stick. Is this the future of computing?",
    "P:\"The top screen is for looking, and the bottom screen is for touching,\" explained the lead engineer. \"We thought about putting a third screen on the back, but people kept sitting on it.\"",
    "P:Early testers reported that the device fits easily in a pocket, unlike the 40-pound desktop computer most of them own. Several asked if it could play games. The engineers just smiled.",
    "P:Critics remain unconvinced. \"Two screens? I can barely look at one,\" said one critic, squinting at his monitor.",
    "HR",
    "LL:www.dailybyte.news|Back to The Daily Byte",
    NULL};

static const char *PG_NEWS_MODEM[] = {
    "T:Man Downloads 1MB File - The Daily Byte",
    "BG:255,255,240",
    "H1:Man Downloads 1MB File in Under 10 Minutes",
    "C:By our Internet Reporter - {DATE}",
    "HR",
    "P:It started like any other Tuesday. A local man sat down at his computer, dialed in to the Internet, and clicked on a file called PICTURE_OF_MY_DOG.BMP.",
    "P:Then he heard the noise. \"Beeeee-dee-doo, krrrrsshhhhh,\" his modem sang. Nine minutes and forty seconds later, the dog appeared on his screen, one line at a time.",
    "P:\"I've never seen anything like it,\" said a neighbor. \"First the ears, then the eyes, then the nose. It was like a magic show.\"",
    "P:Asked what he would download next, the man said he was saving up for a 2MB file. \"Maybe next weekend. I'll pack a lunch.\"",
    "HR",
    "LL:www.dailybyte.news|Back to The Daily Byte",
    NULL};

static const char *PG_WEATHER[] = {
    "T:WeatherNow - Your Local Forecast",
    "BG:225,240,255",
    "H1:WeatherNow",
    "C:Forecast for your 3DS - {DATE}",
    "IMG:sun",
    "C:Today: Sunny, high of 72F. Perfect weather for staying inside on the computer.",
    "HR",
    "H2:5-Day Forecast",
    "ROW:Day|Sky|High|Low",
    "ROW:{D1}|Sunny|74F|58F",
    "ROW:{D2}|Partly cloudy|70F|55F",
    "ROW:{D3}|Rain|63F|52F",
    "ROW:{D4}|Cloudy|66F|54F",
    "ROW:{D5}|Sunny|75F|59F",
    "H2:Your 3DS Conditions",
    "ROW:Battery|{BATTERY}",
    "ROW:Wi-Fi signal|{WIFI}",
    "ROW:Time on|{UPTIME}",
    "P:Chance of the stylus going missing today: 40%.",
    "HR",
    "LL:www.panes95.com|Back to the home page",
    NULL};

static const char *PG_CHAT[] = {
    "T:The Chat Cafe - #lobby",
    "BG:255,250,230",
    "H1:The Chat Cafe",
    "C:Room: #lobby - 5 people chatting",
    "HR",
    "CHATROOM",
    "HR",
    "LL:www.panes95.com|Leave the chat room",
    NULL};

static const char *PG_GAMES[] = {
    "T:The Cool Games Zone",
    "BG:0,0,64",
    "FG:255,255,255",
    "LK:255,255,0",
    "IMG:fire",
    "H1:The Cool Games Zone",
    "MQ:Play the hottest games of 1995 right now - no floppy disks needed!",
    "H2:Games you can play right now",
    "BTN:app:mines|Play Mines",
    "P:Find all 10 mines without blowing up. Tip: start in a corner!",
    "BTN:app:paint|Open Paint",
    "P:Not technically a game, but drawing is fun.",
    "BTN:app:calc|The Calculator Challenge",
    "P:Can you make the calculator show 1234567890 in under 10 seconds?",
    "H2:High scores",
    "ROW:Rank|Player|Mines time",
    "ROW:1|SpeedyRay|9 sec",
    "ROW:2|PixelPal|42 sec",
    "ROW:3|Floppy|meow",
    "HR",
    "LL:www.panes95.com|Back to the home page",
    NULL};

static const char *JOKES[] = {
    "Why did the computer go to the doctor? It had a virus!",
    "Why was the computer cold? It left its windows open!",
    "Why are spiders so good at computers? They love the Web!",
    "What is a computer's favorite snack? Microchips!",
    "Why don't keyboards ever get tired? They have two shifts!",
    "Why did the mouse go to the party? It heard there would be lots of clicks!",
    "What do you call a computer that sings? A Dell... no wait, a Com-poser!",
    "Why was the modem so loud? It had a lot on its mind and needed to dial it down!",
};
#define NJOKES ((int)(sizeof(JOKES) / sizeof(JOKES[0])))
static const char *PG_JOKES[] = {
    "T:Byte-Sized Jokes",
    "BG:255,240,255",
    "H1:Byte-Sized Jokes",
    "C:Joke of the minute:",
    "C:{JOKE}",
    "HR",
    "H2:The joke archive",
    "LI:Why did the computer go to the doctor? It had a virus!",
    "LI:Why was the computer cold? It left its windows open!",
    "LI:Why are spiders so good at computers? They love the Web!",
    "LI:What is a computer's favorite snack? Microchips!",
    "LI:Why don't keyboards ever get tired? They have two shifts!",
    "LI:Why did the mouse go to the party? It heard there would be lots of clicks!",
    "P:Come back in a minute for a new joke of the minute!",
    "HR",
    "LL:www.panes95.com|Back to the home page",
    NULL};

static const char *PG_PIXELPAL[] = {
    "T:PixelPal's Totally Rad Home Page",
    "BG:0,0,0",
    "FG:0,255,0",
    "LK:255,255,0",
    "IMG:fire",
    "H1:~*~ PixelPal's Home Page ~*~",
    "BL:NEW!! Updated {DATE}!!",
    "IMG:construction",
    "C:This page is under construction! Come back soon!",
    "MQ:Welcome to my home page!!! Sign my guestbook!!! You rule!!!",
    "H2:About me",
    "P:Hi! I'm PixelPal. I like computers, pizza, and my cat Floppy. I made this whole page in Notepad!",
    "H2:My favorite things",
    "LI:Playing Mines (my best time is 42 seconds)",
    "LI:Drawing in Paint",
    "LI:Collecting free floppy disks",
    "LI:My cat Floppy, who is also online",
    "H2:Cool links",
    "LL:www.coolgames.web|The Cool Games Zone",
    "LL:www.bytejokes.web|Byte-Sized Jokes",
    "LL:www.homepagehut.web/~pixelpal/guestbook|Sign my guestbook!",
    "HR",
    "C:You are visitor #",
    "IMG:counter",
    "IMG:email",
    "C:Email me at pixelpal@homepagehut.web",
    NULL};

static const char *PG_GUESTBOOK[] = {
    "T:PixelPal's Guestbook",
    "BG:0,0,64",
    "FG:255,255,255",
    "LK:255,255,0",
    "H1:PixelPal's Guestbook",
    "P:Thanks for visiting my page! Here's what people have said:",
    "HR",
    "GUESTBOOK",
    "HR",
    "LL:www.homepagehut.web/~pixelpal|Back to my home page",
    NULL};

static const char *PG_FANS[] = {
    "T:The 3DS Fan Club",
    "BG:180,0,20",
    "FG:255,255,255",
    "LK:255,230,120",
    "H1:The 3DS Fan Club",
    "C:Your system: {MODEL}",
    "IMG:globe",
    "P:Did you know your 3DS has two screens? On this computer the top one is the desktop, and the bottom one is where you touch.",
    "H2:Stats for nerds",
    "ROW:What|Right now",
    "ROW:Battery|{BATTERY}",
    "ROW:Wi-Fi|{WIFI}",
    "ROW:Uptime|{UPTIME}",
    "ROW:Free memory|{MEM}",
    "H2:Fan club rules",
    "LI:Always charge your 3DS before bed.",
    "LI:Never lose the stylus (we all have).",
    "LI:Have fun!",
    "HR",
    "LL:www.panes95.com|Back to the home page",
    NULL};

static const char *PG_FAV[] = {
    "T:Favorites",
    "H1:Favorites",
    "P:Your favorite places on the Web:",
    "LL:www.panes95.com|{NAME} Network - Home",
    "LL:www.searchy.web|Searchy!",
    "LL:www.dailybyte.news|The Daily Byte",
    "LL:www.weathernow.web|WeatherNow",
    "LL:www.chatcafe.web|The Chat Cafe",
    "LL:www.coolgames.web|The Cool Games Zone",
    "LL:www.bytejokes.web|Byte-Sized Jokes",
    "LL:www.homepagehut.web/~pixelpal|PixelPal's Home Page",
    "LL:www.3dsfans.web|The 3DS Fan Club",
    NULL};

static const char *PG_BLANK[] = {"T:about:blank", NULL};

typedef struct { const char *url; const char *const *lines; } Site;
static const Site SITES[] = {
    {"www.panes95.com", PG_HOME},
    {"www.searchy.web", PG_SEARCHY},
    {"www.dailybyte.news", PG_NEWS},
    {"www.dailybyte.news/twoscreens", PG_NEWS_TWO},
    {"www.dailybyte.news/modem", PG_NEWS_MODEM},
    {"www.weathernow.web", PG_WEATHER},
    {"www.chatcafe.web", PG_CHAT},
    {"www.coolgames.web", PG_GAMES},
    {"www.bytejokes.web", PG_JOKES},
    {"www.homepagehut.web/~pixelpal", PG_PIXELPAL},
    {"www.homepagehut.web/~pixelpal/guestbook", PG_GUESTBOOK},
    {"www.3dsfans.web", PG_FANS},
};
#define NSITES ((int)(sizeof(SITES) / sizeof(SITES[0])))
#define BR_HOME "www.panes95.com"

/* chat room script: who, message, seconds after the page loads ("*" = room message) */
static const struct { const char *who, *msg; int delay; } CHAT_SCRIPT[] = {
    {"*", "Welcome to #lobby! Be nice and have fun.", 0},
    {"SpeedyRay", "hey everyone", 1},
    {"PixelPal", "hi Ray!! did u see my new home page?", 3},
    {"SpeedyRay", "the one with the fire? its awesome", 5},
    {"Floppy", "meow", 7},
    {"PixelPal", "lol my cat is on the keyboard again", 9},
    {"WebSurfer2000", "anyone wanna trade floppy disks?", 12},
    {"SpeedyRay", "i only have the free ones that come in the mail", 14},
    {"*", "WebSurfer2000 has left the chat (connection reset by mom)", 17},
    {"PixelPal", "anyone else here surfing on a 3DS?", 20},
    {"SpeedyRay", "whats a 3DS", 23},
    {"Floppy", "meow meow", 26},
};
#define NCHAT ((int)(sizeof(CHAT_SCRIPT) / sizeof(CHAT_SCRIPT[0])))
static const struct { const char *who, *msg; } CHAT_REPLIES[] = {
    {"PixelPal", "lol yeah"}, {"SpeedyRay", "cool!!"}, {"Floppy", "meow"}, {"SpeedyRay", "no way"},
    {"PixelPal", "same here :)"}, {"Floppy", "*purrs*"}, {"SpeedyRay", "haha"}, {"PixelPal", "totally"},
    {"SpeedyRay", "brb, someone needs the phone line"}, {"PixelPal", "welcome to the chat!"},
};
#define NREPLIES ((int)(sizeof(CHAT_REPLIES) / sizeof(CHAT_REPLIES[0])))
static struct { char who[24]; char msg[128]; u64 t; } br_chat[32];
static int br_chatN = 0;

/* guestbook */
static const struct { const char *who, *date, *msg; } GB_STATIC[] = {
    {"CoolDude99", "03/14/1996", "awesome page!!! love the fire"},
    {"Floppy (the cat)", "04/01/1996", "meow. 10/10 would nap on this keyboard again"},
    {"WebSurfer2000", "05/22/1996", "found ur page on Searchy. best under construction sign on the whole web"},
};
static struct { char date[16]; char msg[128]; } br_gb[16];
static int br_gbN = 0;
static bool br_gbLoaded = false;
static void gbLoad(void)
{
    if (br_gbLoaded) return;
    br_gbLoaded = true;
    FILE *f = fopen(DATA_DIR "/guestbook.txt", "r");
    if (!f) return;
    char line[180];
    while (br_gbN < 16 && fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        char *bar = strchr(line, '|');
        if (!bar) continue;
        *bar = 0;
        snprintf(br_gb[br_gbN].date, sizeof(br_gb[0].date), "%s", line);
        snprintf(br_gb[br_gbN].msg, sizeof(br_gb[0].msg), "%s", bar + 1);
        br_gbN++;
    }
    fclose(f);
}
static void gbAdd(const char *msg)
{
    gbLoad();
    if (br_gbN == 16) { memmove(br_gb, br_gb + 1, sizeof(br_gb[0]) * 15); br_gbN = 15; }
    time_t now = time(NULL);
    struct tm *tm = gmtime(&now);
    snprintf(br_gb[br_gbN].date, sizeof(br_gb[0].date), "%02d/%02d/%04d", tm->tm_mon + 1, tm->tm_mday, tm->tm_year + 1900);
    snprintf(br_gb[br_gbN].msg, sizeof(br_gb[0].msg), "%s", msg);
    for (char *c = br_gb[br_gbN].msg; *c; c++) if (*c == '\n' || *c == '|') *c = ' ';
    br_gbN++;
    mkdir(DATA_DIR, 0777);
    FILE *f = fopen(DATA_DIR "/guestbook.txt", "w");
    if (!f) return;
    for (int i = 0; i < br_gbN; i++) fprintf(f, "%s|%s\n", br_gb[i].date, br_gb[i].msg);
    fclose(f);
}

/* ---- browser state ---- */
static const char *const *br_lines = PG_BLANK;
static char br_url[256] = "about:blank";
static char br_hist[24][256];
static int br_hn = 0, br_hp = -1;
static bool br_loading = false, br_dirty = true, br_hasChat = false;
static u64 br_loadStart, br_loadDur, br_loadEnd;
static int br_scroll = 0;
static int br_cap = 0, br_dragY0, br_scroll0, br_part; /* page drag / scrollbar capture */
static bool br_moved;
static u64 br_rep;

/* dynamic pages (search results, errors) */
static char br_dynBuf[64][240];
static const char *br_dynLines[65];
static int br_dynN;
static void dynAdd(const char *fmt, ...)
{
    if (br_dynN >= 64) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(br_dynBuf[br_dynN], sizeof(br_dynBuf[0]), fmt, ap);
    va_end(ap);
    br_dynLines[br_dynN] = br_dynBuf[br_dynN];
    br_dynN++;
    br_dynLines[br_dynN] = NULL;
}

/* ---- layout ---- */
enum { LI_TEXT, LI_BULLET, LI_HR, LI_MARQ, LI_IMG, LI_SEARCH, LI_BTN, LI_ROW };
typedef struct {
    u8 type, bold, blink, under, img, header;
    float sc;
    u32 col;
    s16 x, y, w, h, len;
    const char *s, *url;
} BItem;
#define BR_MAXI 500
static BItem br_it[BR_MAXI];
static int br_n = 0, br_totalH = 0, br_lw = 0, br_layoutSig = -1;
static u64 br_layoutT = 0;
static char br_pool[20000];
static int br_poolN = 0;
static char br_title[96] = "";
static u32 br_bg, br_fg, br_link;

enum { WI_LOGO, WI_SEARCHY, WI_CONSTR, WI_COUNTER, WI_SUN, WI_FIRE, WI_EMAIL, WI_RAINBOW, WI_GLOBE, WI_COUNT };
static const struct { const char *name; int w, h; } WIMG[WI_COUNT] = {
    {"logo", 120, 64}, {"searchy", 0, 40}, {"construction", 172, 40}, {"counter", 88, 22}, {"sun", 120, 50},
    {"fire", 160, 26}, {"email", 36, 28}, {"rainbow", 0, 8}, {"globe", 44, 44},
};

static char *brPool(const char *s, int n)
{
    if (n < 0) n = strlen(s);
    if (br_poolN + n + 1 > (int)sizeof(br_pool)) return (char *)"";
    char *p = br_pool + br_poolN;
    memcpy(p, s, n);
    p[n] = 0;
    br_poolN += n + 1;
    return p;
}
static BItem *brAdd(int type, int x, int y, int w, int h)
{
    static BItem dummy;
    if (br_n >= BR_MAXI) return &dummy;
    BItem *it = &br_it[br_n++];
    memset(it, 0, sizeof(*it));
    it->type = type; it->x = x; it->y = y; it->w = w; it->h = h;
    it->sc = S_UI;
    it->col = br_fg;
    return it;
}
static void brAddText(const char *s, float sc, bool bold, bool center, u32 col, const char *url, int indent,
                      bool bullet, bool blink, int cwid, int *y)
{
    int st[64], ln[64];
    int n = wrapText(s, sc, cwid - indent, st, ln, 64);
    int lh = (int)(lineH(sc) + 1.5f);
    const char *base = brPool(s, -1);
    const char *u = url ? brPool(url, -1) : NULL;
    for (int i = 0; i < n; i++) {
        float w = textWn(base + st[i], ln[i], sc) + (bold ? 1 : 0);
        int x = center ? (int)((cwid - w) / 2) : indent;
        BItem *it = brAdd(LI_TEXT, x, *y, (int)w + 1, lh);
        it->s = base + st[i];
        it->len = ln[i];
        it->sc = sc;
        it->bold = bold;
        it->col = col;
        it->url = u;
        it->blink = blink;
        it->under = u != NULL;
        if (bullet && i == 0) {
            BItem *b = brAdd(LI_BULLET, indent - 9, *y, 4, lh);
            b->col = col;
        }
        *y += lh;
    }
}

static int batteryPct(void)
{
    u8 lvl = 0;
    PTMU_GetBatteryLevel(&lvl);
    return (lvl > 5 ? 5 : lvl) * 20;
}
static void brExpand(char *out, int sz, const char *in)
{
    time_t now = time(NULL);
    struct tm *tm = gmtime(&now);
    int o = 0;
    while (*in && o < sz - 1) {
        char rep[160];
        int tl = 0;
        rep[0] = 0;
        if (*in == '{') {
            const char *e = strchr(in, '}');
            if (e && e - in < 16) {
                char tok[16];
                int n = e - in - 1;
                memcpy(tok, in + 1, n);
                tok[n] = 0;
                tl = n + 2;
                if (!strcmp(tok, "NAME")) snprintf(rep, sizeof(rep), "%s", g_osName);
                else if (!strcmp(tok, "BROWSER")) snprintf(rep, sizeof(rep), "%s", g_browserName);
                else if (!strcmp(tok, "DATE")) snprintf(rep, sizeof(rep), "%s, %s %d, %d", WDAYS[tm->tm_wday], MONTHS[tm->tm_mon], tm->tm_mday, tm->tm_year + 1900);
                else if (!strcmp(tok, "TIME")) timeStr(rep, sizeof(rep), false);
                else if (!strcmp(tok, "MODEL")) snprintf(rep, sizeof(rep), "%s", g_new3ds ? "New Nintendo 3DS" : "Nintendo 3DS");
                else if (!strcmp(tok, "BATTERY")) {
                    u8 chg = 0;
                    PTMU_GetBatteryChargeState(&chg);
                    snprintf(rep, sizeof(rep), "%d%%%s", batteryPct(), chg ? " (charging)" : "");
                } else if (!strcmp(tok, "WIFI")) {
                    static const char *ws[4] = {"No signal", "Weak", "Good", "Excellent"};
                    u8 s = osGetWifiStrength();
                    snprintf(rep, sizeof(rep), "%s", ws[s > 3 ? 3 : s]);
                } else if (!strcmp(tok, "UPTIME")) {
                    u64 up = (g_now - g_bootTime) / 1000;
                    snprintf(rep, sizeof(rep), "%lluh %02llum %02llus", up / 3600, (up / 60) % 60, up % 60);
                } else if (!strcmp(tok, "MEM")) snprintf(rep, sizeof(rep), "%lu KB", (unsigned long)(osGetMemRegionFree(MEMREGION_APPLICATION) / 1024));
                else if (!strcmp(tok, "JOKE")) snprintf(rep, sizeof(rep), "%s", JOKES[(now / 60) % NJOKES]);
                else if (tok[0] == 'D' && tok[1] >= '1' && tok[1] <= '7' && !tok[2]) snprintf(rep, sizeof(rep), "%s", WDAYS[(tm->tm_wday + tok[1] - '0') % 7]);
                else tl = 0;
            }
        }
        if (tl) {
            for (char *r = rep; *r && o < sz - 1; r++) out[o++] = *r;
            in += tl;
        } else out[o++] = *in++;
    }
    out[o] = 0;
}

static int brChatRevealed(void)
{
    int n = 0;
    if (br_loading) return 0;
    for (int i = 0; i < NCHAT; i++)
        if (br_loadEnd + CHAT_SCRIPT[i].delay * 1000ULL <= g_now) n++;
    for (int i = 0; i < br_chatN; i++)
        if (br_chat[i].t <= g_now) n++;
    return n;
}
static u32 chatColor(const char *who)
{
    static const u32 c[5] = {COL(0, 0, 200), COL(170, 0, 0), COL(0, 120, 0), COL(140, 0, 140), COL(0, 110, 130)};
    u32 h = 0;
    for (; *who; who++) h = h * 31 + (u8)*who;
    return c[h % 5];
}
static void brLayoutChat(int cwid, int *y)
{
    int i = 0, j = 0;
    char line[200];
    while (!br_loading) {
        u64 ti = i < NCHAT ? br_loadEnd + CHAT_SCRIPT[i].delay * 1000ULL : ~0ULL;
        u64 tj = j < br_chatN ? br_chat[j].t : ~0ULL;
        u64 t = ti < tj ? ti : tj;
        if (t > g_now) break;
        const char *who, *msg;
        if (ti <= tj) { who = CHAT_SCRIPT[i].who; msg = CHAT_SCRIPT[i].msg; i++; }
        else { who = br_chat[j].who; msg = br_chat[j].msg; j++; }
        if (!strcmp(who, "*")) {
            snprintf(line, sizeof(line), "*** %s", msg);
            brAddText(line, S_SM + 0.02f, false, false, K_SHADOW, NULL, 0, false, false, cwid, y);
        } else {
            snprintf(line, sizeof(line), "<%s> %s", who, msg);
            brAddText(line, S_UI, !strcmp(who, "You"), false, !strcmp(who, "You") ? K_BLACK : chatColor(who), NULL, 0, false, false, cwid, y);
        }
        *y += 2;
    }
    *y += 4;
    const char *label = "Say something...";
    BItem *b = brAdd(LI_BTN, 0, *y, (int)textW(label, S_UI) + 24, 22);
    b->s = brPool(label, -1);
    b->len = strlen(label);
    b->url = brPool("act:say", -1);
    *y += 26;
}
static void brLayoutGuestbook(int cwid, int *y)
{
    gbLoad();
    char line[200];
    int total = (int)(sizeof(GB_STATIC) / sizeof(GB_STATIC[0])) + br_gbN;
    for (int k = total - 1; k >= 0; k--) { /* newest first */
        const char *who, *date, *msg;
        if (k >= (int)(sizeof(GB_STATIC) / sizeof(GB_STATIC[0]))) {
            int u = k - (int)(sizeof(GB_STATIC) / sizeof(GB_STATIC[0]));
            who = "You (on a 3DS)"; date = br_gb[u].date; msg = br_gb[u].msg;
        } else { who = GB_STATIC[k].who; date = GB_STATIC[k].date; msg = GB_STATIC[k].msg; }
        snprintf(line, sizeof(line), "%s - %s", who, date);
        brAddText(line, 0.46f, true, false, br_link, NULL, 0, false, false, cwid, y);
        brAddText(msg, S_UI, false, false, br_fg, NULL, 0, false, false, cwid, y);
        *y += 6;
    }
    const char *label = "Sign the Guestbook";
    BItem *b = brAdd(LI_BTN, 0, *y, (int)textW(label, S_UI) + 24, 22);
    b->s = brPool(label, -1);
    b->len = strlen(label);
    b->url = brPool("act:sign", -1);
    *y += 26;
}

static void brLayout(int cwid)
{
    br_n = 0;
    br_poolN = 0;
    br_hasChat = false;
    br_bg = K_WHITE; br_fg = K_BLACK; br_link = COL(0, 0, 238);
    snprintf(br_title, sizeof(br_title), "%s", br_url);
    int y = 6;
    bool prevRow = false;
    char ex[600];
    for (int i = 0; br_lines && br_lines[i]; i++) {
        brExpand(ex, sizeof(ex), br_lines[i]);
        const char *a = ex;
        bool isRow = !strncmp(a, "ROW:", 4);
        if (prevRow && !isRow) y += 6;
        int r, g, b;
        if (!strncmp(a, "T:", 2)) snprintf(br_title, sizeof(br_title), "%s", a + 2);
        else if (sscanf(a, "BG:%d,%d,%d", &r, &g, &b) == 3) br_bg = COL(r, g, b);
        else if (sscanf(a, "FG:%d,%d,%d", &r, &g, &b) == 3) br_fg = COL(r, g, b);
        else if (sscanf(a, "LK:%d,%d,%d", &r, &g, &b) == 3) br_link = COL(r, g, b);
        else if (!strncmp(a, "H1:", 3)) { y += 2; brAddText(a + 3, 0.62f, true, false, br_fg, NULL, 0, false, false, cwid, &y); y += 4; }
        else if (!strncmp(a, "H2:", 3)) { y += 4; brAddText(a + 3, 0.5f, true, false, br_fg, NULL, 0, false, false, cwid, &y); y += 2; }
        else if (!strncmp(a, "P:", 2)) { brAddText(a + 2, S_UI, false, false, br_fg, NULL, 0, false, false, cwid, &y); y += 5; }
        else if (!strncmp(a, "C:", 2)) { brAddText(a + 2, S_UI, false, true, br_fg, NULL, 0, false, false, cwid, &y); y += 4; }
        else if (!strncmp(a, "BL:", 3)) { brAddText(a + 3, 0.5f, true, true, COL(255, 60, 60), NULL, 0, false, true, cwid, &y); y += 4; }
        else if (!strncmp(a, "LI:", 3)) { brAddText(a + 3, S_UI, false, false, br_fg, NULL, 14, true, false, cwid, &y); y += 2; }
        else if (!strncmp(a, "L:", 2) || !strncmp(a, "LL:", 3)) {
            bool bul = a[1] == 'L';
            const char *spec = a + (bul ? 3 : 2);
            const char *bar = strchr(spec, '|');
            char url[200];
            int ul = bar ? (int)(bar - spec) : (int)strlen(spec);
            if (ul > 199) ul = 199;
            memcpy(url, spec, ul);
            url[ul] = 0;
            brAddText(bar ? bar + 1 : spec, S_UI, false, false, br_link, url, bul ? 14 : 0, bul, false, cwid, &y);
            y += bul ? 3 : 5;
        } else if (!strncmp(a, "BTN:", 4)) {
            const char *bar = strchr(a + 4, '|');
            if (bar) {
                BItem *it = brAdd(LI_BTN, 0, y, (int)textW(bar + 1, S_UI) + 24, 22);
                it->s = brPool(bar + 1, -1);
                it->len = strlen(bar + 1);
                it->url = brPool(a + 4, bar - (a + 4));
                y += 26;
            }
        } else if (!strcmp(a, "HR")) { brAdd(LI_HR, 0, y, cwid, 10); y += 10; }
        else if (!strcmp(a, "GAP")) y += 8;
        else if (!strncmp(a, "MQ:", 3)) {
            BItem *it = brAdd(LI_MARQ, 0, y, cwid, 16);
            it->s = brPool(a + 3, -1);
            it->len = strlen(a + 3);
            it->col = br_link;
            y += 18;
        } else if (!strncmp(a, "IMG:", 4)) {
            for (int k = 0; k < WI_COUNT; k++)
                if (!strcmp(a + 4, WIMG[k].name)) {
                    int w = WIMG[k].w ? WIMG[k].w : cwid;
                    BItem *it = brAdd(LI_IMG, (cwid - w) / 2, y, w, WIMG[k].h);
                    it->img = k;
                    y += WIMG[k].h + 4;
                }
        } else if (!strcmp(a, "SEARCH")) { brAdd(LI_SEARCH, (cwid - 214) / 2, y, 214, 22); y += 28; }
        else if (isRow) {
            BItem *it = brAdd(LI_ROW, 0, y, cwid, 15);
            it->s = brPool(a + 4, -1);
            it->header = !prevRow;
            y += 15;
        } else if (!strcmp(a, "CHATROOM")) { br_hasChat = true; brLayoutChat(cwid, &y); }
        else if (!strcmp(a, "GUESTBOOK")) brLayoutGuestbook(cwid, &y);
        prevRow = isRow;
    }
    br_totalH = y + 10;
    br_lw = cwid;
    snprintf(W[W_BROWSER].title, sizeof(W[W_BROWSER].title), "%s - %s", br_title, g_browserName);
}

/* ---- navigation ---- */
static void brNorm(char *out, int sz, const char *in)
{
    while (*in == ' ') in++;
    if (!strncasecmp(in, "http://", 7)) in += 7;
    else if (!strncasecmp(in, "https://", 8)) in += 8;
    int o = 0;
    for (; *in && o < sz - 1; in++) out[o++] = tolower((unsigned char)*in);
    out[o] = 0;
    while (o > 0 && (out[o - 1] == '/' || out[o - 1] == ' ')) out[--o] = 0;
}
static int brFindSite(const char *norm)
{
    const char *n2 = strncmp(norm, "www.", 4) ? norm : norm + 4;
    for (int i = 0; i < NSITES; i++) {
        const char *s2 = strncmp(SITES[i].url, "www.", 4) ? SITES[i].url : SITES[i].url + 4;
        if (!strcmp(n2, s2)) return i;
    }
    return -1;
}
static const char *siteLine(int si, const char *prefix)
{
    for (int i = 0; SITES[si].lines[i]; i++)
        if (!strncmp(SITES[si].lines[i], prefix, strlen(prefix))) return SITES[si].lines[i] + strlen(prefix);
    return "";
}
static void brBuildSearch(const char *q)
{
    br_dynN = 0;
    dynAdd("T:Searchy! results for \"%s\"", q);
    dynAdd("IMG:searchy");
    dynAdd("SEARCH");
    char words[8][40];
    int nw = 0;
    const char *p = q;
    while (*p && nw < 8) {
        while (*p == ' ') p++;
        int l = 0;
        while (*p && *p != ' ' && l < 39) words[nw][l++] = *p++;
        while (*p && *p != ' ') p++;
        words[nw][l] = 0;
        if (l >= 2) nw++;
    }
    int score[NSITES], order[NSITES], found = 0;
    for (int s = 0; s < NSITES; s++) {
        score[s] = 0;
        order[s] = s;
        for (int w = 0; w < nw; w++) {
            if (strcasestr(SITES[s].url, words[w])) score[s] += 2;
            for (int i = 0; SITES[s].lines[i]; i++)
                if (strcasestr(SITES[s].lines[i], words[w])) score[s] += !strncmp(SITES[s].lines[i], "T:", 2) ? 3 : 1;
        }
        if (score[s]) found++;
    }
    for (int a = 0; a < NSITES; a++)
        for (int b = a + 1; b < NSITES; b++)
            if (score[order[b]] > score[order[a]]) { int t = order[a]; order[a] = order[b]; order[b] = t; }
    dynAdd("C:Searchy found %d page%s for \"%s\"", found, found == 1 ? "" : "s", q);
    dynAdd("HR");
    char ex[300];
    for (int k = 0; k < NSITES && score[order[k]]; k++) {
        int s = order[k];
        brExpand(ex, sizeof(ex), siteLine(s, "T:"));
        dynAdd("L:%s|%s", SITES[s].url, ex);
        brExpand(ex, sizeof(ex), siteLine(s, "P:")[0] ? siteLine(s, "P:") : siteLine(s, "C:"));
        if (strlen(ex) > 110) strcpy(ex + 107, "...");
        if (ex[0]) dynAdd("P:%s", ex);
        dynAdd("C:http://%s/", SITES[s].url);
    }
    if (!found) {
        dynAdd("P:Sorry, Searchy couldn't find any pages about \"%s\".", q);
        dynAdd("P:Try searching for news, games, weather, chat or jokes.");
    }
    dynAdd("HR");
    dynAdd("C:Searchy! - Finding stuff since 1995");
}
static void brBuildError(const char *url)
{
    br_dynN = 0;
    dynAdd("T:Cannot find server");
    dynAdd("IMG:globe");
    dynAdd("H2:This page could not be found");
    dynAdd("P:{BROWSER} could not find the Web site \"%s\". It may be busy, it may have moved, or it may never have existed at all.", url);
    dynAdd("HR");
    dynAdd("P:You can try:");
    dynAdd("LI:Checking that the address is spelled correctly.");
    dynAdd("LI:Pressing the Refresh button to try again.");
    dynAdd("LI:Searching for it on Searchy:");
    dynAdd("SEARCH");
    dynAdd("LL:" BR_HOME "|Go to the home page");
}
static void brEncodeQuery(char *out, int sz, const char *q)
{
    int o = 0;
    for (; *q && o < sz - 1; q++) out[o++] = *q == ' ' ? '+' : *q;
    out[o] = 0;
}
static const int APPLINKS_W[] = {W_MINES, W_PAINT, W_CALC, W_NOTEPAD, W_CLOCK, W_TASKMGR};
static const char *APPLINKS[] = {"mines", "paint", "calc", "notepad", "clock", "taskmgr"};
enum { KB_NONE, KB_NOTEPAD, KB_URL, KB_SEARCH, KB_CHAT, KB_GUEST };
static int g_kbKind = KB_NONE;

static void brOpen(const char *url, bool addHist)
{
    if (!strncmp(url, "app:", 4)) {
        for (int i = 0; i < (int)(sizeof(APPLINKS) / sizeof(APPLINKS[0])); i++)
            if (!strcmp(url + 4, APPLINKS[i])) openWin(APPLINKS_W[i]);
        return;
    }
    if (!strncmp(url, "act:", 4)) {
        if (!strcmp(url + 4, "say")) g_kbKind = KB_CHAT;
        else if (!strcmp(url + 4, "sign")) g_kbKind = KB_GUEST;
        else if (!strcmp(url + 4, "search")) g_kbKind = KB_SEARCH;
        return;
    }
    char norm[256];
    brNorm(norm, sizeof(norm), url);
    if (!norm[0]) return;
    const char *sp = strstr(norm, "searchy.web/search?q=");
    if (sp) {
        char q[100];
        int o = 0;
        for (const char *c = sp + strlen("searchy.web/search?q="); *c && o < 99; c++) q[o++] = *c == '+' ? ' ' : *c;
        q[o] = 0;
        brBuildSearch(q);
        br_lines = br_dynLines;
        char enc[120];
        brEncodeQuery(enc, sizeof(enc), q);
        snprintf(br_url, sizeof(br_url), "www.searchy.web/search?q=%s", enc);
    } else if (!strcmp(norm, "favorites")) {
        br_lines = PG_FAV;
        snprintf(br_url, sizeof(br_url), "favorites");
    } else if (!strcmp(norm, "about:blank")) {
        br_lines = PG_BLANK;
        snprintf(br_url, sizeof(br_url), "about:blank");
    } else {
        int si = brFindSite(norm);
        if (si >= 0) {
            br_lines = SITES[si].lines;
            if (br_lines == PG_CHAT) br_chatN = 0;
            snprintf(br_url, sizeof(br_url), "%s", SITES[si].url);
        } else if (!strchr(norm, '.')) { /* not an address: search for it instead */
            char enc[120];
            brEncodeQuery(enc, sizeof(enc), norm);
            char s[160];
            snprintf(s, sizeof(s), "www.searchy.web/search?q=%s", enc);
            brOpen(s, addHist);
            return;
        } else {
            brBuildError(norm);
            br_lines = br_dynLines;
            snprintf(br_url, sizeof(br_url), "%s", norm);
        }
    }
    if (addHist) {
        if (br_hp + 1 >= 24) { memmove(br_hist, br_hist + 1, sizeof(br_hist[0]) * 23); br_hp--; }
        br_hp++;
        snprintf(br_hist[br_hp], sizeof(br_hist[0]), "%s", br_url);
        br_hn = br_hp + 1;
    }
    br_loading = true;
    br_loadStart = g_now;
    br_loadDur = 450 + rand() % 900;
    br_scroll = 0;
    br_dirty = true;
}
static void brTick(void)
{
    if (br_loading && g_now - br_loadStart >= br_loadDur) {
        br_loading = false;
        br_loadEnd = g_now;
        br_dirty = true;
    }
}
static void brChatSay(const char *msg)
{
    for (int k = 0; k < 2; k++) {
        if (br_chatN == 32) { memmove(br_chat, br_chat + 1, sizeof(br_chat[0]) * 31); br_chatN = 31; }
        int r = rand() % NREPLIES;
        const char *who = k == 0 ? "You" : CHAT_REPLIES[r].who;
        const char *m = k == 0 ? msg : CHAT_REPLIES[r].msg;
        u64 t = k == 0 ? g_now : g_now + 1500 + rand() % 2000;
        int pos = br_chatN;
        while (pos > 0 && br_chat[pos - 1].t > t) pos--;
        memmove(br_chat + pos + 1, br_chat + pos, sizeof(br_chat[0]) * (br_chatN - pos));
        snprintf(br_chat[pos].who, sizeof(br_chat[0].who), "%s", who);
        snprintf(br_chat[pos].msg, sizeof(br_chat[0].msg), "%s", m);
        for (char *c = br_chat[pos].msg; *c; c++) if (*c == '\n') *c = ' ';
        br_chat[pos].t = t;
        br_chatN++;
    }
    br_dirty = true;
}
static void brDisplayUrl(char *out, int sz)
{
    if (!strcmp(br_url, "favorites")) snprintf(out, sz, "Favorites");
    else if (!strcmp(br_url, "about:blank")) snprintf(out, sz, "about:blank");
    else if (strchr(br_url, '?')) snprintf(out, sz, "http://%s", br_url);
    else snprintf(out, sz, "http://%s/", br_url);
}
/* the on-screen keyboard for the address bar, searches, chat and the guestbook */
static void brKeyboard(int kind)
{
    static char buf[600];
    char init[300] = "";
    const char *hint = "", *ok = "OK";
    int maxc = kind == KB_URL ? 150 : kind == KB_GUEST ? 120 : 80;
    switch (kind) {
    case KB_URL: hint = "Type a Web address"; ok = "Go"; brDisplayUrl(init, sizeof(init)); break;
    case KB_SEARCH: hint = "Search the Web with Searchy!"; ok = "Search"; break;
    case KB_CHAT: hint = "Say something to the room"; ok = "Send"; break;
    case KB_GUEST: hint = "Write a message for the guestbook"; ok = "Sign"; break;
    }
    SwkbdState kb;
    swkbdInit(&kb, SWKBD_TYPE_NORMAL, 2, maxc);
    if (init[0]) swkbdSetInitialText(&kb, init);
    swkbdSetHintText(&kb, hint);
    swkbdSetValidation(&kb, SWKBD_NOTEMPTY_NOTBLANK, 0, 0);
    swkbdSetButton(&kb, SWKBD_BUTTON_LEFT, "Cancel", false);
    swkbdSetButton(&kb, SWKBD_BUTTON_RIGHT, ok, true);
    buf[0] = 0;
    if (swkbdInputText(&kb, buf, sizeof(buf)) != SWKBD_BUTTON_RIGHT || !buf[0]) return;
    switch (kind) {
    case KB_URL: brOpen(buf, true); break;
    case KB_SEARCH: {
        char enc[200], u[260];
        brEncodeQuery(enc, sizeof(enc), buf);
        snprintf(u, sizeof(u), "www.searchy.web/search?q=%s", enc);
        brOpen(u, true);
        break;
    }
    case KB_CHAT: brChatSay(buf); break;
    case KB_GUEST: gbAdd(buf); br_dirty = true; sndDing(); break;
    }
}

/* ---- drawing ---- */
#define BR_PAGE_Y 44
#define BR_STAT_H 17
#define BR_OX 9
static int brPageH(int ch) { return ch - BR_PAGE_Y - BR_STAT_H; }
static int brVis(int ch) { return brPageH(ch) - 4; }
static int brCW(int cw) { return cw - 4 - 4 - 13 - 10; }
static void brClamp(int ch)
{
    int mx = br_totalH - brVis(ch);
    if (mx < 0) mx = 0;
    if (br_scroll > mx) br_scroll = mx;
    if (br_scroll < 0) br_scroll = 0;
}
static void brEnsureLayout(int cw, int ch)
{
    int cwid = brCW(cw);
    int sig = br_hasChat ? brChatRevealed() : 0;
    if (!br_dirty && br_lw == cwid && g_now - br_layoutT < 1000 && sig == br_layoutSig) return;
    int prevSig = br_layoutSig;
    brLayout(cwid);
    br_layoutT = g_now;
    br_layoutSig = br_hasChat ? brChatRevealed() : 0;
    br_dirty = false;
    /* in the chat room, new messages scroll into view unless the page is being dragged */
    if (br_hasChat && br_layoutSig != prevSig && br_cap != 1) br_scroll = br_totalH;
    brClamp(ch);
}
static u32 hueCol(float h)
{
    h = fmodf(h, 360.0f);
    if (h < 0) h += 360;
    float x = 1 - fabsf(fmodf(h / 60.0f, 2) - 1);
    float r = 0, g = 0, b = 0;
    if (h < 60) { r = 1; g = x; } else if (h < 120) { r = x; g = 1; } else if (h < 180) { g = 1; b = x; }
    else if (h < 240) { g = x; b = 1; } else if (h < 300) { r = x; b = 1; } else { r = 1; b = x; }
    return COL((int)(r * 255), (int)(g * 255), (int)(b * 255));
}
static void drawGlobe(float cx, float cy, float r, float ph)
{
    /* longitude, latitude (fraction of r), width, height of each landmass */
    static const float LAND[][4] = {{0.0f, -0.38f, 0.42f, 0.30f}, {0.35f, 0.18f, 0.30f, 0.42f}, {1.9f, -0.30f, 0.50f, 0.34f},
                                    {2.3f, 0.30f, 0.28f, 0.30f},  {3.7f, -0.05f, 0.36f, 0.52f}, {5.0f, 0.42f, 0.30f, 0.20f}};
    C2D_DrawCircleSolid(cx, cy, Z, r + 1, K_BLACK);
    C2D_DrawCircleSolid(cx, cy, Z, r, COL(30, 90, 220));
    for (int k = 0; k < 6; k++) {
        float lon = ph + LAND[k][0], c = cosf(lon);
        if (c < 0.2f) continue;
        float lat = LAND[k][1], half = sqrtf(1 - lat * lat) * r;
        float x = cx + sinf(lon) * half * 0.85f, y = cy + lat * r;
        float w = LAND[k][2] * r * c, h = LAND[k][3] * r;
        C2D_DrawEllipseSolid(x - w, y - h, Z, w * 2, h * 2, COL(40, 170, 60));
    }
    C2D_DrawCircleSolid(cx - r * 0.38f, cy - r * 0.38f, Z, r * 0.28f, COLA(255, 255, 255, 60));
}
static void drawWebImg(int id, float x, float y, float w, float h)
{
    float t = (float)(g_now % 1000000);
    switch (id) {
    case WI_LOGO: drawWaveLogo(x + 50, y + 4, 64, 56, t / 650.0f); break;
    case WI_SEARCHY: {
        static const char *word = "Searchy!";
        static const u32 cols[8] = {COL(0, 70, 220), COL(220, 30, 30), COL(240, 180, 0), COL(0, 70, 220),
                                    COL(0, 150, 60), COL(220, 30, 30), COL(240, 120, 0), COL(140, 0, 170)};
        float sc = 0.95f, tw = textW(word, sc), xx = x + (w - tw) / 2;
        for (int i = 0; word[i]; i++) {
            char b[2] = {word[i], 0};
            float bob = sinf(t / 300.0f + i * 0.8f) * 1.5f;
            textB(xx + 1, y + 6 + bob + 1, sc, COLA(0, 0, 0, 60), b);
            textB(xx, y + 6 + bob, sc, cols[i], b);
            xx += charW(word[i], sc);
        }
        break;
    }
    case WI_CONSTR: {
        fill(x, y + 4, w, 32, COL(255, 210, 0));
        for (float sx = x + 4; sx + 10 <= x + w; sx += 18) {
            C2D_DrawTriangle(sx, y + 4, K_BLACK, sx + 9, y + 4, K_BLACK, sx, y + 20, K_BLACK, Z);
            C2D_DrawTriangle(sx + 9, y + 36, K_BLACK, sx + 18 > x + w ? x + w : sx + 18, y + 36, K_BLACK, sx + 18 > x + w ? x + w : sx + 18, y + 20, K_BLACK, Z);
        }
        frame4(x, y + 4, w, 32, K_BLACK, K_BLACK, K_BLACK, K_BLACK);
        fill(x + 16, y + 12, w - 32, 16, K_BLACK);
        textC(x + w / 2, y + 12 + (16 - lineH(0.4f)) / 2, 0.4f, COL(255, 210, 0), "UNDER CONSTRUCTION");
        break;
    }
    case WI_COUNTER: {
        char d[8];
        snprintf(d, sizeof(d), "%06u", (unsigned)(1000 + (time(NULL) / 37) % 90000));
        fill(x, y, w, h, K_SHADOW);
        for (int i = 0; i < 6; i++) {
            fill(x + 3 + i * 14, y + 2, 12, 18, K_BLACK);
            char b[2] = {d[i], 0};
            textC(x + 9 + i * 14, y + 11 - lineH(0.48f) / 2, 0.48f, COL(80, 255, 80), b);
        }
        break;
    }
    case WI_SUN: {
        float cx = x + 34, cy = y + 25, rot = t / 900.0f;
        for (int k = 0; k < 10; k++) {
            float a = rot + k * (float)M_PI / 5;
            C2D_DrawLine(cx + cosf(a) * 15, cy + sinf(a) * 15, COL(255, 170, 0), cx + cosf(a) * 22, cy + sinf(a) * 22, COL(255, 170, 0), 2.5f, Z);
        }
        C2D_DrawCircleSolid(cx, cy, Z, 13, COL(255, 210, 0));
        float cl = x + 70 + sinf(t / 700.0f) * 4;
        C2D_DrawEllipseSolid(cl, y + 22, Z, 44, 20, K_WHITE);
        C2D_DrawEllipseSolid(cl + 10, y + 12, Z, 24, 20, K_WHITE);
        break;
    }
    case WI_FIRE: {
        for (int i = 0; i < 16; i++) {
            float fx = x + i * 10, fh = 14 + 9 * (0.5f + 0.5f * sinf(t / 90.0f + i * 1.7f));
            C2D_DrawTriangle(fx, y + h, COL(220, 30, 0), fx + 10, y + h, COL(220, 30, 0), fx + 5, y + h - fh, COL(255, 140, 0), Z);
            C2D_DrawTriangle(fx + 2.5f, y + h, COL(255, 200, 0), fx + 7.5f, y + h, COL(255, 200, 0), fx + 5, y + h - fh * 0.55f, COL(255, 255, 160), Z);
        }
        break;
    }
    case WI_EMAIL: {
        float by = y + 4 + sinf(t / 200.0f) * 3;
        fill(x + 3, by, 30, 20, K_BLACK);
        fill(x + 4, by + 1, 28, 18, K_WHITE);
        C2D_DrawLine(x + 4, by + 1, K_BLACK, x + 18, by + 11, K_BLACK, 1, Z);
        C2D_DrawLine(x + 32, by + 1, K_BLACK, x + 18, by + 11, K_BLACK, 1, Z);
        break;
    }
    case WI_RAINBOW: {
        int n = 32;
        for (int i = 0; i < n; i++) fill(x + w * i / n, y + 2, w / n + 1, 4, hueCol(i * 360.0f / n - t / 6.0f));
        break;
    }
    case WI_GLOBE: drawGlobe(x + w / 2, y + h / 2, h / 2 - 2, t / 400.0f); break;
    }
}
static void brMarquee(float x, float y, float w, const char *s, u32 col)
{
    float tw = textW(s, S_UI);
    float off = x + w - fmodf((g_now - br_loadEnd) / 22.0f, w + tw);
    const u8 *p = (const u8 *)s;
    char b[8];
    while (*p) {
        u32 cp;
        ssize_t k = decode_utf8(&cp, p);
        if (k <= 0 || k > 4) { p++; continue; }
        float cw = charW(cp, S_UI);
        if (off >= x && off + cw <= x + w && cp != ' ') {
            memcpy(b, p, k);
            b[k] = 0;
            text(off, y, S_UI, col, b);
        }
        off += cw;
        p += k;
    }
}
static void brGlyph(int i, float x, float y, bool en)
{
    float cx = x + 13, cy = y + 10;
    u32 g = en ? COL(0, 140, 0) : K_SHADOW;
    switch (i) {
    case 0:
        C2D_DrawTriangle(cx - 8, cy, g, cx - 1, cy - 7, g, cx - 1, cy + 7, g, Z);
        fill(cx - 1, cy - 3, 8, 6, g);
        break;
    case 1:
        C2D_DrawTriangle(cx + 8, cy, g, cx + 1, cy - 7, g, cx + 1, cy + 7, g, Z);
        fill(cx - 7, cy - 3, 8, 6, g);
        break;
    case 2:
        C2D_DrawCircleSolid(cx, cy, Z, 7, en ? COL(210, 0, 0) : K_SHADOW);
        C2D_DrawLine(cx - 3.5f, cy - 3.5f, K_WHITE, cx + 3.5f, cy + 3.5f, K_WHITE, 2, Z);
        C2D_DrawLine(cx + 3.5f, cy - 3.5f, K_WHITE, cx - 3.5f, cy + 3.5f, K_WHITE, 2, Z);
        break;
    case 3: {
        float px = cx + 6, py = cy;
        for (int s = 1; s <= 10; s++) {
            float a = s * 0.5f;
            float nx = cx + cosf(a) * 6, ny = cy - sinf(a) * 6;
            C2D_DrawLine(px, py, g, nx, ny, g, 2, Z);
            px = nx; py = ny;
        }
        C2D_DrawTriangle(cx + 3, cy - 1, g, cx + 9, cy - 1, g, cx + 6, cy + 4, g, Z);
        break;
    }
    case 4:
        C2D_DrawTriangle(cx - 9, cy, COL(170, 0, 0), cx, cy - 8, COL(170, 0, 0), cx + 9, cy, COL(170, 0, 0), Z);
        fill(cx - 6, cy, 12, 8, COL(240, 230, 190));
        fill(cx - 1.5f, cy + 3, 4, 5, COL(120, 60, 0));
        break;
    case 5:
        C2D_DrawLine(cx + 1, cy + 1, K_BLACK, cx + 7, cy + 7, K_BLACK, 3, Z);
        C2D_DrawCircleSolid(cx - 2, cy - 2, Z, 6, K_BLACK);
        C2D_DrawCircleSolid(cx - 2, cy - 2, Z, 4.2f, COL(190, 225, 255));
        break;
    case 6:
        for (int k = 0; k < 5; k++) {
            float a0 = -1.5708f + k * 1.2566f, a1 = a0 + 0.6283f, a2 = a0 - 0.6283f;
            C2D_DrawTriangle(cx + cosf(a0) * 8, cy + sinf(a0) * 8, COL(255, 200, 0), cx + cosf(a1) * 3.5f, cy + sinf(a1) * 3.5f,
                             COL(255, 200, 0), cx + cosf(a2) * 3.5f, cy + sinf(a2) * 3.5f, COL(255, 200, 0), Z);
        }
        C2D_DrawCircleSolid(cx, cy, Z, 3.6f, COL(255, 200, 0));
        break;
    }
}
static bool brCanBack(void) { return br_hp > 0; }
static bool brCanFwd(void) { return br_hp < br_hn - 1; }

static void brDraw(int t, int cx, int cy, int cw, int ch)
{
    brEnsureLayout(cw, ch);
    brClamp(ch);
    int px = cx + 2, py = cy + BR_PAGE_Y, pw = cw - 4, ph = brPageH(ch);
    int cwid = brCW(cw);
    fill(px + 2, py + 2, pw - 4 - 13, ph - 4, br_bg);
    float reveal = 1e9f;
    if (br_loading) {
        float p = (float)(g_now - br_loadStart) / br_loadDur;
        reveal = p < 0.3f ? -1 : (p - 0.3f) / 0.7f * (br_totalH + 20);
    }
    int ox = cx + BR_OX, oy = py + 2 - br_scroll;
    /* link being pressed (shown in red) */
    int hx = -9999, hy = -9999;
    if (g_ptr.down && g_cap == CAP_APP && g_capWin == t && br_cap == 1 && !br_moved) {
        hx = g_ptr.x - cx - BR_OX;
        hy = g_ptr.y - cy - (BR_PAGE_Y + 2) + br_scroll;
    }
    char tmp[256];
    for (int i = 0; i < br_n; i++) {
        BItem *it = &br_it[i];
        if (it->y > reveal) continue;
        int iy = oy + it->y;
        if (iy + it->h <= py || iy < cy || iy >= py + ph || iy + it->h > py + ph + BR_STAT_H - 1) continue;
        int ix = ox + it->x;
        switch (it->type) {
        case LI_TEXT: {
            if (it->blink && (g_now / 500) % 2) break;
            int l = it->len > 255 ? 255 : it->len;
            memcpy(tmp, it->s, l);
            tmp[l] = 0;
            bool act = it->url && in(hx, hy, it->x, it->y - 1, it->w, it->h + 2);
            u32 c = act ? COL(255, 0, 0) : it->col;
            if (it->bold) textB(ix, iy, it->sc, c, tmp);
            else text(ix, iy, it->sc, c, tmp);
            if (it->under) fill(ix, iy + lineH(it->sc) - 1, it->w - 1, 1, c);
            break;
        }
        case LI_BULLET: fill(ix, iy + it->h / 2 - 2, 4, 4, it->col); break;
        case LI_HR:
            fill(ix, iy + 4, it->w, 1, K_SHADOW);
            fill(ix, iy + 5, it->w, 1, K_WHITE);
            break;
        case LI_MARQ: brMarquee(ix, iy + 1, it->w, it->s, it->col); break;
        case LI_IMG: drawWebImg(it->img, ix, iy, it->w, it->h); break;
        case LI_SEARCH:
            sunken(ix, iy + 1, 150, 20, K_WHITE);
            text(ix + 5, iy + 1 + (20 - lineH(S_UI)) / 2, S_UI, K_SHADOW, "Type here to search");
            button(t, ix + 156, iy, 58, 22, "Search", S_UI, K_BLACK);
            break;
        case LI_BTN: {
            int l = it->len > 255 ? 255 : it->len;
            memcpy(tmp, it->s, l);
            tmp[l] = 0;
            button(t, ix, iy, it->w, it->h, tmp, S_UI, K_BLACK);
            break;
        }
        case LI_ROW: {
            int ncol = 1;
            for (const char *c = it->s; *c; c++) ncol += *c == '|';
            float colw = (float)it->w / ncol;
            const char *c = it->s;
            for (int k = 0; k < ncol; k++) {
                const char *e = strchr(c, '|');
                int l = e ? (int)(e - c) : (int)strlen(c);
                if (l > 255) l = 255;
                memcpy(tmp, c, l);
                tmp[l] = 0;
                float x0 = ix + k * colw;
                if (it->header) fill(x0, iy, colw, it->h, COLA(128, 128, 128, 90));
                frame4(x0, iy, colw + 1, it->h + 1, K_SHADOW, K_SHADOW, COLA(0, 0, 0, 0), COLA(0, 0, 0, 0));
                char fit[128];
                fitText(fit, sizeof(fit), tmp, S_SM + 0.02f, colw - 6);
                if (it->header) textB(x0 + 4, iy + 1, S_SM + 0.02f, br_fg, fit);
                else text(x0 + 4, iy + 1, S_SM + 0.02f, br_fg, fit);
                c = e ? e + 1 : c + l;
            }
            break;
        }
        }
    }
    (void)cwid;
    /* browser chrome, drawn last so it covers anything that sticks out of the page */
    fill(cx, cy, cw, BR_PAGE_Y, K_FACE);
    for (int i = 0; i < 7; i++) {
        int bx = cx + 2 + i * 28, by = cy + 2;
        bool en = i == 0 ? brCanBack() : i == 1 ? brCanFwd() : i == 2 ? br_loading : true;
        bool d = en && hot(t, bx, by, 26, 20);
        if (d) pressedB(bx, by, 26, 20); else raised(bx, by, 26, 20);
        brGlyph(i, bx + d, by + d, en);
    }
    sunken(cx + cw - 30, cy + 1, 28, 22, K_BLACK);
    drawGlobe(cx + cw - 16, cy + 12, 8, br_loading ? g_now / 120.0f : 0.6f);
    text(cx + 4, cy + 26, S_UI, K_BLACK, "Address");
    sunken(cx + 46, cy + 24, cw - 46 - 30, 18, K_WHITE);
    char addr[300], fit[200];
    brDisplayUrl(addr, sizeof(addr));
    fitText(fit, sizeof(fit), addr, S_UI, cw - 46 - 30 - 8);
    text(cx + 50, cy + 24 + (18 - lineH(S_UI)) / 2, S_UI, K_BLACK, fit);
    button(t, cx + cw - 28, cy + 24, 26, 18, "Go", S_UI, K_BLACK);
    fill(cx, py + ph, cw, ch - BR_PAGE_Y - ph, K_FACE);
    frame4(px, py, pw, ph, K_SHADOW, K_WHITE, K_BLACK, K_LIGHT);
    drawVScroll(px + pw - 2 - 13, py + 2, ph - 4, br_totalH, brVis(ch), br_scroll);
    int sy = cy + ch - 16;
    thinSunken(cx + 2, sy, cw - 96, 15);
    thinSunken(cx + cw - 92, sy, 90, 15);
    char st[300];
    if (br_loading) {
        float p = (float)(g_now - br_loadStart) / br_loadDur;
        const char *host = br_url;
        if (p < 0.3f) snprintf(st, sizeof(st), "Finding site: %.*s", (int)strcspn(host, "/?"), host);
        else snprintf(st, sizeof(st), "Opening page %s...", addr);
        for (int k = 0; k < 10 && k < (int)(p * 11); k++) fill(cx + cw - 88 + k * 8.5f, sy + 3, 7, 9, K_NAVY);
    } else {
        snprintf(st, sizeof(st), "Done");
        drawGlobe(cx + cw - 82, sy + 7.5f, 5, 0.6f);
        text(cx + cw - 72, sy + 1, S_SM, K_BLACK, "Internet zone");
    }
    fitText(fit, sizeof(fit), st, S_SM, cw - 104);
    text(cx + 6, sy + 1, S_SM, K_BLACK, fit);
}
static void brScrollBy(int d, int ch)
{
    br_scroll += d;
    brClamp(ch);
}
static void brPress(int t, int lx, int ly)
{
    int cw = CW(t), ch = CH(t);
    br_cap = 0;
    for (int i = 0; i < 7; i++)
        if (in(lx, ly, 2 + i * 28, 2, 26, 20)) {
            switch (i) {
            case 0: if (brCanBack()) { br_hp--; brOpen(br_hist[br_hp], false); } break;
            case 1: if (brCanFwd()) { br_hp++; brOpen(br_hist[br_hp], false); } break;
            case 2: if (br_loading) { br_loading = false; br_loadEnd = g_now; br_dirty = true; } break;
            case 3: if (br_hp >= 0) brOpen(br_hist[br_hp], false); break;
            case 4: brOpen(BR_HOME, true); break;
            case 5: brOpen("www.searchy.web", true); break;
            case 6: brOpen("favorites", true); break;
            }
            return;
        }
    if (in(lx, ly, 46, 24, cw - 76, 18)) { g_kbKind = KB_URL; return; }
    if (in(lx, ly, cw - 28, 24, 26, 18)) { if (br_hp >= 0) brOpen(br_hist[br_hp], false); return; }
    int ph = brPageH(ch), sbx = 2 + (cw - 4) - 2 - 13;
    int part = scrollHit(lx, ly, sbx, BR_PAGE_Y + 2, ph - 4, br_totalH, brVis(ch), br_scroll);
    if (part) {
        br_cap = 2;
        br_part = part;
        br_rep = g_now + 350;
        brScrollBy(part == 1 ? -20 : part == 2 ? 20 : part == 3 ? -brVis(ch) : brVis(ch), ch);
        return;
    }
    if (in(lx, ly, 2, BR_PAGE_Y, cw - 4 - 15, ph)) {
        br_cap = 1;
        br_dragY0 = ly;
        br_scroll0 = br_scroll;
        br_moved = false;
    }
}
static void brHold(int t, int lx, int ly)
{
    (void)lx;
    if (br_cap == 1) {
        int dy = ly - br_dragY0;
        if (abs(dy) > 5) br_moved = true;
        if (br_moved) { br_scroll = br_scroll0 - dy; brClamp(CH(t)); }
    } else if (br_cap == 2 && (br_part == 1 || br_part == 2) && g_now > br_rep) {
        br_rep = g_now + 60;
        brScrollBy(br_part == 1 ? -12 : 12, CH(t));
    }
}
static void brRelease(int t, int lx, int ly)
{
    (void)t;
    if (br_cap == 1 && !br_moved) {
        int x = lx - BR_OX, y = ly - (BR_PAGE_Y + 2) + br_scroll;
        for (int i = 0; i < br_n; i++) {
            BItem *it = &br_it[i];
            if (it->type == LI_SEARCH && in(x, y, it->x, it->y, it->w, it->h)) { g_kbKind = KB_SEARCH; break; }
            if (it->url && in(x, y, it->x, it->y - 1, it->w, it->h + 2)) {
                char u[200];
                snprintf(u, sizeof(u), "%s", it->url);
                brOpen(u, true);
                break;
            }
        }
    }
    br_cap = 0;
}
static void brInit(void)
{
    br_hn = 0;
    br_hp = -1;
    br_layoutSig = -1;
    brOpen(BR_HOME, true);
}

/* ------------------------------------------------------------------ Task Manager */
static int tm_sel = -1;
static u8 tm_cpu[64];
static int tm_cpuN = 0;
static u64 tm_lastSample = 0;
static float g_cpuPct = 0;
static void tmTick(float pct)
{
    g_cpuPct = g_cpuPct * 0.8f + pct * 0.2f;
    if (g_now - tm_lastSample < 250) return;
    tm_lastSample = g_now;
    if (tm_cpuN == 64) { memmove(tm_cpu, tm_cpu + 1, 63); tm_cpuN = 63; }
    tm_cpu[tm_cpuN++] = (u8)(g_cpuPct > 100 ? 100 : g_cpuPct);
}
static void tmDraw(int t, int cx, int cy, int cw, int ch)
{
    (void)ch;
    text(cx + 6, cy + 2, S_UI, K_BLACK, "Applications:");
    int lx = cx + 6, ly = cy + 16, lw = 190, lh = 94;
    sunken(lx, ly, lw, lh, K_WHITE);
    raised(lx + 2, ly + 2, lw - 4 - 52, 14);
    raised(lx + lw - 54, ly + 2, 52, 14);
    text(lx + 6, ly + 3, S_SM, K_BLACK, "Task");
    text(lx + lw - 50, ly + 3, S_SM, K_BLACK, "Status");
    if (tm_sel >= tn) tm_sel = tn - 1;
    for (int i = 0; i < tn && i < 5; i++) {
        int ry = ly + 17 + i * 15, w = taskOrd[i];
        bool sel = i == tm_sel;
        if (sel) fill(lx + 2, ry, lw - 4, 15, K_NAVY);
        drawIcon(WDEF[w].icon, lx + 4, ry - 1, 1);
        char tt[64];
        fitText(tt, sizeof(tt), W[w].title, S_SM + 0.02f, lw - 80);
        text(lx + 22, ry + 1, S_SM + 0.02f, sel ? K_WHITE : K_BLACK, tt);
        text(lx + lw - 50, ry + 1, S_SM + 0.02f, sel ? K_WHITE : K_BLACK, W[w].min ? "Minimized" : "Running");
    }
    if (tn > 5) textf(lx + 6, ly + lh - 14, S_SM, K_SHADOW, "...and %d more", tn - 5);
    button(t, cx + 202, cy + 16, 82, 20, "End Task", S_UI, K_BLACK);
    button(t, cx + 202, cy + 40, 82, 20, "Switch To", S_UI, K_BLACK);
    button(t, cx + 202, cy + 64, 82, 20, "New Task...", S_UI, K_BLACK);
    textf(cx + 204, cy + 92, S_SM, K_BLACK, "Tasks: %d", tn);

    etchedH(cx + 6, cy + 120, cw - 12);
    float lw2 = textW("Performance", S_SM) + 6;
    fill(cx + 10, cy + 114, lw2, 12, K_FACE);
    text(cx + 13, cy + 114, S_SM, K_BLACK, "Performance");
    int gx = cx + 6, gy = cy + 128, gw = 100, gh = 40;
    sunken(gx, gy, gw, gh, K_BLACK);
    for (int k = 1; k < 4; k++) fill(gx + 2, gy + 2 + k * 9, gw - 4, 1, COL(0, 80, 0));
    for (int k = 1; k < 8; k++) fill(gx + 2 + k * 12, gy + 2, 1, gh - 4, COL(0, 80, 0));
    for (int k = 1; k < tm_cpuN && k < 48; k++) {
        int i1 = tm_cpuN - k, i0 = i1 - 1;
        if (i0 < 0) break;
        float x1 = gx + gw - 3 - (k - 1) * 2, x0 = x1 - 2;
        float y1 = gy + gh - 3 - tm_cpu[i1] * (gh - 6) / 100.0f, y0 = gy + gh - 3 - tm_cpu[i0] * (gh - 6) / 100.0f;
        if (x0 < gx + 2) break;
        C2D_DrawLine(x0, y0, COL(0, 255, 0), x1, y1, COL(0, 255, 0), 1, Z);
    }
    u64 up = (g_now - g_bootTime) / 1000;
    u8 chg = 0;
    PTMU_GetBatteryChargeState(&chg);
    textf(cx + 114, cy + 126, S_SM + 0.02f, K_BLACK, "CPU usage: %d%%", (int)g_cpuPct);
    textf(cx + 114, cy + 137, S_SM + 0.02f, K_BLACK, "Free memory: %lu KB", (unsigned long)(osGetMemRegionFree(MEMREGION_APPLICATION) / 1024));
    textf(cx + 114, cy + 148, S_SM + 0.02f, K_BLACK, "Battery: %d%%%s", batteryPct(), chg ? " (charging)" : "");
    textf(cx + 114, cy + 159, S_SM + 0.02f, K_BLACK, "Up time: %llu:%02llu:%02llu", up / 3600, (up / 60) % 60, up % 60);
}
static void tmPress(int t, int lx, int ly)
{
    (void)t;
    for (int i = 0; i < tn && i < 5; i++)
        if (in(lx, ly, 8, 33 + i * 15, 186, 15)) {
            tm_sel = i;
            if (dblTap(W_TASKMGR * 1000 + i)) { W[taskOrd[i]].min = false; bringTop(taskOrd[i]); }
            return;
        }
    if (in(lx, ly, 202, 16, 82, 20) && tm_sel >= 0 && tm_sel < tn) { closeWin(taskOrd[tm_sel]); tm_sel = -1; return; }
    if (in(lx, ly, 202, 40, 82, 20) && tm_sel >= 0 && tm_sel < tn) { int w = taskOrd[tm_sel]; W[w].min = false; bringTop(w); return; }
    if (in(lx, ly, 202, 64, 82, 20)) { g_menuOpen = true; g_menuBot = g_src == SRC_BOT; g_subOpen = true; }
}


/* ------------------------------------------------------------------ app dispatch */
static void appInit(int t)
{
    switch (t) {
    case W_EXPLORER: exLoad(); exSetTitle(); break;
    case W_NOTEPAD: npNew(); break;
    case W_CALC: calcKey("C"); break;
    case W_MINES: minesReset(); mn_flagMode = false; break;
    case W_MYCOMP: mcInit(); break;
    case W_SHUTDOWN: sd_choice = 0; snprintf(W[t].title, sizeof(W[t].title), "Shut Down %s", g_osName); break;
    case W_WELCOME: g_tip = rand() % NTIPS; break;
    case W_ABOUT: snprintf(W[t].title, sizeof(W[t].title), "About %s", g_osName); break;
    case W_BROWSER: snprintf(W[t].title, sizeof(W[t].title), "%s", g_browserName); brInit(); break;
    case W_TASKMGR: tm_sel = -1; break;
    }
}
static void appDraw(int t, int cx, int cy, int cw, int ch)
{
    switch (t) {
    case W_MYCOMP: mcDraw(t, cx, cy, cw, ch); break;
    case W_EXPLORER: exDraw(t, cx, cy, cw, ch); break;
    case W_NOTEPAD: npDraw(t, cx, cy, cw, ch); break;
    case W_CALC: calcDraw(t, cx, cy, cw, ch); break;
    case W_MINES: minesDraw(t, cx, cy, cw, ch); break;
    case W_PAINT: paintDraw(t, cx, cy, cw, ch); break;
    case W_CLOCK: clockDraw(t, cx, cy, cw, ch); break;
    case W_DISPLAY: displayDraw(t, cx, cy, cw, ch); break;
    case W_ABOUT: aboutDraw(t, cx, cy, cw, ch); break;
    case W_RECYCLE: recycleDraw(t, cx, cy, cw, ch); break;
    case W_WELCOME: welcomeDraw(t, cx, cy, cw, ch); break;
    case W_SHUTDOWN: shutdownDraw(t, cx, cy, cw, ch); break;
    case W_MSG: msgDraw(t, cx, cy, cw, ch); break;
    case W_BROWSER: brDraw(t, cx, cy, cw, ch); break;
    case W_TASKMGR: tmDraw(t, cx, cy, cw, ch); break;
    }
}
static void appPress(int t, int lx, int ly)
{
    switch (t) {
    case W_MYCOMP: mcPress(t, lx, ly); break;
    case W_EXPLORER: exPress(t, lx, ly); break;
    case W_NOTEPAD: npPress(t, lx, ly); break;
    case W_CALC: calcPress(t, lx, ly); break;
    case W_MINES: minesPress(t, lx, ly); break;
    case W_PAINT: paintPress(t, lx, ly); break;
    case W_DISPLAY: displayPress(t, lx, ly); break;
    case W_ABOUT: aboutPress(t, lx, ly); break;
    case W_WELCOME: welcomePress(t, lx, ly); break;
    case W_SHUTDOWN: shutdownPress(t, lx, ly); break;
    case W_MSG: msgPress(t, lx, ly); break;
    case W_BROWSER: brPress(t, lx, ly); break;
    case W_TASKMGR: tmPress(t, lx, ly); break;
    }
}
static void appHold(int t, int lx, int ly)
{
    if (t == W_PAINT) paintHold(t, lx, ly);
    else if (t == W_EXPLORER) exHold(t, lx, ly);
    else if (t == W_BROWSER) brHold(t, lx, ly);
}
static void appRelease(int t, int lx, int ly)
{
    if (t == W_MINES) minesRelease(t, lx, ly);
    else if (t == W_BROWSER) brRelease(t, lx, ly);
}

/* ================================================================== SHELL */

/* title bar buttons */
static void titleBtnRect(int t, int which, int *x, int *y)
{
    int cx = W[t].x + W[t].w - 19;
    *y = W[t].y + 5;
    *x = which == 0 ? cx : cx - 16;
}
static void drawWindow(int t, bool active)
{
    Win *w = &W[t];
    winFrame(w->x, w->y, w->w, w->h);
    fill(w->x + 3, w->y + 3, w->w - 6, TITLE_H, active ? K_NAVY : K_SHADOW);
    drawIcon(WDEF[t].icon, w->x + 4, w->y + 3, 1);
    char tt[64];
    int nb = WDEF[t].minimizable ? 2 : 1;
    fitText(tt, sizeof(tt), w->title, S_UI, w->w - 30 - nb * 16);
    textB(w->x + 23, w->y + 3 + (TITLE_H - lineH(S_UI)) / 2, S_UI, active ? K_WHITE : K_FACE, tt);
    for (int b = 0; b < nb; b++) {
        int bx, by;
        titleBtnRect(t, b, &bx, &by);
        bool d = g_ptr.down && g_cap == CAP_TITLEBTN && g_capWin == t && g_capBtn == b && in(g_ptr.x, g_ptr.y, bx, by, 14, 12);
        if (d) pressedB(bx, by, 14, 12); else raised(bx, by, 14, 12);
        if (b == 0) {
            C2D_DrawLine(bx + 4 + d, by + 3 + d, K_BLACK, bx + 10 + d, by + 9 + d, K_BLACK, 1.6f, Z);
            C2D_DrawLine(bx + 10 + d, by + 3 + d, K_BLACK, bx + 4 + d, by + 9 + d, K_BLACK, 1.6f, Z);
        } else fill(bx + 4 + d, by + 8 + d, 6, 2, K_BLACK);
    }
    appDraw(t, CX(t), CY(t), CW(t), CH(t));
}

/* desktop icons (top screen) */
static const struct { int icon; const char *label; int win; } DESKICONS[] = {
    {IC_COMPUTER, "My Computer", W_MYCOMP}, {IC_RECYCLE, "Recycle Bin", W_RECYCLE},
    {IC_BROWSER, g_browserName, W_BROWSER}, {IC_FOLDER, "Explorer", W_EXPLORER},
    {IC_NOTEPAD, "Notepad", W_NOTEPAD},     {IC_PAINT, "Paint", W_PAINT},
    {IC_MINES, "Mines", W_MINES},           {IC_CALC, "Calculator", W_CALC},
    {IC_CLOCK, "Clock", W_CLOCK},           {IC_TASKMGR, "Task Manager", W_TASKMGR},
};
#define NDI ((int)(sizeof(DESKICONS) / sizeof(DESKICONS[0])))
#define DI_W 64
#define DI_H 53
static int g_deskSel = -1;
static void deskIconRect(int i, int *x, int *y) { *x = 2 + (i / 4) * DI_W; *y = 3 + (i % 4) * DI_H; }
/* icon caption, centered on cx and wrapped onto at most two lines */
static void drawIconLabel(const char *label, float cx, float y, float maxw, bool sel)
{
    int st[2], ln[2];
    int n = wrapText(label, S_SM, maxw, st, ln, 2);
    char tmp[48];
    for (int k = 0; k < n; k++) {
        int l = ln[k] > 47 ? 47 : ln[k];
        memcpy(tmp, label + st[k], l);
        tmp[l] = 0;
        float w = textW(tmp, S_SM);
        if (sel) fill(cx - w / 2 - 2, y + k * 10, w + 4, 11, K_NAVY);
        text(cx - w / 2, y + k * 10, S_SM, K_WHITE, tmp);
    }
}

/* start menu (opens on whichever screen its Start button was pressed on) */
enum { A_NONE, A_PROGRAMS, A_DOCS, A_SETTINGS, A_HELP, A_SHUTDOWN, A_OPENWIN };
typedef struct { int icon; const char *label; int action; int win; } MenuItem;
static const MenuItem MAINMENU[] = {
    {IC_PROGRAMS, "Programs", A_PROGRAMS, 0}, {IC_DOCS, "Documents", A_DOCS, 0},
    {IC_SETTINGS, "Settings", A_SETTINGS, 0}, {IC_HELP, "Help", A_HELP, 0},
    {-1, NULL, A_NONE, 0},                    {IC_SHUTDOWN, "Shut Down...", A_SHUTDOWN, 0},
};
static const MenuItem PROGMENU[] = {
    {IC_CALC, "Calculator", A_OPENWIN, W_CALC},        {IC_CLOCK, "Clock", A_OPENWIN, W_CLOCK},
    {IC_FOLDER, "Explorer", A_OPENWIN, W_EXPLORER},    {IC_MINES, "Mines", A_OPENWIN, W_MINES},
    {IC_COMPUTER, "My Computer", A_OPENWIN, W_MYCOMP}, {IC_NOTEPAD, "Notepad", A_OPENWIN, W_NOTEPAD},
    {IC_PAINT, "Paint", A_OPENWIN, W_PAINT},           {IC_TASKMGR, "Task Manager", A_OPENWIN, W_TASKMGR},
    {IC_BROWSER, g_browserName, A_OPENWIN, W_BROWSER}, {IC_LOGO, "Welcome", A_OPENWIN, W_WELCOME},
};
#define NMAIN ((int)(sizeof(MAINMENU) / sizeof(MAINMENU[0])))
#define NPROG ((int)(sizeof(PROGMENU) / sizeof(PROGMENU[0])))
#define MENU_W 132
#define ITEM_H 22
#define SEP_H 8
#define SUB_W 124
#define SUB_H 20
static int menuH(void)
{
    int h = 6;
    for (int i = 0; i < NMAIN; i++) h += MAINMENU[i].label ? ITEM_H : SEP_H;
    return h;
}
static int menuY(void) { return DESK_H - menuH() + 1; }
static int menuItemY(int idx)
{
    int y = menuY() + 3;
    for (int i = 0; i < idx; i++) y += MAINMENU[i].label ? ITEM_H : SEP_H;
    return y;
}
static int subY(void)
{
    int y = menuItemY(0) - 3, h = NPROG * SUB_H + 6;
    if (y + h > DESK_H) y = DESK_H - h;
    return y;
}

static void doMenu(const MenuItem *m)
{
    switch (m->action) {
    case A_PROGRAMS: g_subOpen = !g_subOpen; return;
    case A_DOCS: mkdir(DATA_DIR, 0777); explorerOpen(DATA_DIR "/"); break;
    case A_SETTINGS: openWin(W_DISPLAY); break;
    case A_HELP: openWin(W_WELCOME); break;
    case A_SHUTDOWN: openWin(W_SHUTDOWN); break;
    case A_OPENWIN: openWin(m->win); break;
    }
    g_menuOpen = g_subOpen = false;
}
static bool menuPress(int px, int py)
{
    if (g_subOpen) {
        int sy = subY();
        if (in(px, py, MENU_W - 4, sy, SUB_W, NPROG * SUB_H + 6)) {
            int i = (py - sy - 3) / SUB_H;
            if (i >= 0 && i < NPROG) doMenu(&PROGMENU[i]);
            return true;
        }
    }
    if (in(px, py, 0, menuY(), MENU_W, menuH())) {
        for (int i = 0; i < NMAIN; i++) {
            if (!MAINMENU[i].label) continue;
            int y = menuItemY(i);
            if (in(px, py, 0, y, MENU_W, ITEM_H)) { doMenu(&MAINMENU[i]); return true; }
        }
        return true;
    }
    return false;
}
/* highlight under the top-screen cursor, or under the stylus / A button press */
static bool menuHl(bool bot, int x, int y, int w, int h)
{
    if (!bot && in((int)g_curX, (int)g_curY, x, y, w, h)) return true;
    return g_ptr.down && g_src == (bot ? SRC_BOT : SRC_TOP) && g_cap != CAP_APP && in(g_ptr.x, g_ptr.y, x, y, w, h);
}
static void drawMenu(bool bot)
{
    int my = menuY(), mh = menuH();
    raised(0, my, MENU_W, mh);
    C2D_DrawRectangle(3, my + 3, Z, 20, mh - 6, K_NAVY, K_NAVY, COL(16, 132, 208), COL(16, 132, 208));
    drawIcon(IC_LOGO, 5, my + mh - 22, 1);
    /* vertical "Panes" letters */
    char band[9];
    int nb = 0;
    for (const char *q = g_osName; *q && *q != ' ' && nb < 8; q++) band[nb++] = toupper((unsigned char)*q);
    for (int i = 0; i < nb; i++) {
        char b[2] = {band[i], 0};
        textC(13, my + mh - 30 - (nb - i) * 12, S_UI, K_WHITE, b);
    }
    for (int i = 0; i < NMAIN; i++) {
        int y = menuItemY(i);
        if (!MAINMENU[i].label) { etchedH(26, y + 3, MENU_W - 30); continue; }
        bool hl = (MAINMENU[i].action == A_PROGRAMS && g_subOpen) || menuHl(bot, 24, y, MENU_W - 27, ITEM_H);
        if (hl) fill(24, y, MENU_W - 27, ITEM_H, K_NAVY);
        drawIcon(MAINMENU[i].icon, 28, y + 3, 1);
        text(50, y + (ITEM_H - lineH(S_UI)) / 2, S_UI, hl ? K_WHITE : K_BLACK, MAINMENU[i].label);
        if (MAINMENU[i].action == A_PROGRAMS) {
            u32 c = hl ? K_WHITE : K_BLACK;
            C2D_DrawTriangle(MENU_W - 12, y + 7, c, MENU_W - 12, y + 15, c, MENU_W - 8, y + 11, c, Z);
        }
    }
    if (g_subOpen) {
        int sy = subY(), sx = MENU_W - 4;
        raised(sx, sy, SUB_W, NPROG * SUB_H + 6);
        for (int i = 0; i < NPROG; i++) {
            int y = sy + 3 + i * SUB_H;
            bool hl = menuHl(bot, sx + 3, y, SUB_W - 6, SUB_H);
            if (hl) fill(sx + 3, y, SUB_W - 6, SUB_H, K_NAVY);
            drawIcon(PROGMENU[i].icon, sx + 6, y + 2, 1);
            char lb[48];
            fitText(lb, sizeof(lb), PROGMENU[i].label, S_UI, SUB_W - 32);
            text(sx + 26, y + (SUB_H - lineH(S_UI)) / 2, S_UI, hl ? K_WHITE : K_BLACK, lb);
        }
    }
}

/* taskbar (drawn on both screens; sw = screen width) */
#define START_W 52
#define TRAY_W 64
static void taskBtnGeom(int sw, int *x0, int *bw)
{
    int area = sw - START_W - TRAY_W - 10;
    *x0 = START_W + 5;
    *bw = tn ? (area - (tn - 1) * 2) / tn : 0;
    if (*bw > 96) *bw = 96;
}
static void drawTaskbar(int sw, bool bot)
{
    fill(0, DESK_H, sw, TASK_H, K_FACE);
    fill(0, DESK_H, sw, 1, K_LIGHT);
    fill(0, DESK_H + 1, sw, 1, K_WHITE);
    int by = DESK_H + 3, bh = TASK_H - 5;
    int d = g_menuOpen && g_menuBot == bot;
    if (d) pressedB(2, by, START_W - 2, bh); else raised(2, by, START_W - 2, bh);
    drawIcon(IC_LOGO, 5 + d, by + 2 + d, 1);
    textB(23 + d, by + (bh - lineH(S_UI)) / 2 + d, S_UI, K_BLACK, "Start");
    int x0, bw;
    taskBtnGeom(sw, &x0, &bw);
    int top = topWin();
    for (int i = 0; i < tn; i++) {
        int t = taskOrd[i], x = x0 + i * (bw + 2);
        bool act = (t == top && !W[t].min);
        if (act) {
            pressedB(x, by, bw, bh);
            fill(x + 2, by + 2, bw - 4, bh - 4, K_LIGHT);
        } else raised(x, by, bw, bh);
        drawIcon(WDEF[t].icon, x + 3 + act, by + 2 + act, 1);
        if (bw > 30) {
            char tt[64];
            fitText(tt, sizeof(tt), W[t].title, S_SM, bw - 25);
            text(x + 21 + act, by + (bh - lineH(S_SM)) / 2 + act, S_SM, K_BLACK, tt);
        }
    }
    /* tray */
    int tx = sw - TRAY_W - 2;
    thinSunken(tx, by, TRAY_W, bh);
    u8 lvl = 5, chg = 0;
    PTMU_GetBatteryLevel(&lvl);
    PTMU_GetBatteryChargeState(&chg);
    fill(tx + 4, by + 6, 12, 7, K_BLACK);
    fill(tx + 16, by + 8, 2, 3, K_BLACK);
    fill(tx + 5, by + 7, 10, 5, K_WHITE);
    int bars = lvl > 5 ? 5 : lvl;
    fill(tx + 5, by + 7, bars * 2, 5, lvl <= 1 ? K_RED : chg ? COL(255, 200, 0) : COL(0, 160, 0));
    char ts[16];
    timeStr(ts, sizeof(ts), false);
    textR(tx + TRAY_W - 4, by + (bh - lineH(S_SM)) / 2, S_SM, K_BLACK, ts);
}
static void taskbarPress(int px, int py, int sw, bool bot)
{
    if (in(px, py, 2, DESK_H + 3, START_W - 2, TASK_H - 5)) { g_menuOpen = true; g_menuBot = bot; g_subOpen = false; return; }
    int x0, bw;
    taskBtnGeom(sw, &x0, &bw);
    for (int i = 0; i < tn; i++) {
        int t = taskOrd[i], x = x0 + i * (bw + 2);
        if (in(px, py, x, DESK_H + 3, bw, TASK_H - 5)) {
            if (t == topWin() && !W[t].min) W[t].min = true;
            else { W[t].min = false; bringTop(t); }
            return;
        }
    }
    int tx = sw - TRAY_W - 2;
    if (in(px, py, tx, DESK_H + 3, TRAY_W, TASK_H - 5) && dblTap(-5)) openWin(W_CLOCK);
}

/* ------------------------------------------------------------------ top screen: the desktop */
static void drawDesktop(void)
{
    fill(0, 0, TOP_W, DESK_H, deskColor());
    for (int i = 0; i < NDI; i++) {
        int x, y;
        deskIconRect(i, &x, &y);
        bool sel = i == g_deskSel;
        if (sel) drawIconTint(DESKICONS[i].icon, x + DI_W / 2 - 16, y, 2, K_NAVY, 0.5f);
        else drawIcon(DESKICONS[i].icon, x + DI_W / 2 - 16, y, 2);
        drawIconLabel(DESKICONS[i].label, x + DI_W / 2, y + 33, DI_W - 4, sel);
    }
}
static void drawTop(void)
{
    drawDesktop();
    int modal = topModal(), top = topWin();
    for (int i = 0; i < zn; i++) {
        int t = zord[i];
        if (W[t].min || t == modal) continue;
        drawWindow(t, t == top);
    }
    drawTaskbar(TOP_W, false);
    if (g_menuOpen && !g_menuBot) drawMenu(false);
    if (modal >= 0) {
        /* dither-ish dim, like the old shutdown screen */
        for (int y = 0; y < SCR_H; y += 2) fill(0, y, TOP_W, 1, COLA(0, 0, 0, 110));
        drawWindow(modal, true);
    }
    drawCursor(g_curX, g_curY);
}

/* ------------------------------------------------------------------ bottom screen: touch panel
 * Shows the active program enlarged for the stylus, with a title strip and the taskbar.
 * With no program open it shows a launcher. */
#define BH_H 18
#define BAPP_H (DESK_H - BH_H)
enum { BC_NONE, BC_APP, BC_CLOSE, BC_MIN, BC_UI };
static int g_bcap = BC_NONE, g_bx, g_by, g_launchSel = -1;

static const struct { int icon; const char *label; int win; } LAUNCH[] = {
    {IC_COMPUTER, "My Computer", W_MYCOMP}, {IC_BROWSER, g_browserName, W_BROWSER},
    {IC_FOLDER, "Explorer", W_EXPLORER},    {IC_NOTEPAD, "Notepad", W_NOTEPAD},
    {IC_PAINT, "Paint", W_PAINT},           {IC_MINES, "Mines", W_MINES},
    {IC_CALC, "Calculator", W_CALC},        {IC_CLOCK, "Clock", W_CLOCK},
    {IC_TASKMGR, "Task Manager", W_TASKMGR}, {IC_RECYCLE, "Recycle Bin", W_RECYCLE},
    {IC_SETTINGS, "Display", W_DISPLAY},    {IC_HELP, "Welcome", W_WELCOME},
};
#define NLAUNCH ((int)(sizeof(LAUNCH) / sizeof(LAUNCH[0])))
static void launchRect(int i, int *x, int *y) { *x = (i % 4) * 80; *y = BH_H + (i / 4) * 66; }

static int botFocus(void)
{
    int m = topModal();
    return m >= 0 ? m : topWin();
}
static void botGeom(int t, float *s, float *bx, float *by)
{
    float cw = CW(t), ch = CH(t), sc = BOT_W / cw;
    if (BAPP_H / ch < sc) sc = BAPP_H / ch;
    if (sc > 1.6f) sc = 1.6f;
    *s = sc;
    *bx = floorf((BOT_W - cw * sc) / 2);
    *by = floorf(BH_H + (BAPP_H - ch * sc) / 2);
}
static void botLocal(int t, int tx, int ty, int *lx, int *ly)
{
    float s, bx, by;
    botGeom(t, &s, &bx, &by);
    *lx = (int)floorf((tx - bx) / s);
    *ly = (int)floorf((ty - by) / s);
}
static void hdrBtnRect(int which, int *x, int *y)
{
    *y = 2;
    *x = which == 0 ? BOT_W - 19 : BOT_W - 37;
}
static void drawBottom(void)
{
    int f = botFocus(), modal = topModal();
    fill(0, 0, BOT_W, DESK_H, deskColor());
    if (f >= 0) {
        float s, bx, by;
        botGeom(f, &s, &bx, &by);
        float w = CW(f) * s, h = CH(f) * s;
        winFrame(bx - 3, by - 3, w + 6, h + 6);
        C2D_ViewTranslate(bx, by);
        C2D_ViewScale(s, s);
        C2D_ViewTranslate(-CX(f), -CY(f));
        appDraw(f, CX(f), CY(f), CW(f), CH(f));
        C2D_ViewReset();
        /* title strip */
        fill(0, 0, BOT_W, BH_H, K_NAVY);
        drawIcon(WDEF[f].icon, 2, 1, 1);
        int nb = WDEF[f].minimizable ? 2 : 1;
        char tt[64];
        fitText(tt, sizeof(tt), W[f].title, S_UI, BOT_W - 26 - nb * 18);
        textB(21, (BH_H - lineH(S_UI)) / 2, S_UI, K_WHITE, tt);
        for (int b = 0; b < nb; b++) {
            int x, y;
            hdrBtnRect(b, &x, &y);
            bool d = g_ptr.down && g_src == SRC_BOT && g_bcap == (b == 0 ? BC_CLOSE : BC_MIN) && in(g_bx, g_by, x - 2, 0, 20, BH_H);
            if (d) pressedB(x, y, 16, 14); else raised(x, y, 16, 14);
            if (b == 0) {
                C2D_DrawLine(x + 4 + d, y + 3 + d, K_BLACK, x + 11 + d, y + 10 + d, K_BLACK, 1.6f, Z);
                C2D_DrawLine(x + 11 + d, y + 3 + d, K_BLACK, x + 4 + d, y + 10 + d, K_BLACK, 1.6f, Z);
            } else fill(x + 4 + d, y + 9 + d, 7, 2, K_BLACK);
        }
    } else {
        fill(0, 0, BOT_W, BH_H, K_NAVY);
        drawIcon(IC_LOGO, 2, 1, 1);
        textB(21, (BH_H - lineH(S_UI)) / 2, S_UI, K_WHITE, g_osName);
        textR(BOT_W - 5, (BH_H - lineH(S_SM)) / 2, S_SM, COL(190, 200, 255), "Tap a program to open it");
        for (int i = 0; i < NLAUNCH; i++) {
            int x, y;
            launchRect(i, &x, &y);
            bool d = g_launchSel == i && g_ptr.down && g_src == SRC_BOT && in(g_bx, g_by, x, y, 80, 66);
            if (d) drawIconTint(LAUNCH[i].icon, x + 24, y + 6, 2, K_NAVY, 0.5f);
            else drawIcon(LAUNCH[i].icon, x + 24, y + 6, 2);
            drawIconLabel(LAUNCH[i].label, x + 40, y + 41, 76, d);
        }
    }
    drawTaskbar(BOT_W, true);
    if (g_menuOpen && g_menuBot) drawMenu(true);
    if (modal >= 0)
        for (int y = DESK_H; y < SCR_H; y += 2) fill(0, y, BOT_W, 1, COLA(0, 0, 0, 110));
}

/* ------------------------------------------------------------------ pointer input */
/* top screen: Circle Pad cursor + A */
static void onPress(int px, int py)
{
    g_cap = CAP_OTHER;
    int modal = topModal();
    if (modal >= 0) {
        Win *w = &W[modal];
        if (!in(px, py, w->x, w->y, w->w, w->h)) { sndDing(); return; }
    }
    if (modal < 0 && g_menuOpen) {
        if (!g_menuBot && menuPress(px, py)) return;
        bool here = !g_menuBot;
        g_menuOpen = g_subOpen = false;
        if (here && in(px, py, 2, DESK_H + 3, START_W - 2, TASK_H - 5)) return; /* pressing Start again closes */
    }
    if (modal < 0 && py >= DESK_H) { taskbarPress(px, py, TOP_W, false); return; }
    for (int i = zn - 1; i >= 0; i--) {
        int t = zord[i];
        Win *w = &W[t];
        if (w->min || (modal >= 0 && t != modal)) continue;
        if (!in(px, py, w->x, w->y, w->w, w->h)) continue;
        bringTop(t);
        int nb = WDEF[t].minimizable ? 2 : 1;
        for (int b = 0; b < nb; b++) {
            int bx, by;
            titleBtnRect(t, b, &bx, &by);
            if (in(px, py, bx, by, 14, 12)) { g_cap = CAP_TITLEBTN; g_capWin = t; g_capBtn = b; return; }
        }
        if (py < w->y + 3 + TITLE_H) {
            if (!WDEF[t].modal) { g_cap = CAP_DRAG; g_capWin = t; g_dragDX = px - w->x; g_dragDY = py - w->y; }
            return;
        }
        if (in(px, py, CX(t), CY(t), CW(t), CH(t))) {
            g_cap = CAP_APP;
            g_capWin = t;
            appPress(t, px - CX(t), py - CY(t));
        }
        return;
    }
    /* desktop */
    for (int i = 0; i < NDI; i++) {
        int x, y;
        deskIconRect(i, &x, &y);
        if (in(px, py, x, y, DI_W, DI_H - 2)) {
            g_deskSel = i;
            if (dblTap(-100 - i)) openWin(DESKICONS[i].win);
            return;
        }
    }
    g_deskSel = -1;
}
static void onHold(int px, int py)
{
    if (g_cap == CAP_DRAG && W[g_capWin].open) {
        Win *w = &W[g_capWin];
        w->x = px - g_dragDX;
        w->y = py - g_dragDY;
        if (w->x < 40 - w->w) w->x = 40 - w->w;
        if (w->x > TOP_W - 40) w->x = TOP_W - 40;
        if (w->y < 0) w->y = 0;
        if (w->y > DESK_H - TITLE_H - 4) w->y = DESK_H - TITLE_H - 4;
    } else if (g_cap == CAP_APP && W[g_capWin].open) {
        appHold(g_capWin, px - CX(g_capWin), py - CY(g_capWin));
    }
}
static void onRelease(int px, int py)
{
    if (g_cap == CAP_TITLEBTN && W[g_capWin].open) {
        int bx, by;
        titleBtnRect(g_capWin, g_capBtn, &bx, &by);
        if (in(px, py, bx, by, 14, 12)) {
            if (g_capBtn == 0) closeWin(g_capWin);
            else W[g_capWin].min = true;
        }
    } else if (g_cap == CAP_APP && W[g_capWin].open) {
        appRelease(g_capWin, px - CX(g_capWin), py - CY(g_capWin));
    }
    g_cap = CAP_NONE;
    g_capWin = -1;
}

/* bottom screen: the stylus. Touches on the enlarged program are turned into desktop
 * coordinates of its window, so programs work the same on both screens. */
static void botPress(int tx, int ty)
{
    g_bx = tx;
    g_by = ty;
    g_ptr.x = tx;
    g_ptr.y = ty;
    g_cap = CAP_OTHER;
    g_bcap = BC_UI;
    g_launchSel = -1;
    int modal = topModal(), f = botFocus();
    if (g_menuOpen) {
        if (g_menuBot && modal < 0 && menuPress(tx, ty)) return;
        bool here = g_menuBot;
        g_menuOpen = g_subOpen = false;
        if (here && in(tx, ty, 2, DESK_H + 3, START_W - 2, TASK_H - 5)) return;
    }
    if (ty >= DESK_H) {
        if (modal >= 0) sndDing();
        else taskbarPress(tx, ty, BOT_W, true);
        return;
    }
    if (f < 0) {
        for (int i = 0; i < NLAUNCH; i++) {
            int x, y;
            launchRect(i, &x, &y);
            if (in(tx, ty, x, y, 80, 66)) { g_launchSel = i; return; }
        }
        return;
    }
    if (ty < BH_H) {
        int nb = WDEF[f].minimizable ? 2 : 1;
        for (int b = 0; b < nb; b++) {
            int x, y;
            hdrBtnRect(b, &x, &y);
            if (in(tx, ty, x - 2, 0, 20, BH_H)) { g_bcap = b == 0 ? BC_CLOSE : BC_MIN; g_capWin = f; return; }
        }
        return;
    }
    int lx, ly;
    botLocal(f, tx, ty, &lx, &ly);
    if (!in(lx, ly, 0, 0, CW(f), CH(f))) return;
    g_bcap = BC_APP;
    g_cap = CAP_APP;
    g_capWin = f;
    g_ptr.x = CX(f) + lx;
    g_ptr.y = CY(f) + ly;
    appPress(f, lx, ly);
}
static void botHold(int tx, int ty)
{
    g_bx = tx;
    g_by = ty;
    if (g_bcap == BC_APP && g_capWin >= 0 && W[g_capWin].open) {
        int lx, ly;
        botLocal(g_capWin, tx, ty, &lx, &ly);
        g_ptr.x = CX(g_capWin) + lx;
        g_ptr.y = CY(g_capWin) + ly;
        appHold(g_capWin, lx, ly);
    } else if (g_bcap != BC_APP) {
        g_ptr.x = tx;
        g_ptr.y = ty;
    }
}
static void botRelease(void)
{
    int tx = g_bx, ty = g_by;
    if (g_bcap == BC_APP && g_capWin >= 0 && W[g_capWin].open) {
        int lx, ly;
        botLocal(g_capWin, tx, ty, &lx, &ly);
        appRelease(g_capWin, lx, ly);
    } else if ((g_bcap == BC_CLOSE || g_bcap == BC_MIN) && g_capWin >= 0 && W[g_capWin].open) {
        int x, y;
        hdrBtnRect(g_bcap == BC_CLOSE ? 0 : 1, &x, &y);
        if (in(tx, ty, x - 2, 0, 20, BH_H)) {
            if (g_bcap == BC_CLOSE) closeWin(g_capWin);
            else W[g_capWin].min = true;
        }
    } else if (g_bcap == BC_UI && g_launchSel >= 0) {
        int x, y;
        launchRect(g_launchSel, &x, &y);
        if (in(tx, ty, x, y, 80, 66)) openWin(LAUNCH[g_launchSel].win);
    }
    g_launchSel = -1;
    g_bcap = BC_NONE;
    g_cap = CAP_NONE;
    g_capWin = -1;
}

static void deskInput(void)
{
    /* top-screen cursor */
    circlePosition cp;
    hidCircleRead(&cp);
    float dx = 0, dy = 0;
    if (abs(cp.dx) > 18) dx = cp.dx / 26.0f;
    if (abs(cp.dy) > 18) dy = -cp.dy / 26.0f;
    if (g_kHeld & KEY_DLEFT) dx -= 2;
    if (g_kHeld & KEY_DRIGHT) dx += 2;
    if (g_kHeld & KEY_DUP) dy -= 2;
    if (g_kHeld & KEY_DDOWN) dy += 2;
    g_curX += dx;
    g_curY += dy;
    if (g_curX < 0) g_curX = 0;
    if (g_curY < 0) g_curY = 0;
    if (g_curX > TOP_W - 1) g_curX = TOP_W - 1;
    if (g_curY > SCR_H - 1) g_curY = SCR_H - 1;
    /* hover-open Programs submenu with the cursor */
    if (g_menuOpen && !g_menuBot && in((int)g_curX, (int)g_curY, 0, menuItemY(0), MENU_W, ITEM_H)) g_subOpen = true;

    touchPosition tp;
    hidTouchRead(&tp);
    bool tdown = g_kHeld & KEY_TOUCH, adown = g_kHeld & KEY_A;
    int cx = (int)g_curX, cy = (int)g_curY;
    if (!g_ptr.down) {
        if (tdown) {
            g_src = SRC_BOT;
            g_ptr.down = true;
            botPress(tp.px, tp.py);
        } else if (adown) {
            g_src = SRC_TOP;
            g_ptr.down = true;
            g_ptr.x = cx;
            g_ptr.y = cy;
            onPress(cx, cy);
        }
    } else if (g_src == SRC_BOT) {
        if (tdown) botHold(tp.px, tp.py);
        else { g_ptr.down = false; botRelease(); }
    } else {
        g_ptr.x = cx;
        g_ptr.y = cy;
        if (adown) onHold(cx, cy);
        else { g_ptr.down = false; onRelease(cx, cy); }
    }

    if (g_kDown & KEY_START) {
        if (topModal() < 0) {
            if (g_menuOpen) g_menuOpen = g_subOpen = false;
            else { g_menuOpen = true; g_menuBot = g_src == SRC_BOT; g_subOpen = false; }
        }
    }
    if ((g_kDown & KEY_SELECT) && topModal() < 0) { /* Ctrl+Alt+Del */
        g_menuOpen = g_subOpen = false;
        openWin(W_TASKMGR);
    }
    if (g_kDown & KEY_B) {
        if (g_menuOpen) g_menuOpen = g_subOpen = false;
        else if (W[W_MSG].open) closeWin(W_MSG);
        else if (W[W_SHUTDOWN].open) closeWin(W_SHUTDOWN);
    }
}

/* boot & shutdown screens
 * The BIOS text can be replaced with theme/bios.txt. Tokens: {MEM} (counting memory
 * test), {CPU}, {DATE}, {SD}, {NAME}. Lines after a "--bottom--" line sit at the
 * bottom of the screen. */
static const char *DEFAULT_BIOS[] = {
    "PaneBIOS v4.51PG, A Power-Saving Ally",
    "Copyright (C) 1995-2026, Panes Software, Inc.",
    "",
    "3DS-PANES V1.3 {DATE}",
    "",
    "{CPU}",
    "Memory Test :  {MEM}",
    "",
    "PaneBIOS Plug and Play Extension v1.0A",
    "Copyright (C) 1995, Panes Software, Inc.",
    "  Detecting SD Card .......... {SD}",
    "  Detecting Touch Screen ..... OK",
    "  Detecting Circle Pad ....... OK",
    "  Detecting Wireless ......... OK",
    "",
    "Starting {NAME}...",
    "--bottom--",
    "Press START to skip",
    "{DATE}-ARM11-3DS-PANES95-00",
};
#define BIOS_MAXL 32
static char g_bios[BIOS_MAXL][96];
static int g_biosN = 0, g_biosBottom = -1, g_biosRev[BIOS_MAXL], g_memStart = 0, g_postEnd = 2500;
static Pic g_biosLogo, g_biosBadge, g_bootPic, g_shutPic, g_safePic;

#define MONO_ADV 6.0f
#define MONO_SC  0.33f
#define MONO_LH  11
static void textMono(float x, float y, u32 c, const char *s)
{
    const u8 *p = (const u8 *)s;
    int col = 0;
    char b[8];
    while (*p) {
        u32 cp;
        ssize_t k = decode_utf8(&cp, p);
        if (k <= 0 || k > 4) { p++; continue; }
        if (cp != ' ') {
            memcpy(b, p, k);
            b[k] = 0;
            text(x + col * MONO_ADV + (MONO_ADV - charW(cp, MONO_SC)) / 2, y, MONO_SC, c, b);
        }
        col++;
        p += k;
    }
}
static void biosExpand(char *out, int sz, const char *in, u64 el)
{
    time_t now = time(NULL);
    struct tm *tm = gmtime(&now);
    int o = 0;
    while (*in && o < sz - 1) {
        char rep[64] = "";
        const char *tok = NULL;
        if (!strncmp(in, "{MEM}", 5)) {
            tok = "{MEM}";
            int total = g_new3ds ? 262144 : 131072;
            long long kb = ((long long)el - g_memStart) * total / 1000;
            if (kb > total) kb = total;
            if (kb < 0) kb = 0;
            snprintf(rep, sizeof(rep), "%lldK%s", kb, kb >= total ? " OK" : "");
        } else if (!strncmp(in, "{CPU}", 5)) {
            tok = "{CPU}";
            snprintf(rep, sizeof(rep), "ARM11 MPCore x%d CPU at %s", g_new3ds ? 4 : 2, g_new3ds ? "804MHz" : "268MHz");
        } else if (!strncmp(in, "{DATE}", 6)) {
            tok = "{DATE}";
            snprintf(rep, sizeof(rep), "%02d/%02d/%04d", tm->tm_mon + 1, tm->tm_mday, tm->tm_year + 1900);
        } else if (!strncmp(in, "{SD}", 4)) {
            tok = "{SD}";
            snprintf(rep, sizeof(rep), "%s", mc_total ? "OK" : "None");
        } else if (!strncmp(in, "{NAME}", 6)) {
            tok = "{NAME}";
            snprintf(rep, sizeof(rep), "%s", g_osName);
        }
        if (tok) {
            for (char *r = rep; *r && o < sz - 1; r++) out[o++] = *r;
            in += strlen(tok);
        } else out[o++] = *in++;
    }
    out[o] = 0;
}
static void biosSchedule(void)
{
    int t = 0;
    g_biosBottom = -1;
    for (int i = 0; i < g_biosN; i++) {
        if (!strcmp(g_bios[i], "--bottom--")) { g_biosBottom = i; break; }
        g_biosRev[i] = t;
        t += 120;
        if (strstr(g_bios[i], "{MEM}")) { g_memStart = g_biosRev[i]; t += 1000; }
    }
    g_postEnd = t + 1000;
}
static void drawPost(u64 el)
{
    fill(0, 0, TOP_W, SCR_H, K_BLACK);
    u32 c = COL(200, 200, 200);
    if (g_biosLogo.ok) drawPicFit(&g_biosLogo, 308, 2, 90, 52);
    else drawLogo(350, 8, 40);
    if (g_biosBadge.ok) drawPicFit(&g_biosBadge, 2, 3, 14, 22);
    char line[160];
    int nTop = g_biosBottom >= 0 ? g_biosBottom : g_biosN;
    for (int i = 0; i < nTop; i++) {
        if (el < (u64)g_biosRev[i]) break;
        biosExpand(line, sizeof(line), g_bios[i], el);
        textMono((g_biosBadge.ok && i < 2) ? 20 : 4, 4 + i * MONO_LH, c, line);
    }
    if (g_biosBottom >= 0) {
        int nb = g_biosN - g_biosBottom - 1;
        for (int j = 0; j < nb; j++) {
            biosExpand(line, sizeof(line), g_bios[g_biosBottom + 1 + j], el);
            textMono(4, SCR_H - 3 - (nb - j) * MONO_LH, c, line);
        }
    }
}
static void drawBootBand(u64 el, int h)
{
    int off = (int)(el / 8) % 80;
    for (int x = -80; x < TOP_W; x += 80) {
        int bx = x + off;
        C2D_DrawRectangle(bx, SCR_H - h, Z, 40, h, COL(0, 40, 160), COL(0, 200, 255), COL(0, 40, 160), COL(0, 200, 255));
        C2D_DrawRectangle(bx + 40, SCR_H - h, Z, 40, h, COL(0, 200, 255), COL(0, 40, 160), COL(0, 200, 255), COL(0, 40, 160));
    }
}
/* a four-pane window waving like a flag, trailing little pane fragments */
static u32 shadeCol(u32 c, float f)
{
    int r = (c & 255) * f, g = ((c >> 8) & 255) * f, b = ((c >> 16) & 255) * f;
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (b > 255) b = 255;
    return (c & 0xFF000000u) | r | (g << 8) | (b << 16);
}
typedef struct { float X, Y, W, H, ph; } Wave;
static void wavePt(const Wave *w, float u, float v, float *ox, float *oy)
{
    float hs = 1.0f - 0.16f * u; /* the far edge looks a little smaller */
    *ox = w->X + u * w->W;
    *oy = w->Y + w->H * 0.5f + (v - 0.5f) * w->H * hs + sinf(u * 3.2f + w->ph) * w->H * 0.08f;
}
static void waveQuad(const Wave *w, float u0, float v0, float u1, float v1, u32 top, u32 bot)
{
    const int steps = 8;
    for (int i = 0; i < steps; i++) {
        float ua = u0 + (u1 - u0) * i / steps, ub = u0 + (u1 - u0) * (i + 1) / steps;
        float lit = 0.85f + 0.3f * cosf(((ua + ub) * 0.5f) * 3.2f + w->ph); /* light across the folds */
        u32 ct = shadeCol(top, lit), cb = shadeCol(bot, lit);
        float x00, y00, x10, y10, x01, y01, x11, y11;
        wavePt(w, ua, v0, &x00, &y00);
        wavePt(w, ub, v0, &x10, &y10);
        wavePt(w, ua, v1, &x01, &y01);
        wavePt(w, ub, v1, &x11, &y11);
        C2D_DrawTriangle(x00, y00, ct, x10, y10, ct, x01, y01, cb, Z);
        C2D_DrawTriangle(x10, y10, ct, x11, y11, cb, x01, y01, cb, Z);
    }
}
static void drawWaveLogo(float X, float Y, float W, float H, float ph)
{
    Wave w = {X, Y, W, H, ph};
    /* trail of fragments, shrinking and fading to the left */
    for (int k = 1; k <= 5; k++) {
        float u = -0.13f * k, sz = W * (0.10f - 0.013f * k);
        u8 a = (u8)(255 * (1.0f - k / 6.5f));
        for (int r = 0; r < 4; r++) {
            if (((k * 7 + r * 3) % 5) == 0) continue; /* scattered gaps */
            float v = 0.14f + r * 0.24f, x, y;
            wavePt(&w, u, v, &x, &y);
            u32 c = r < 2 ? COLA(0, 200, 235, a) : COLA(40, 90, 230, a);
            fill(x - sz / 2 - 1, y - sz / 2 - 1, sz + 2, sz + 2, COLA(0, 0, 0, a));
            fill(x - sz / 2, y - sz / 2, sz, sz, c);
        }
    }
    waveQuad(&w, -0.03f, -0.04f, 1.03f, 1.04f, K_BLACK, K_BLACK);
    const float g = 0.035f;
    u32 cyT = COL(70, 235, 255), cyB = COL(0, 150, 210), blT = COL(90, 140, 255), blB = COL(20, 50, 190);
    waveQuad(&w, g, g, 0.5f - g / 2, 0.5f - g / 2, cyT, cyB);
    waveQuad(&w, 0.5f + g / 2, g, 1 - g, 0.5f - g / 2, blT, blB);
    waveQuad(&w, g, 0.5f + g / 2, 0.5f - g / 2, 1 - g, blT, blB);
    waveQuad(&w, 0.5f + g / 2, 0.5f + g / 2, 1 - g, 1 - g, cyT, cyB);
}
static void drawSplash(u64 el)
{
    if (g_bootPic.ok) {
        drawPic(&g_bootPic, 0, 0, TOP_W, SCR_H);
        drawBootBand(el, 6);
        return;
    }
    C2D_DrawRectangle(0, 0, Z, TOP_W, SCR_H, COL(60, 130, 225), COL(60, 130, 225), COL(175, 212, 255), COL(175, 212, 255));
    /* clouds */
    float drift = (el % 20000) / 200.0f;
    static const float CL[][3] = {{40, 40, 26}, {320, 30, 32}, {120, 200, 22}, {360, 170, 28}, {30, 150, 20}, {250, 110, 18}};
    for (int i = 0; i < 6; i++) {
        float x = fmodf(CL[i][0] + drift * (0.5f + i * 0.1f), TOP_W + 80) - 40, y = CL[i][1], r = CL[i][2];
        C2D_DrawEllipseSolid(x - r, y - r * 0.45f, Z, r * 2, r * 0.9f, COLA(255, 255, 255, 190));
        C2D_DrawEllipseSolid(x - r * 0.4f, y - r * 0.8f, Z, r * 1.2f, r * 0.9f, COLA(255, 255, 255, 190));
    }
    drawWaveLogo(158, 18, 112, 98, el / 650.0f);
    float sc = 1.25f;
    while (sc > 0.5f && textW(g_osName, sc) > TOP_W - 40) sc -= 0.05f;
    float tw = textW(g_osName, sc);
    textB(TOP_W / 2 - tw / 2 + 1, 142, sc, COLA(0, 0, 0, 70), g_osName); /* soft shadow */
    textB(TOP_W / 2 - tw / 2, 140, sc, K_BLACK, g_osName);
    textC(TOP_W / 2, 140 + lineH(sc) + 2, 0.45f, COL(0, 0, 80), "for Nintendo 3DS");
    drawBootBand(el, 10);
}

static void loadTheme(void)
{
    char line[128];
    FILE *f = themeOpen("name.txt");
    if (f) {
        if (fgets(line, sizeof(line), f)) {
            line[strcspn(line, "\r\n")] = 0;
            if (line[0]) snprintf(g_osName, sizeof(g_osName), "%s", line);
        }
        fclose(f);
    }
    f = themeOpen("browser.txt");
    if (f) {
        if (fgets(line, sizeof(line), f)) {
            line[strcspn(line, "\r\n")] = 0;
            if (line[0]) snprintf(g_browserName, sizeof(g_browserName), "%s", line);
        }
        fclose(f);
    }
    g_biosN = 0;
    f = themeOpen("bios.txt");
    if (f) {
        while (g_biosN < BIOS_MAXL && fgets(line, sizeof(line), f)) {
            line[strcspn(line, "\r\n")] = 0;
            snprintf(g_bios[g_biosN++], sizeof(g_bios[0]), "%s", line);
        }
        fclose(f);
    }
    if (!g_biosN)
        for (int i = 0; i < (int)(sizeof(DEFAULT_BIOS) / sizeof(DEFAULT_BIOS[0])); i++)
            snprintf(g_bios[g_biosN++], sizeof(g_bios[0]), "%s", DEFAULT_BIOS[i]);
    biosSchedule();

    loadThemePic(&g_biosLogo, "bios_logo");
    loadThemePic(&g_biosBadge, "bios_badge");
    loadThemePic(&g_bootPic, "boot");
    loadThemePic(&g_shutPic, "shutdown");
    loadThemePic(&g_safePic, "safe");
    for (int i = 0; i < IC_COUNT; i++) {
        char nm[64];
        snprintf(nm, sizeof(nm), "icons/%s", ICON_NAMES[i]);
        if (loadThemePic(&g_icoBig[i], nm)) C3D_TexSetFilter(&g_icoBig[i].tex, GPU_NEAREST, GPU_LINEAR);
        snprintf(nm, sizeof(nm), "icons/%s_16", ICON_NAMES[i]);
        if (loadThemePic(&g_icoSmall[i], nm)) C3D_TexSetFilter(&g_icoSmall[i].tex, GPU_NEAREST, GPU_LINEAR);
    }
    if (g_audio) {
        static const char *SN[SF_COUNT] = {"startup", "shutdown", "ding", "tada"};
        for (int i = 0; i < SF_COUNT; i++) {
            char rel[32], path[192];
            snprintf(rel, sizeof(rel), "%s.wav", SN[i]);
            if (themeFind(path, sizeof(path), rel)) loadWav(&g_sndFile[i], path);
        }
        loadBuiltinSnd(SF_STARTUP, startup_bin, startup_bin_size);
        loadBuiltinSnd(SF_SHUTDOWN, shutdown_bin, shutdown_bin_size);
    }
}

/* ------------------------------------------------------------------ main */
int main(void)
{
    gfxInitDefault();
    romfsInit(); /* fails harmlessly when the build has no RomFS */
    C3D_Init(C3D_DEFAULT_CMDBUF_SIZE);
    C2D_Init(20000);
    C2D_Prepare();
    g_top = C2D_CreateScreenTarget(GFX_TOP, GFX_LEFT);
    g_bot = C2D_CreateScreenTarget(GFX_BOTTOM, GFX_LEFT);
    g_tbuf = C2D_TextBufNew(32768);
    fontEnsureMapped();
    g_font = fontGetSystemFont();
    if (fontGetInfo(g_font)->lineFeed > 0) g_lineFeed = fontGetInfo(g_font)->lineFeed;
    ptmuInit();
    APT_CheckNew3DS(&g_new3ds);
    audioInit();
    srand(time(NULL));
    buildIcons();
    buildCursor();
    paintInitTex();
    loadSettings();
    mcInit();
    loadTheme();

    g_now = g_bootTime = osGetTime();
    setState(ST_POST);

    while (aptMainLoop() && !g_quit) {
        hidScanInput();
        g_kDown = hidKeysDown();
        g_kHeld = hidKeysHeld();
        g_now = osGetTime();
        u64 el = g_now - g_stateT;

        switch (g_state) {
        case ST_POST:
            if (el > (u64)g_postEnd || (g_kDown & (KEY_START | KEY_A | KEY_TOUCH))) setState(ST_SPLASH);
            break;
        case ST_SPLASH:
            if (el > 3200 || (g_kDown & (KEY_START | KEY_A | KEY_TOUCH))) {
                setState(ST_DESK);
                sndStartup();
                openWin(W_WELCOME);
            }
            break;
        case ST_DESK:
            deskInput();
            brTick();
            break;
        case ST_SHUTWAIT:
            if (el > 2600) {
                if (g_afterShut == 1) { closeAll(); g_menuOpen = g_subOpen = false; setState(ST_POST); }
                else setState(ST_SAFE);
            }
            break;
        case ST_SAFE:
            if (el > 500 && g_kDown) g_quit = true;
            break;
        }
        if (g_pendingKbd) { g_pendingKbd = false; npKeyboard(); }
        if (g_kbKind != KB_NONE) { int k = g_kbKind; g_kbKind = KB_NONE; brKeyboard(k); }
        if (g_quit) break;
        paintSync();

        C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
        C2D_TextBufClear(g_tbuf);

        C2D_TargetClear(g_top, K_BLACK);
        C2D_SceneBegin(g_top);
        C2D_ViewReset();
        el = g_now - g_stateT;
        switch (g_state) {
        case ST_POST: drawPost(el); break;
        case ST_SPLASH: drawSplash(el); break;
        case ST_DESK: drawTop(); break;
        case ST_SHUTWAIT:
            if (g_shutPic.ok) { drawPic(&g_shutPic, 0, 0, TOP_W, SCR_H); break; }
            drawSplash(el);
            fill(0, 150, TOP_W, 50, COLA(0, 0, 60, 160));
            textC(TOP_W / 2, 166, 0.6f, K_WHITE, "Please wait while your computer shuts down.");
            break;
        case ST_SAFE:
            if (g_safePic.ok) { drawPic(&g_safePic, 0, 0, TOP_W, SCR_H); break; }
            fill(0, 0, TOP_W, SCR_H, K_BLACK);
            textC(TOP_W / 2, 90, 0.75f, COL(255, 140, 0), "It's now safe to turn off");
            textC(TOP_W / 2, 118, 0.75f, COL(255, 140, 0), "your computer.");
            break;
        }

        C2D_TargetClear(g_bot, K_BLACK);
        C2D_SceneBegin(g_bot);
        C2D_ViewReset();
        switch (g_state) {
        case ST_DESK: drawBottom(); break;
        case ST_SPLASH:
            { char b[64]; snprintf(b, sizeof(b), "Starting %s...", g_osName); textC(BOT_W / 2, 110, 0.5f, K_FACE, b); }
            break;
        case ST_SAFE:
            textC(BOT_W / 2, 110, S_UI, K_SHADOW, "Press any button to return to the HOME Menu.");
            break;
        default: break;
        }
        C3D_FrameEnd(0);
        tmTick(C3D_GetProcessingTime() * 100.0f / 16.7f);
    }

    if (g_audio) { ndspChnWaveBufClear(0); ndspExit(); linearFree(g_snd); }
    C3D_TexDelete(&g_paintTex);
    C3D_TexDelete(&g_iconTex);
    C3D_TexDelete(&g_cursorTex);
    ptmuExit();
    romfsExit();
    C2D_TextBufDelete(g_tbuf);
    C2D_Fini();
    C3D_Fini();
    gfxExit();
    return 0;
}
