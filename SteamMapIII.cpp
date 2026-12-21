#define _CRT_SECURE_NO_WARNINGS
// SteamMapIII - full-screen map for GTA III (Steam version only).
// M = open/close map, WASD/arrows or left-drag = move, wheel/Q/E/+/-/PgUp/PgDn = zoom,
// left click/Enter/Space = marker at cursor, right click/Backspace/Delete = remove marker,
// C/Home = centre on player.
//
// Uses only Steam-version addresses from plugin-sdk (DK22Pac). Does nothing on other exes.

#include <windows.h>
#include <stdint.h>
#include <string.h>
#include <math.h>

// ---------------------------------------------------------------- game types
struct CRect  { float left, bottom, right, top; };       // III layout: top < bottom on screen
struct CRGBA  { uint8_t r, g, b, a; };
struct CVector { float x, y, z; };
struct CVector2D { float x, y; };

struct tRadarTrace {
    uint32_t colour, blipType; int32_t entityHandle;
    CVector2D pos2D; CVector pos;
    uint16_t blipIndex; uint8_t bright, inUse;
    float sphereRadius; uint16_t blipSize, blipDisplay, radarSprite;
};
static_assert(sizeof(tRadarTrace) == 0x30, "tRadarTrace size");

// TxdDef is 0x1C bytes: { RwTexDictionary *dict; refCount; char name[20]; }
// The name offset (6 or 8) is detected at runtime.
static const int TXDDEF_SIZE = 0x1C;
struct TxdPool { uint8_t *objects; uint8_t *flags; int size; };
static int g_nameOffset = -1;

#include <stdio.h>
#include <stdarg.h>
static char g_logPath[MAX_PATH];
static void Log(const char *fmt, ...) {
    if (!g_logPath[0]) return;
    FILE *f = fopen(g_logPath, "a");
    if (!f) return;
    va_list ap; va_start(ap, fmt); vfprintf(f, fmt, ap); va_end(ap);
    fputc('\n', f); fclose(f);
}

// ---------------------------------------------------------------- Steam addresses
#define ADDR(a) (a)
static const uintptr_t STEAM_CHECK_ADDR      = 0x5C6FD0;   // plugin-sdk version check
static const uint32_t  STEAM_CHECK_VALUE     = 0x53E58955;

static CVector2D   &vec2DRadarOrigin = *(CVector2D *)0x6399B8;
static int        (&gRadarTxdIds)[64] = *(int (*)[64])0x6399C0;
static tRadarTrace(&ms_RadarTrace)[32] = *(tRadarTrace (*)[32])0x6FD720;
static bool        &m_UserPause      = *(bool *)0x96D074;

typedef void (__cdecl *fnRequestMapSection)(int, int);
typedef void (__cdecl *fnDrawBlips)();
typedef int  (__cdecl *fnSetCoordBlip)(int type, CVector pos, unsigned colour, int display);
typedef void (__cdecl *fnClearBlip)(int);
typedef void (__cdecl *fnChangeBlipScale)(int, int);
typedef void (__thiscall *fnSpriteDraw)(void *sprite, const CRect &, const CRGBA &);
typedef void (__thiscall *fnSpriteDrawUV)(void *sprite, const CRect &, const CRGBA &,
                                          float, float, float, float, float, float, float, float);
typedef void (__cdecl *fnDrawRect)(const CRect &, const CRGBA &);

static const fnRequestMapSection RequestMapSection = (fnRequestMapSection)0x4A60E0;
static const uintptr_t           StreamRadarSectionsXY = 0x4A6180;
static const fnDrawBlips         DrawBlips        = (fnDrawBlips)0x4A4370;
static const fnSetCoordBlip      SetCoordBlip     = (fnSetCoordBlip)0x4A5610;
static const fnClearBlip         ClearBlip        = (fnClearBlip)0x4A57A0;
static const fnChangeBlipScale   ChangeBlipScale  = (fnChangeBlipScale)0x4A5860;
static const fnSpriteDraw        SpriteDraw       = (fnSpriteDraw)0x51EF10;
static const fnSpriteDrawUV      SpriteDrawUV     = (fnSpriteDrawUV)0x51EF50;
static const fnDrawRect          DrawRect         = (fnDrawRect)0x51FB30;
static const fnDrawBlips         DarkelDrawMessages = (fnDrawBlips)0x420920;  // runs after CHud::Draw
static int (&mCurrentSprite)[10] = *(int (*)[10])0x704640;               // pending sprites per bank (fonts)
static bool g_lateHook = false;

static const uintptr_t TEXT_START = 0x401000, TEXT_END = 0x401000 + 0x1F2770;
static const uintptr_t DATA_START = 0x5F7000, DATA_END = 0x96E000;

enum { BLIP_CAR = 1, BLIP_CHAR = 2, BLIP_OBJECT = 3, BLIP_COORD = 4, BLIP_CONTACTPOINT = 5, BLIP_DISPLAY_BLIP_ONLY = 2 };

typedef unsigned (__cdecl *fnGetRadarTraceColour)(unsigned colour, bool bright);
typedef void (__cdecl *fnDrawRadarSprite)(unsigned short sprite, float x, float y, unsigned char alpha);
typedef void (__cdecl *fnDrawRotatingRadarSprite)(void *sprite, float x, float y, float angle, unsigned char alpha);
typedef uint8_t *(__cdecl *fnGetEntity)(int handle);
static const fnGetRadarTraceColour     GetRadarTraceColour     = (fnGetRadarTraceColour)0x4A5C30;
static const fnDrawRadarSprite         DrawRadarSprite         = (fnDrawRadarSprite)0x4A5F70;
static const fnDrawRotatingRadarSprite DrawRotatingRadarSprite = (fnDrawRotatingRadarSprite)0x4A5D90;
static const fnGetEntity GetPed     = (fnGetEntity)0x4A1B20;
static const fnGetEntity GetVehicle = (fnGetEntity)0x4A1B60;
static const fnGetEntity GetObjectE = (fnGetEntity)0x4A1BA0;
static void *const CentreSprite = (void *)0x906560;
static TxdPool **const ms_pPedPool = (TxdPool **)0x902E54;   // same {objects, flags, size} layout
static const int PLAYERPED_SIZE = 0x5F0, PED_TYPE = 0x32C, PED_VEHICLE = 0x310, PED_INVEHICLE = 0x314;

// Visible part of the world. Everything north of the real city (unused land with
// developer names in the radar textures) is covered with sea, except the dam area.
static const float MAP_MIN_X = -1700, MAP_MAX_X = 1700, MAP_MIN_Y = -1800, MAP_MAX_Y = 437.5f;
static const float DAM_MIN_X = -1414, DAM_MAX_X = -867, DAM_MAX_Y = 906;
enum { BLIP_COLOUR_MAGENTA = 5 };

// ---------------------------------------------------------------- state
static bool   g_open = false;
static bool   g_pausedByUs = false;
static float  g_cx = 0, g_cy = 0;      // world point at screen centre
static float  g_zoom = 1.0f;           // 1 = whole map fits screen height
static volatile LONG64 g_lastFrameTick = 0;    // QPC time of last DoMapFrame (watchdog)
static LONG64 g_lastDrawTime = 0, g_lastLateTime = 0;
static LONG64 g_escTime = 0;           // Esc closed the map while we held the pause
struct RsGlobalLite { const char *appName; int maxW, maxH, screenW, screenH, maxFPS, quit; HWND *ps; };
static RsGlobalLite * volatile g_rs = nullptr;
static bool g_poolLogged = false;
static TxdPool ** volatile g_pool = nullptr;
static LARGE_INTEGER g_lastTime, g_freq;
static bool   g_keyPrev[256];

// ---------------------------------------------------------------- helpers
static bool SafeRead(const void *p, void *out, size_t n) {
    __try { memcpy(out, p, n); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

static bool LooksLikeRadarPool(TxdPool *pool, int nameOff) {
    TxdPool p;
    if (!SafeRead(pool, &p, sizeof(p))) return false;
    if (!p.objects || p.size < 64 || p.size > 100000) return false;
    for (int i = 0; i < 64; i += 21) {          // check radar00, radar21, radar42, radar63
        int slot = gRadarTxdIds[i];
        if (slot < 0 || slot >= p.size) return false;
        char name[8];
        if (!SafeRead(p.objects + slot * TXDDEF_SIZE + nameOff, name, 8)) return false;
        char want[8] = { 'r', 'a', 'd', 'a', 'r', char('0' + i / 10), char('0' + i % 10), 0 };
        if (_strnicmp(name, want, 8) != 0) return false;
    }
    return true;
}

static void FindTxdPool() {                 // runs on the scanner thread only
    if (g_pool) return;
    if (gRadarTxdIds[0] <= 0 && gRadarTxdIds[1] <= 0) return;   // radar not initialised yet
    for (uintptr_t a = DATA_START; a < DATA_END; a += 4) {
        TxdPool *cand;
        if (!SafeRead((void *)a, &cand, 4)) { a = (a | 0xFFF) - 3; continue; }
        if ((uintptr_t)cand < 0x10000) continue;
        for (int off = 4; off <= 8; off += 2) {
            if (LooksLikeRadarPool(cand, off)) {
                g_pool = (TxdPool **)a; g_nameOffset = off;
                Log("txd pool found at 0x%08X (name offset %d, size %d)", (unsigned)a, off, cand->size);
                return;
            }
        }
    }
    if (!g_poolLogged) { g_poolLogged = true; Log("txd pool NOT found (radar ids %d %d .. %d)", gRadarTxdIds[0], gRadarTxdIds[1], gRadarTxdIds[63]); }
}

static void *GetRadarTexture(int i) {
    if (!g_pool) return nullptr;
    TxdPool *pool = *g_pool;
    if (!pool) return nullptr;
    int slot = gRadarTxdIds[i];
    if (slot < 0 || slot >= pool->size) return nullptr;
    uint8_t *dict = *(uint8_t **)(pool->objects + slot * TXDDEF_SIZE);
    if (!dict) return nullptr;
    // RwTexDictionary: RwObject(8) + RwLinkList texturesInDict {next, prev}
    uint8_t *head = dict + 8;
    uint8_t *next = nullptr;
    if (!SafeRead(head, &next, 4)) return nullptr;
    if (!next || next == head) return nullptr;
    return next - 8;                                     // RwTexture::lInDictionary is at +8
}

static LONG64 Now() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
static float Ms(LONG64 d) { return (float)d * 1000.0f / (float)g_freq.QuadPart; }

// RsGlobal { appName="GTA3", maxW, maxH, screenWidth, screenHeight, ... , ps -> { HWND window } }
static bool LooksLikeRsGlobal(RsGlobalLite *r) {
    RsGlobalLite v; char name[5];
    if (!SafeRead(r, &v, sizeof(v)) || !v.appName || !SafeRead(v.appName, name, 5)) return false;
    if (memcmp(name, "GTA3", 5) != 0) return false;
    if (v.screenW < 320 || v.screenW > 16384 || v.screenH < 200 || v.screenH > 16384) return false;
    HWND wnd = nullptr; DWORD pid = 0;
    if (!v.ps || !SafeRead(v.ps, &wnd, 4) || !wnd || !IsWindow(wnd)) return false;
    GetWindowThreadProcessId(wnd, &pid);
    return pid == GetCurrentProcessId();
}

static bool g_rsLogged = false;
static void FindRsGlobal() {                // runs on the scanner thread only
    if (g_rs) return;
    for (uintptr_t a = DATA_START; a < DATA_END; a += 4) {
        const char *cand;
        if (!SafeRead((void *)a, &cand, 4)) { a = (a | 0xFFF) - 3; continue; }
        if ((uintptr_t)cand < 0x400000) continue;
        if (LooksLikeRsGlobal((RsGlobalLite *)a)) {
            g_rs = (RsGlobalLite *)a;
            Log("RsGlobal found at 0x%08X (%dx%d)", (unsigned)a, g_rs->screenW, g_rs->screenH);
            return;
        }
    }
    if (!g_rsLogged) { g_rsLogged = true; Log("RsGlobal not found yet, using window size"); }
}

static HWND GameWindow() {
    HWND w = nullptr;
    if (g_rs && g_rs->ps) SafeRead(g_rs->ps, &w, 4);
    return w;
}

static bool GameHasFocus() {
    HWND fg = GetForegroundWindow();
    HWND gw = GameWindow();
    if (gw) return fg == gw;
    DWORD pid = 0;
    if (fg) GetWindowThreadProcessId(fg, &pid);
    return pid == GetCurrentProcessId();
}

static bool GetScreenSize(float &w, float &h) {
    if (g_rs && g_rs->screenW > 0 && g_rs->screenH > 0) {
        w = (float)g_rs->screenW; h = (float)g_rs->screenH;   // game render resolution
        return true;
    }
    HWND fg = GetForegroundWindow();
    RECT rc;
    if (!fg || !GetClientRect(fg, &rc) || rc.right <= 0 || rc.bottom <= 0) return false;
    w = (float)rc.right; h = (float)rc.bottom;
    return true;
}

// Mouse input comes from a low-level hook: the game reads the mouse through DirectInput and
// may keep the Windows cursor still, so movement is taken as (new point - current cursor).
static volatile LONG g_wheel = 0;          // accumulated wheel delta (WHEEL_DELTA = one notch)
static volatile LONG g_mdx = 0, g_mdy = 0; // accumulated movement, pixels
static volatile LONG g_lDown = 0, g_lUp = 0, g_rDown = 0;   // button event counters
static LRESULT CALLBACK MouseLLProc(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION && g_open) {
        const MSLLHOOKSTRUCT *m = (const MSLLHOOKSTRUCT *)lp;
        switch (wp) {
        case WM_MOUSEWHEEL: InterlockedExchangeAdd(&g_wheel, (short)HIWORD(m->mouseData)); break;
        case WM_MOUSEMOVE: {
            POINT cur;
            if (GetCursorPos(&cur)) {
                InterlockedExchangeAdd(&g_mdx, m->pt.x - cur.x);
                InterlockedExchangeAdd(&g_mdy, m->pt.y - cur.y);
            }
            break;
        }
        case WM_LBUTTONDOWN: InterlockedIncrement(&g_lDown); break;
        case WM_LBUTTONUP:   InterlockedIncrement(&g_lUp);   break;
        case WM_RBUTTONDOWN: InterlockedIncrement(&g_rDown); break;
        }
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}

static float g_curX = 0, g_curY = 0;       // our cursor on screen (game pixels)
static bool  g_lHeld = false, g_dragging = false;
static float g_dragDist = 0;
static void ResetMouse() {
    InterlockedExchange(&g_wheel, 0); InterlockedExchange(&g_mdx, 0); InterlockedExchange(&g_mdy, 0);
    InterlockedExchange(&g_lDown, 0); InterlockedExchange(&g_lUp, 0); InterlockedExchange(&g_rDown, 0);
    g_lHeld = g_dragging = false; g_dragDist = 0;
}
static DWORD WINAPI MouseHookThread(LPVOID) {
    HHOOK h = SetWindowsHookExA(WH_MOUSE_LL, MouseLLProc, GetModuleHandleA(nullptr), 0);
    if (!h) { Log("mouse hook failed (%lu)", GetLastError()); return 0; }
    MSG m;
    while (GetMessageA(&m, nullptr, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageA(&m); }
    UnhookWindowsHookEx(h);
    return 0;
}

static bool Down(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }
static bool Pressed(int vk) {
    bool d = Down(vk), was = g_keyPrev[vk];
    g_keyPrev[vk] = d;
    return d && !was;
}

static void Rect(float x1, float y1, float x2, float y2, CRGBA c) {
    CRect r; r.left = x1; r.top = y1; r.right = x2; r.bottom = y2;
    DrawRect(r, c);
}

static CVector2D PlayerPos();

// ---------------------------------------------------------------- map logic
static float MapScale(float H) { return g_zoom * (H / (MAP_MAX_Y - MAP_MIN_Y + 150.0f)); }

static void OpenMap() {
    g_open = true;
    g_escTime = 0;
    ResetMouse();
    float W, H;
    if (GetScreenSize(W, H)) { g_curX = W * 0.5f; g_curY = H * 0.5f; }
    CVector2D pp = PlayerPos();
    g_cx = pp.x; g_cy = pp.y;
    if (g_zoom < 1.0f) g_zoom = 1.0f;
    if (!g_pausedByUs && !m_UserPause) { m_UserPause = true; g_pausedByUs = true; }
    QueryPerformanceCounter(&g_lastTime);
    int loaded = 0;
    for (int i = 0; i < 64; i++) if (GetRadarTexture(i)) loaded++;
    Log("map opened: player %.1f %.1f, %d/64 tiles loaded", pp.x, pp.y, loaded);
}

static void CloseMap(bool restorePause) {
    g_open = false;
    if (restorePause && g_pausedByUs) m_UserPause = false;
    g_pausedByUs = false; g_escTime = 0;
}

// Our marker: a radar-only magenta coord blip of scale 3. Found by that signature, so it
// still works after loading a save or when the game reuses blip slots.
static bool IsOurMarker(const tRadarTrace &t) {
    return t.inUse && t.blipType == BLIP_COORD && t.colour == BLIP_COLOUR_MAGENTA
        && t.blipSize == 3 && t.blipDisplay == BLIP_DISPLAY_BLIP_ONLY;
}

static void RemoveMarker() {
    for (int i = 0; i < 32; i++)
        if (IsOurMarker(ms_RadarTrace[i]))
            ClearBlip(i | (ms_RadarTrace[i].blipIndex << 16));   // blip handle = index | (unique id << 16)
}

static void PlaceMarker(float wx, float wy) {
    RemoveMarker();
    CVector pos = { wx, wy, 0.0f };
    int h = SetCoordBlip(BLIP_COORD, pos, BLIP_COLOUR_MAGENTA, BLIP_DISPLAY_BLIP_ONLY);
    if (h != -1) ChangeBlipScale(h, 3);
}

static void HandleInput(float dt) {
    if (Pressed(VK_ESCAPE)) {                               // game opens its own pause menu
        g_open = false;
        if (g_pausedByUs) g_escTime = Now();                // keep g_pausedByUs: release it later if needed
        return;
    }
    if (Pressed('M')) { CloseMap(true); return; }

    float W, H;
    if (!GetScreenSize(W, H)) return;
    float s = MapScale(H);                                  // pixels per world unit
    auto WorldX = [&](float sx) { return g_cx + (sx - W * 0.5f) / s; };
    auto WorldY = [&](float sy) { return g_cy - (sy - H * 0.5f) / s; };

    // ---- mouse
    LONG dx = InterlockedExchange(&g_mdx, 0), dy = InterlockedExchange(&g_mdy, 0);
    LONG lDown = InterlockedExchange(&g_lDown, 0), lUp = InterlockedExchange(&g_lUp, 0);
    LONG rDown = InterlockedExchange(&g_rDown, 0);
    if (lDown) { g_lHeld = true; g_dragging = false; g_dragDist = 0; }
    if (g_lHeld) {                                          // hold left button and drag = move the map
        g_dragDist += (float)(abs(dx) + abs(dy));
        if (g_dragDist > 6.0f) g_dragging = true;
    }
    {
        // the cursor follows the mouse; while dragging the map moves with it, so the point
        // grabbed on the map stays under the cursor
        float ox = g_curX, oy = g_curY;
        g_curX += dx; g_curY += dy;
        if (g_curX < 0) g_curX = 0; if (g_curX > W - 1) g_curX = W - 1;
        if (g_curY < 0) g_curY = 0; if (g_curY > H - 1) g_curY = H - 1;
        if (g_dragging) {
            g_cx -= (g_curX - ox) / s; g_cy += (g_curY - oy) / s;
        }
    }
    if (lUp && g_lHeld) {
        if (!g_dragging) PlaceMarker(WorldX(g_curX), WorldY(g_curY));   // click = marker under cursor
        g_lHeld = g_dragging = false;
    }
    if (rDown) RemoveMarker();                              // right click = remove marker

    LONG wheel = InterlockedExchange(&g_wheel, 0);
    if (wheel) {                                            // zoom around the cursor
        float wx = WorldX(g_curX), wy = WorldY(g_curY);
        g_zoom *= powf(1.25f, (float)wheel / WHEEL_DELTA);  // one notch = 25%
        if (g_zoom < 0.8f) g_zoom = 0.8f;
        if (g_zoom > 12.0f) g_zoom = 12.0f;
        float ns = MapScale(H);
        g_cx = wx - (g_curX - W * 0.5f) / ns;
        g_cy = wy + (g_curY - H * 0.5f) / ns;
    }

    // ---- keyboard
    float speed = 1500.0f / g_zoom * dt;                    // world units per second
    if (Down('A') || Down(VK_LEFT))  g_cx -= speed;
    if (Down('D') || Down(VK_RIGHT)) g_cx += speed;
    if (Down('W') || Down(VK_UP))    g_cy += speed;
    if (Down('S') || Down(VK_DOWN))  g_cy -= speed;
    float zf = 1.0f + 2.0f * dt;
    if (Down('E') || Down(VK_OEM_PLUS)  || Down(VK_ADD)      || Down(VK_PRIOR)) g_zoom *= zf;
    if (Down('Q') || Down(VK_OEM_MINUS) || Down(VK_SUBTRACT) || Down(VK_NEXT))  g_zoom /= zf;
    if (g_zoom < 0.8f) g_zoom = 0.8f;
    if (g_zoom > 12.0f) g_zoom = 12.0f;
    if (g_cx < MAP_MIN_X) g_cx = MAP_MIN_X; if (g_cx > MAP_MAX_X) g_cx = MAP_MAX_X;
    if (g_cy < MAP_MIN_Y) g_cy = MAP_MIN_Y; if (g_cy > MAP_MAX_Y) g_cy = MAP_MAX_Y;

    if (Pressed(VK_RETURN) | Pressed(VK_SPACE)) PlaceMarker(WorldX(g_curX), WorldY(g_curY));
    if (Pressed(VK_BACK) | Pressed(VK_DELETE))  RemoveMarker();
    if (Pressed('C') | Pressed(VK_HOME)) { CVector2D pp = PlayerPos(); g_cx = pp.x; g_cy = pp.y; }
}

// Player (or player's vehicle) position and heading, read from the ped pool.
static bool GetPlayerInfo(CVector2D &pos, float &heading) {
    __try {
        TxdPool *pool = *ms_pPedPool;
        if (!pool || !pool->objects) return false;
        for (int i = 0; i < pool->size; i++) {
            if (pool->flags[i] & 0x80) continue;                    // empty slot
            uint8_t *ped = pool->objects + i * PLAYERPED_SIZE;
            if (*(int *)(ped + PED_TYPE) != 0) continue;            // PEDTYPE_PLAYER1
            uint8_t *ent = ped;
            uint8_t *veh = *(uint8_t **)(ped + PED_VEHICLE);
            if (*(bool *)(ped + PED_INVEHICLE) && veh) ent = veh;
            const float *m = (const float *)(ent + 4);              // CPlaceable::m_matrix
            heading = atan2f(-m[4], m[5]);                          // forward = m_matrix.up
            pos.x = m[12]; pos.y = m[13];                           // m_matrix.pos
            return true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return false;
}

static CVector2D PlayerPos() {
    CVector2D p; float h;
    if (GetPlayerInfo(p, h)) return p;
    return vec2DRadarOrigin;
}

static void DrawMapOverlay() {
    float W, H;
    if (!GetScreenSize(W, H)) return;
    float s = MapScale(H);                                      // pixels per world unit
    auto SX = [&](float wx) { return W * 0.5f + (wx - g_cx) * s; };
    auto SY = [&](float wy) { return H * 0.5f - (wy - g_cy) * s; };

    const CRGBA sea = CRGBA{ 20, 30, 45, 255 };
    Rect(0, 0, W, H, sea);                              // sea / background

    for (int i = 0; i < 64; i++) {
        int col = i % 8, row = i / 8;
        float wl = -2000.0f + 500.0f * col, wt = 2000.0f - 500.0f * row;
        // snap to whole pixels so neighbouring tiles share exactly the same edge
        float x1 = floorf(SX(wl) + 0.5f), x2 = floorf(SX(wl + 500.0f) + 0.5f);
        float y1 = floorf(SY(wt) + 0.5f), y2 = floorf(SY(wt - 500.0f) + 0.5f);
        if (x2 < 0 || x1 > W || y2 < 0 || y1 > H) continue;
        void *tex = GetRadarTexture(i);
        if (tex) {
            void *sprite[1] = { tex };                   // CSprite2d is just { RwTexture* }
            CRect r; r.left = x1; r.top = y1; r.right = x2; r.bottom = y2;
            const float a = 0.5f / 128.0f, b = 1.0f - a;  // radar tiles are 128x128
            SpriteDrawUV(sprite, r, CRGBA{ 255, 255, 255, 255 }, a, a, b, a, a, b, b, b);
        } else {
            Rect(x1, y1, x2, y2, CRGBA{ 60, 60, 60, 255 });
        }
    }

    // hide the unused northern land
    Rect(SX(-2000), SY(2000), SX(2000), SY(DAM_MAX_Y), sea);
    Rect(SX(-2000), SY(DAM_MAX_Y), SX(DAM_MIN_X), SY(MAP_MAX_Y), sea);
    Rect(SX(DAM_MAX_X), SY(DAM_MAX_Y), SX(2000), SY(MAP_MAX_Y), sea);

    // blips: mission markers, contacts, icons
    for (int i = 0; i < 32; i++) {
        const tRadarTrace &t = ms_RadarTrace[i];
        if (!t.inUse || t.blipDisplay < BLIP_DISPLAY_BLIP_ONLY) continue;
        float wx, wy;
        if (t.blipType == BLIP_COORD || t.blipType == BLIP_CONTACTPOINT) {
            wx = t.pos.x; wy = t.pos.y;
        } else if (t.blipType == BLIP_CAR || t.blipType == BLIP_CHAR || t.blipType == BLIP_OBJECT) {
            uint8_t *e = t.blipType == BLIP_CAR ? GetVehicle(t.entityHandle)
                       : t.blipType == BLIP_CHAR ? GetPed(t.entityHandle) : GetObjectE(t.entityHandle);
            if (!e) continue;
            const float *pos = (const float *)(e + 4 + 0x30);   // CPlaceable::m_matrix.pos
            wx = pos[0]; wy = pos[1];
        } else continue;
        float x = SX(wx), y = SY(wy);
        if (x < -20 || x > W + 20 || y < -20 || y > H + 20) continue;
        bool mine = IsOurMarker(t);
        if (t.radarSprite != 0 && !mine) {
            DrawRadarSprite(t.radarSprite, x, y, 255);           // the game's own icon (contacts, save, shops)
            continue;
        }
        unsigned c = mine ? 0xFF28FFFF : GetRadarTraceColour(t.colour, t.bright != 0);
        float r = (mine ? 9.0f : 6.0f) * (H / 1080.0f + 0.3f);
        Rect(x - r - 2, y - r - 2, x + r + 2, y + r + 2, CRGBA{ 0, 0, 0, 255 });
        Rect(x - r, y - r, x + r, y + r, CRGBA{ uint8_t(c >> 24), uint8_t(c >> 16), uint8_t(c >> 8), 255 });
    }

    // player: the game's radar arrow, rotated to where the player (or car) faces
    {
        CVector2D pp; float heading;
        bool ok = GetPlayerInfo(pp, heading);
        if (!ok) pp = vec2DRadarOrigin;
        float x = SX(pp.x), y = SY(pp.y);
        if (ok)
            DrawRotatingRadarSprite(CentreSprite, x, y, 3.14159265f + heading, 255);
        else {
            Rect(x - 9, y - 9, x + 9, y + 9, CRGBA{ 0, 0, 0, 255 });
            Rect(x - 7, y - 7, x + 7, y + 7, CRGBA{ 255, 255, 255, 255 });
        }
    }

    // cursor (mouse position; Enter/Space and left click put the marker here)
    float cx = g_curX, cy = g_curY;
    Rect(cx - 16, cy - 1.5f, cx - 4, cy + 1.5f, CRGBA{ 255, 255, 255, 230 });
    Rect(cx + 4, cy - 1.5f, cx + 16, cy + 1.5f, CRGBA{ 255, 255, 255, 230 });
    Rect(cx - 1.5f, cy - 16, cx + 1.5f, cy - 4, CRGBA{ 255, 255, 255, 230 });
    Rect(cx - 1.5f, cy + 4, cx + 1.5f, cy + 16, CRGBA{ 255, 255, 255, 230 });
}

// ---------------------------------------------------------------- hooks
static void __cdecl Hook_StreamRadarSections(int, int) {
    // keep every radar tile loaded so the full map is always available
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++)
            RequestMapSection(x, y);
}

static void DoMapFrame(bool hideHudText);

// Both hooks can run in one frame; draw once per frame (calls < 4 ms apart are one frame).
// The late hook (after the whole HUD) is preferred; DrawBlips is the fallback when it is
// missing or has not run for a while.
static void __cdecl Hook_DrawBlips() {
    DrawBlips();
    LONG64 t = Now();
    if (g_lateHook && g_lastLateTime && Ms(t - g_lastLateTime) < 200.0f) return;
    if (g_lastDrawTime && Ms(t - g_lastDrawTime) < 4.0f) return;
    g_lastDrawTime = t;
    DoMapFrame(false);
}

static void __cdecl Hook_DarkelDrawMessages() {
    DarkelDrawMessages();
    LONG64 t = Now();
    g_lastLateTime = t;
    if (g_lastDrawTime && Ms(t - g_lastDrawTime) < 4.0f) return;
    g_lastDrawTime = t;
    DoMapFrame(true);
}

static void DoMapFrame(bool hideHudText) {
    LARGE_INTEGER now; QueryPerformanceCounter(&now);
    g_lastFrameTick = now.QuadPart;
    float dt = (float)(now.QuadPart - g_lastTime.QuadPart) / (float)g_freq.QuadPart;
    g_lastTime = now;

    // Esc closed the map but the pause menu never showed up (HUD still drawing): unpause.
    if (!g_open && g_pausedByUs && g_escTime && Ms(now.QuadPart - g_escTime) > 300.0f) {
        if (m_UserPause) m_UserPause = false;
        g_pausedByUs = false; g_escTime = 0;
    }
    if (dt > 0.1f) dt = 0.1f;
    if (dt < 0.0f) dt = 0.0f;

    if (!GameHasFocus()) {
        for (int i = 0; i < 256; i++) g_keyPrev[i] = false;
        return;
    }

    if (!g_open) {
        if (Pressed('M')) OpenMap();
        else return;
    } else {
        HandleInput(dt);
        if (!g_open) return;
    }
    if (hideHudText)                       // drop clock, wanted stars, money etc. not yet flushed
        for (int i = 0; i < 10; i++) mCurrentSprite[i] = 0;
    DrawMapOverlay();
}

static void WriteMem(uintptr_t addr, const void *data, size_t n) {
    DWORD old;
    VirtualProtect((void *)addr, n, PAGE_EXECUTE_READWRITE, &old);
    memcpy((void *)addr, data, n);
    VirtualProtect((void *)addr, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void *)addr, n);
}

static void InstallHooks() {
    // jmp from StreamRadarSections(int,int) to ours
    uint8_t jmp[5] = { 0xE9 };
    int32_t rel = (int32_t)((uintptr_t)&Hook_StreamRadarSections - (StreamRadarSectionsXY + 5));
    memcpy(jmp + 1, &rel, 4);
    WriteMem(StreamRadarSectionsXY, jmp, 5);

    // redirect every "call CRadar::DrawBlips"
    int patched = 0;
    for (uintptr_t a = TEXT_START; a + 5 <= TEXT_END; a++) {
        if (*(uint8_t *)a != 0xE8) continue;
        int32_t r = *(int32_t *)(a + 1);
        if (a + 5 + r != (uintptr_t)DrawBlips) continue;
        int32_t nr = (int32_t)((uintptr_t)&Hook_DrawBlips - (a + 5));
        WriteMem(a + 1, &nr, 4);
        patched++;
        Log("DrawBlips call patched at 0x%08X", (unsigned)a);
    }
    Log("hooks installed, %d DrawBlips calls patched", patched);

    int late = 0;
    for (uintptr_t a = TEXT_START; a + 5 <= TEXT_END; a++) {
        if (*(uint8_t *)a != 0xE8) continue;
        int32_t r = *(int32_t *)(a + 1);
        if (a + 5 + r != (uintptr_t)DarkelDrawMessages) continue;
        int32_t nr = (int32_t)((uintptr_t)&Hook_DarkelDrawMessages - (a + 5));
        WriteMem(a + 1, &nr, 4);
        late++;
        Log("DrawMessages call patched at 0x%08X", (unsigned)a);
    }
    g_lateHook = (late >= 1);
    if (late > 1) Log("unexpected: %d DrawMessages calls", late);
}

// Finds the game's TXD pool and RsGlobal in the background after startup, so opening
// the map never has to scan memory (that scan took about a second).
static DWORD WINAPI ScannerThread(LPVOID) {
    for (int tries = 0; tries < 600 && (!g_pool || !g_rs); tries++) {   // give up after ~10 min
        Sleep(1000);
        FindTxdPool();
        if (g_pool) FindRsGlobal();      // the game window exists by the time the radar is set up
    }
    if (!g_pool) Log("scanner gave up: txd pool not found");
    return 0;
}

static DWORD WINAPI WatchdogThread(LPVOID) {
    for (;;) {
        Sleep(250);
        LONG64 last = g_lastFrameTick;
        if (!g_pausedByUs || !last) continue;
        if (g_open || g_escTime == 0) {
            if (Ms(Now() - last) > 1500.0f) {             // HUD not drawn for 1.5 s while we hold the pause
                if (g_open) { g_open = false; if (m_UserPause) m_UserPause = false; }
                // after Esc the pause menu owns the pause; it unpauses on exit
                if (g_escTime) g_escTime = 0;
                g_pausedByUs = false;
                Log("watchdog: HUD stopped, map closed");
            }
        }
    }
}

static DWORD WINAPI InitThread(LPVOID) {
    // Steam DRM decrypts the code at startup: wait for it
    for (int i = 0; i < 1200; i++) {
        uint32_t v = 0;
        if (SafeRead((void *)STEAM_CHECK_ADDR, &v, 4) && v == STEAM_CHECK_VALUE) {
            InstallHooks();
            return 0;
        }
        Sleep(50);
    }
    return 0;   // not the Steam exe: stay inactive
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(inst);
        GetModuleFileNameA(inst, g_logPath, MAX_PATH);
        char *dot = strrchr(g_logPath, '.');
        if (dot) strcpy(dot, ".log"); else g_logPath[0] = 0;
        if (g_logPath[0]) { FILE *f = fopen(g_logPath, "w"); if (f) fclose(f); }
        Log("SteamMapIII loaded");
        QueryPerformanceFrequency(&g_freq);
        QueryPerformanceCounter(&g_lastTime);
        CreateThread(nullptr, 0, WatchdogThread, nullptr, 0, nullptr);
        CreateThread(nullptr, 0, ScannerThread, nullptr, 0, nullptr);
        CreateThread(nullptr, 0, MouseHookThread, nullptr, 0, nullptr);
        uint32_t v = 0;
        if (SafeRead((void *)STEAM_CHECK_ADDR, &v, 4) && v == STEAM_CHECK_VALUE)
            InstallHooks();
        else
            CreateThread(nullptr, 0, InitThread, nullptr, 0, nullptr);
    }
    return TRUE;
}
