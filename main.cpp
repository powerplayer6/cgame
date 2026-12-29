// Spiral Staircase Platformer - PC version (Win32, software renderer)
//
// Build (MinGW):  g++ -O2 -std=c++17 main.cpp -o spiral.exe -mwindows -static -lgdi32 -lwinmm -lxinput9_1_0
// Build (MSVC):   cl /O2 /EHsc main.cpp
//
// Controls
//   W A S D            move / strafe
//   Space              jump
//   Left drag          orbit camera
//   Right drag         orbit camera and turn player
//   Q / E              turn camera and player
//   Mouse wheel        zoom
//   F                  stress test: spawn 50 bouncing cubes (max 1000)
//   C                  stress test: remove them all
//   V                  stress test: cycle cube shadows / collisions on and off
//   R                  respawn (resets coins once you have them all)
//   T                  toggle 60 FPS cap
//   K                  next player skin
//
// XInput controller
//   Left stick         move (the cube snaps to face the camera direction)
//   Right stick        orbit and tilt the camera
//   LB / RB            turn camera and cube left / right
//   D-pad up / down    zoom in / out
//   A                  jump
//   Y / X              spawn / clear stress cubes
//   B                  cycle cube shadows / collisions
//   Start              respawn
//   Back               toggle 60 FPS cap (acts when released)
//   Back + A           next player skin

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <mmsystem.h>
#include <xinput.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
#include <algorithm>
#include <initializer_list>

#ifdef _MSC_VER
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "xinput9_1_0.lib")
#endif

static const int SCREEN_WIDTH  = 800;
static const int SCREEN_HEIGHT = 600;
static const float SCREEN_CX = SCREEN_WIDTH / 2.0f;
static const float SCREEN_CY = SCREEN_HEIGHT / 2.0f;
static const float FOCAL = 450.0f;
static const float NEAR_Z = 0.1f;

#define RGB8(r, g, b) (0xFF000000u | ((uint32_t)(r) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(b))
static const uint32_t HAZE = RGB8(0xC8, 0xE1, 0xF0);
static const uint32_t SKY_TOP = RGB8(0x3A, 0x7B, 0xD5);

struct float3 { float x, y, z; };

// -----------------------------------------------------------------------------
// Textures (.tex files made by png2tex.py)
// -----------------------------------------------------------------------------
struct Texture { int w, h; uint32_t* pixels; };
static Texture g_FaceTexture  = { 0, 0, nullptr }; // face.tex
static Texture g_Face2Texture = { 0, 0, nullptr }; // face2.tex

// Player skins, in the order K cycles through them
struct Skin { uint32_t color; const Texture* face; const char* file; }; // color 0 = per-face colors
static const Skin g_Skins[] = {
    { 0,                       nullptr,         nullptr     }, // default
    { RGB8(0xE7, 0x72, 0xA6), &g_FaceTexture,  "FACE.TEX"  },
    { RGB8(0xC6, 0xCD, 0xD0), &g_Face2Texture, "FACE2.TEX" }
};
static const int SKIN_COUNT = (int)(sizeof(g_Skins) / sizeof(g_Skins[0]));
static int g_Skin = 0;

// name is relative to the folder containing the .exe, not the current directory
static bool LoadTexture(const char* name, Texture& tex) {
    char path[MAX_PATH * 2];
    DWORD len = GetModuleFileNameA(NULL, path, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return false;
    char* slash = strrchr(path, '\\');
    if (!slash) return false;
    snprintf(slash + 1, sizeof(path) - (slash + 1 - path), "%s", name);

    FILE* f = fopen(path, "rb");
    if (!f) return false;

    uint8_t header[16];
    bool ok = fread(header, 1, sizeof(header), f) == sizeof(header) && memcmp(header, "TEX1", 4) == 0;
    int w = ok ? header[4] | (header[5] << 8) : 0;
    int h = ok ? header[6] | (header[7] << 8) : 0;
    int format = ok ? header[8] | (header[9] << 8) : -1;
    ok = ok && format == 0 && w > 0 && h > 0 && w <= 512 && h <= 512 &&
         (w & (w - 1)) == 0 && (h & (h - 1)) == 0;

    uint32_t* pixels = ok ? (uint32_t*)malloc(w * h * sizeof(uint32_t)) : nullptr;
    ok = pixels != nullptr;
    for (int i = 0; ok && i < w * h; ++i) {
        uint8_t raw[2];
        if (fread(raw, 1, 2, f) != 2) { ok = false; break; }
        int c = raw[0] | (raw[1] << 8);
        int r = c & 31, g = (c >> 5) & 63, b = (c >> 11) & 31; // red is in the low bits
        pixels[i] = RGB8((r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2));
    }
    fclose(f);

    if (!ok) { free(pixels); return false; }
    tex = { w, h, pixels };
    return true;
}

static uint32_t g_Pixels[SCREEN_WIDTH * SCREEN_HEIGHT];
static float    g_Depth[SCREEN_WIDTH * SCREEN_HEIGHT];   // 1/z, larger = closer
static uint8_t  g_Stencil[SCREEN_WIDTH * SCREEN_HEIGHT]; // 0 none, 1 ground, 2 shadowed

// -----------------------------------------------------------------------------
// Geometry
// -----------------------------------------------------------------------------
static const float3 g_CubeVertices[8] = {
    {-0.5f, -0.5f, -0.5f}, { 0.5f, -0.5f, -0.5f}, { 0.5f,  0.5f, -0.5f}, {-0.5f,  0.5f, -0.5f},
    {-0.5f, -0.5f,  0.5f}, { 0.5f, -0.5f,  0.5f}, { 0.5f,  0.5f,  0.5f}, {-0.5f,  0.5f,  0.5f}
};

struct Face { int v[4]; float3 normal; uint32_t color; };
static const Face g_CubeFaces[6] = {
    { {0, 1, 2, 3}, { 0.0f,  0.0f, -1.0f}, RGB8(0xE7, 0x4C, 0x3C) }, // Back
    { {5, 4, 7, 6}, { 0.0f,  0.0f,  1.0f}, RGB8(0x2E, 0xCC, 0x71) }, // Front
    { {4, 0, 3, 7}, {-1.0f,  0.0f,  0.0f}, RGB8(0x34, 0x98, 0xDB) }, // Left
    { {1, 5, 6, 2}, { 1.0f,  0.0f,  0.0f}, RGB8(0xF1, 0xC4, 0x0F) }, // Right
    { {4, 5, 1, 0}, { 0.0f, -1.0f,  0.0f}, RGB8(0x9B, 0x59, 0xB6) }, // Bottom
    { {3, 2, 6, 7}, { 0.0f,  1.0f,  0.0f}, RGB8(0xE6, 0x7E, 0x22) }  // Top
};

struct Platform { float3 pos, scale; uint32_t color; };
static const int TOTAL_STEPS = 18;
static Platform g_Platforms[TOTAL_STEPS];

// -----------------------------------------------------------------------------
// Game state
// -----------------------------------------------------------------------------
static const float3 SPAWN = { 3.5f, 0.5f, -2.5f };
static float3 g_PlayerPos = SPAWN;
static float g_PlayerYaw = 0.0f;
static float g_PlayerVelY = 0.0f;
static bool g_IsGrounded = true;

static float3 g_LightPos = { 4.0f, 13.0f, 0.0f };
static float g_LightAngle = 0.0f;

static float g_CamYaw = 0.0f;
static float g_CamPitch = 0.35f;
static float g_CamDistance = 8.0f;

static bool g_Running = true;
static bool g_CapFPS = true;
static bool g_DragLeft = false, g_DragRight = false;
static POINT g_LastMouse = { 0, 0 };

static const float MOVE_SPEED = 4.5f;
static const float JUMP_FORCE = 7.0f;
static const float GRAVITY = -18.0f;
static const float TURN_SPEED = 2.2f;
static const float MOUSE_SENSITIVITY = 0.005f;

struct Squash { float h, v; };
static Squash g_PlayerSquash = { 1.0f, 0.0f };

static const int COIN_COUNT = 10;
struct Coin { float3 pos; bool taken; };
static Coin g_Coins[COIN_COUNT];
static int g_CoinsTaken = 0;
static float g_CoinSpin = 0.0f;

static const int MAX_STRESS = 1000;
static const int STRESS_STEP = 50;
static const float STRESS_HALF = 0.25f;
struct Bouncer { float3 pos, vel; Squash squash; uint32_t color; };
static Bouncer g_Bouncers[MAX_STRESS];
static int g_BouncerCount = 0;
static bool g_BouncerShadows = true;
static bool g_Collisions = true;
static double g_PhysicsSum = 0.0; // ms spent on cube physics, for the HUD

static float Clamp(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
static float Random(float lo, float hi) { return lo + (hi - lo) * (rand() / (float)RAND_MAX); }

// -----------------------------------------------------------------------------
// HUD font (5x7)
// -----------------------------------------------------------------------------
static uint8_t g_Font[128][7];

static void SetChar(char c, std::initializer_list<uint8_t> rows) {
    int i = 0;
    for (uint8_t r : rows) if (i < 7) g_Font[(int)c][i++] = r;
}

static void InitFont() {
    SetChar('0', { 0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E });
    SetChar('1', { 0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E });
    SetChar('2', { 0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F });
    SetChar('3', { 0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E });
    SetChar('4', { 0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02 });
    SetChar('5', { 0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E });
    SetChar('6', { 0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E });
    SetChar('7', { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08 });
    SetChar('8', { 0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E });
    SetChar('9', { 0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C });
    SetChar('A', { 0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 });
    SetChar('B', { 0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E });
    SetChar('C', { 0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E });
    SetChar('D', { 0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C });
    SetChar('E', { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F });
    SetChar('F', { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10 });
    SetChar('G', { 0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F });
    SetChar('H', { 0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 });
    SetChar('I', { 0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E });
    SetChar('L', { 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F });
    SetChar('M', { 0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11 });
    SetChar('N', { 0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11 });
    SetChar('O', { 0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E });
    SetChar('P', { 0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10 });
    SetChar('R', { 0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11 });
    SetChar('S', { 0x0E, 0x11, 0x10, 0x0E, 0x01, 0x11, 0x0E });
    SetChar('T', { 0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04 });
    SetChar('U', { 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E });
    SetChar('V', { 0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04 });
    SetChar('W', { 0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A });
    SetChar(':', { 0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00 });
    SetChar('[', { 0x0E, 0x08, 0x08, 0x08, 0x08, 0x08, 0x0E });
    SetChar(']', { 0x0E, 0x02, 0x02, 0x02, 0x02, 0x02, 0x0E });
    SetChar('/', { 0x01, 0x01, 0x02, 0x04, 0x08, 0x10, 0x10 });
    SetChar('+', { 0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00 });
    SetChar('-', { 0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00 });
    SetChar('.', { 0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C });
    SetChar('Y', { 0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04 });
    SetChar('X', { 0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11 });
    SetChar('K', { 0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11 });
    SetChar('!', { 0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x04 });
}

static void DrawText(int x, int y, const char* text, uint32_t color) {
    const int scale = 2;
    for (; *text; ++text, x += 6 * scale) {
        for (int row = 0; row < 7; ++row) {
            for (int col = 0; col < 5; ++col) {
                if (!(g_Font[*text & 127][row] & (1 << (4 - col)))) continue;
                for (int sy = 0; sy < scale; ++sy)
                    for (int sx = 0; sx < scale; ++sx) {
                        int px = x + col * scale + sx, py = y + row * scale + sy;
                        if (px >= 0 && px < SCREEN_WIDTH && py >= 0 && py < SCREEN_HEIGHT)
                            g_Pixels[py * SCREEN_WIDTH + px] = color;
                    }
            }
        }
    }
}

// -----------------------------------------------------------------------------
// Renderer
// -----------------------------------------------------------------------------
struct Camera { float3 pos; float sY, cY, sP, cP; };
static Camera g_Camera;
static float g_FogStart = 13.0f, g_FogEnd = 34.0f;

static float3 ToCamera(const float3& p) {
    float x = p.x - g_Camera.pos.x, y = p.y - g_Camera.pos.y, z = p.z - g_Camera.pos.z;
    float x1 = x * g_Camera.cY - z * g_Camera.sY;
    float z1 = x * g_Camera.sY + z * g_Camera.cY;
    return { x1, y * g_Camera.cP - z1 * g_Camera.sP, y * g_Camera.sP + z1 * g_Camera.cP };
}

// t: 0..256
static inline uint32_t Mix(uint32_t a, uint32_t b, uint32_t t) {
    uint32_t rb = (((a & 0xFF00FF) * (256 - t) + (b & 0xFF00FF) * t) >> 8) & 0xFF00FF;
    uint32_t g  = (((a & 0x00FF00) * (256 - t) + (b & 0x00FF00) * t) >> 8) & 0x00FF00;
    return 0xFF000000u | rb | g;
}

static const Texture* g_BoundTexture = nullptr;

enum FillMode { FILL_SOLID, FILL_GROUND, FILL_SHADOW, FILL_TEXTURED };
struct Point2 { float x, y, iz, uz, vz; }; // uz, vz = u/z, v/z

template <FillMode MODE>
static void FillTriangle(Point2 a, Point2 b, Point2 c, uint32_t color) {
    float area = (c.x - a.x) * (b.y - a.y) - (c.y - a.y) * (b.x - a.x);
    if (area == 0.0f) return;
    if (area < 0.0f) { std::swap(b, c); area = -area; }

    int minX = (int)Clamp(floorf(std::min({ a.x, b.x, c.x })), 0.0f, (float)SCREEN_WIDTH);
    int maxX = (int)Clamp(ceilf(std::max({ a.x, b.x, c.x })), -1.0f, (float)SCREEN_WIDTH - 1);
    int minY = (int)Clamp(floorf(std::min({ a.y, b.y, c.y })), 0.0f, (float)SCREEN_HEIGHT);
    int maxY = (int)Clamp(ceilf(std::max({ a.y, b.y, c.y })), -1.0f, (float)SCREEN_HEIGHT - 1);
    if (minX > maxX || minY > maxY) return;

    // edge functions, stepped incrementally across the bounding box
    float px = minX + 0.5f, py = minY + 0.5f;
    float w0Row = (px - b.x) * (c.y - b.y) - (py - b.y) * (c.x - b.x);
    float w1Row = (px - c.x) * (a.y - c.y) - (py - c.y) * (a.x - c.x);
    float w2Row = (px - a.x) * (b.y - a.y) - (py - a.y) * (b.x - a.x);
    const float dx0 = c.y - b.y, dx1 = a.y - c.y, dx2 = b.y - a.y;
    const float dy0 = b.x - c.x, dy1 = c.x - a.x, dy2 = a.x - b.x;
    const float invArea = 1.0f / area;
    const float fogScale = 256.0f / (g_FogEnd - g_FogStart);

    for (int y = minY; y <= maxY; ++y, w0Row += dy0, w1Row += dy1, w2Row += dy2) {
        float w0 = w0Row, w1 = w1Row, w2 = w2Row;
        int i = y * SCREEN_WIDTH + minX;
        for (int x = minX; x <= maxX; ++x, ++i, w0 += dx0, w1 += dx1, w2 += dx2) {
            if (w0 < 0 || w1 < 0 || w2 < 0) continue;

            if (MODE == FILL_SHADOW) {
                if (g_Stencil[i] != 1) continue; // ground only, darkened once
                g_Stencil[i] = 2;
                g_Pixels[i] = Mix(g_Pixels[i], 0, 140);
                continue;
            }

            // 1/z is linear in screen space, so this is perspective correct
            float iz = (w0 * a.iz + w1 * b.iz + w2 * c.iz) * invArea;
            if (iz <= g_Depth[i]) continue;
            g_Depth[i] = iz;

            uint32_t src = color;
            if (MODE == FILL_TEXTURED) {
                // perspective-correct, nearest-pixel sampling
                float u = (w0 * a.uz + w1 * b.uz + w2 * c.uz) * invArea / iz;
                float v = (w0 * a.vz + w1 * b.vz + w2 * c.vz) * invArea / iz;
                int tx = (int)Clamp(u * g_BoundTexture->w, 0.0f, (float)(g_BoundTexture->w - 1));
                int ty = (int)Clamp(v * g_BoundTexture->h, 0.0f, (float)(g_BoundTexture->h - 1));
                uint32_t texel = g_BoundTexture->pixels[ty * g_BoundTexture->w + tx];
                uint32_t light = (color & 0xFF) + 1; // color is a gray light level here
                src = 0xFF000000u | ((((texel & 0xFF00FF) * light) >> 8) & 0xFF00FF)
                                  | ((((texel & 0x00FF00) * light) >> 8) & 0x00FF00);
            }

            float fog = (1.0f / iz - g_FogStart) * fogScale;
            g_Pixels[i] = fog <= 0.0f ? src : Mix(src, HAZE, fog >= 256.0f ? 256 : (uint32_t)fog);
            if (MODE == FILL_GROUND) g_Stencil[i] = 1;
        }
    }
}

// Clips a convex polygon (camera space, up to 8 corners) to the near plane and fills it.
template <FillMode MODE>
static void DrawPolygon(const float3* in, int n, uint32_t color, const float (*uv)[2] = nullptr) {
    Point2 p[12];
    int count = 0;
    for (int i = 0; i < n; ++i) {
        const float3& cur = in[i];
        const float3& prev = in[(i + n - 1) % n];
        const int j = (i + n - 1) % n;
        const float cu = uv ? uv[i][0] : 0.0f, cv = uv ? uv[i][1] : 0.0f;
        const float pu = uv ? uv[j][0] : 0.0f, pv = uv ? uv[j][1] : 0.0f;
        bool curIn = cur.z >= NEAR_Z, prevIn = prev.z >= NEAR_Z;
        auto project = [&](float x, float y, float z, float u, float v) {
            float iz = 1.0f / z;
            p[count++] = { x * FOCAL * iz + SCREEN_CX, -y * FOCAL * iz + SCREEN_CY, iz, u * iz, v * iz };
        };
        if (curIn != prevIn) {
            float t = (NEAR_Z - prev.z) / (cur.z - prev.z);
            project(prev.x + t * (cur.x - prev.x), prev.y + t * (cur.y - prev.y), NEAR_Z,
                    pu + t * (cu - pu), pv + t * (cv - pv));
        }
        if (curIn) project(cur.x, cur.y, cur.z, cu, cv);
    }
    for (int i = 1; i + 1 < count; ++i) FillTriangle<MODE>(p[0], p[i], p[i + 1], color);
}

static void DrawSky() {
    float horizon = SCREEN_CY - FOCAL * tanf(g_CamPitch);
    for (int y = 0; y < SCREEN_HEIGHT; ++y) {
        float t = Clamp((y - (horizon - 330.0f)) / 330.0f, 0.0f, 1.0f);
        std::fill_n(g_Pixels + y * SCREEN_WIDTH, SCREEN_WIDTH, Mix(SKY_TOP, HAZE, (uint32_t)(t * 256)));
    }
    std::fill_n(g_Depth, SCREEN_WIDTH * SCREEN_HEIGHT, 0.0f);
    std::fill_n(g_Stencil, SCREEN_WIDTH * SCREEN_HEIGHT, (uint8_t)0);
}

static void DrawGround() {
    static float3 cam[33][33];
    for (int z = 0; z <= 32; ++z)
        for (int x = 0; x <= 32; ++x)
            cam[z][x] = ToCamera({ x - 16.0f, 0.0f, z - 16.0f });

    for (int z = 0; z < 32; ++z)
        for (int x = 0; x < 32; ++x) {
            float3 q[4] = { cam[z][x], cam[z][x + 1], cam[z + 1][x + 1], cam[z + 1][x] };
            uint32_t color = ((x + z) % 2 == 0) ? RGB8(0x27, 0xAE, 0x60) : RGB8(0x2E, 0xCC, 0x71);
            DrawPolygon<FILL_GROUND>(q, 4, color);
        }
}

static float3 ToWorld(float3 v, float3 pos, float s, float c, float3 scale) {
    v.x *= scale.x; v.y *= scale.y; v.z *= scale.z;
    return { v.x * c - v.z * s + pos.x, v.y + pos.y, v.x * s + v.z * c + pos.z };
}

static uint32_t Shade(uint32_t color, float k) {
    return RGB8((int)(((color >> 16) & 0xFF) * k), (int)(((color >> 8) & 0xFF) * k),
                (int)((color & 0xFF) * k));
}

// color == 0 uses the per-face colors. lit == false draws flat color.
// face, if given and loaded, is drawn on the front side.
static void DrawCube(float3 pos, float yaw, float3 scale, uint32_t color, bool lit,
                     const Texture* face = nullptr) {
    float s = sinf(yaw), c = cosf(yaw);
    float3 cam[8];
    for (int i = 0; i < 8; ++i) cam[i] = ToCamera(ToWorld(g_CubeVertices[i], pos, s, c, scale));

    for (int i = 0; i < 6; ++i) {
        const Face& f = g_CubeFaces[i];
        float3 n = { f.normal.x * c - f.normal.z * s, f.normal.y, f.normal.x * s + f.normal.z * c };
        float3 center = { pos.x + n.x * 0.5f * scale.x, pos.y + n.y * 0.5f * scale.y,
                          pos.z + n.z * 0.5f * scale.z };
        // skip faces turned away from the camera
        if (n.x * (g_Camera.pos.x - center.x) + n.y * (g_Camera.pos.y - center.y) +
            n.z * (g_Camera.pos.z - center.z) <= 0.0f) continue;

        uint32_t col = color ? color : f.color;
        const bool textured = face && face->pixels && i == 1; // 1 = front (+Z)
        if (textured) col = RGB8(255, 255, 255); // don't tint the picture pink
        if (lit) {
            float3 d = { g_LightPos.x - center.x, g_LightPos.y - center.y, g_LightPos.z - center.z };
            float len = sqrtf(d.x * d.x + d.y * d.y + d.z * d.z);
            float dot = len > 0.0001f ? (n.x * d.x + n.y * d.y + n.z * d.z) / len : 0.0f;
            col = Shade(col, Clamp(dot, 0.35f, 1.0f));
        }
        float3 q[4] = { cam[f.v[0]], cam[f.v[1]], cam[f.v[2]], cam[f.v[3]] };
        if (textured) {
            // texture corners matching the front face's vertex order
            static const float uv[4][2] = { {0, 1}, {1, 1}, {1, 0}, {0, 0} };
            g_BoundTexture = face;
            DrawPolygon<FILL_TEXTURED>(q, 4, col, uv);
        } else {
            DrawPolygon<FILL_SOLID>(q, 4, col);
        }
    }
}

static float Cross(const float3& o, const float3& a, const float3& b) {
    return (a.x - o.x) * (b.z - o.z) - (a.z - o.z) * (b.x - o.x);
}

// Project a box's corners from the light onto the ground and fill their convex hull.
static void DrawShadow(float3 pos, float yaw, float3 scale) {
    float s = sinf(yaw), c = cosf(yaw);
    float3 pts[8];
    for (int i = 0; i < 8; ++i) {
        float3 p = ToWorld(g_CubeVertices[i], pos, s, c, scale);
        if (p.y >= g_LightPos.y - 0.5f) return;
        float t = g_LightPos.y / (g_LightPos.y - std::max(p.y, 0.0f));
        pts[i] = { g_LightPos.x + t * (p.x - g_LightPos.x), 0.0f,
                   g_LightPos.z + t * (p.z - g_LightPos.z) };
    }
    std::sort(pts, pts + 8, [](const float3& a, const float3& b) {
        return a.x != b.x ? a.x < b.x : a.z < b.z;
    });

    float3 hull[17];
    int n = 0;
    for (int i = 0; i < 8; ++i) {
        while (n >= 2 && Cross(hull[n - 2], hull[n - 1], pts[i]) <= 0) --n;
        hull[n++] = pts[i];
    }
    for (int i = 6, lower = n + 1; i >= 0; --i) {
        while (n >= lower && Cross(hull[n - 2], hull[n - 1], pts[i]) <= 0) --n;
        hull[n++] = pts[i];
    }
    --n;
    if (n < 3 || n > 8) return;

    float3 cam[8];
    for (int i = 0; i < n; ++i) cam[i] = ToCamera(hull[i]);
    DrawPolygon<FILL_SHADOW>(cam, n, 0);
}

static void RenderScene() {
    g_Camera.pos = {
        g_PlayerPos.x + g_CamDistance * sinf(g_CamYaw) * cosf(g_CamPitch),
        g_PlayerPos.y + g_CamDistance * sinf(g_CamPitch),
        g_PlayerPos.z - g_CamDistance * cosf(g_CamYaw) * cosf(g_CamPitch)
    };
    g_Camera.sY = sinf(-g_CamYaw);   g_Camera.cY = cosf(-g_CamYaw);
    g_Camera.sP = sinf(-g_CamPitch); g_Camera.cP = cosf(-g_CamPitch);
    g_FogStart = g_CamDistance + 5.0f;
    g_FogEnd = g_CamDistance + 26.0f;

    DrawSky();
    DrawGround();

    // squash and stretch, keeping the volume and the bottom face in place
    float h = g_PlayerSquash.h, w = 1.0f / sqrtf(h);
    const float3 body = { w, h, w };
    const float3 bodyPos = { g_PlayerPos.x, g_PlayerPos.y - 0.5f + h * 0.5f, g_PlayerPos.z };

    DrawShadow(bodyPos, g_PlayerYaw, body);
    for (const Platform& p : g_Platforms) DrawShadow(p.pos, 0.0f, p.scale);
    if (g_BouncerShadows) {
        for (int i = 0; i < g_BouncerCount; ++i) {
            const Bouncer& b = g_Bouncers[i];
            float bh = 2.0f * STRESS_HALF * b.squash.h, bw = 2.0f * STRESS_HALF / sqrtf(b.squash.h);
            DrawShadow({ b.pos.x, b.pos.y - STRESS_HALF + bh * 0.5f, b.pos.z }, 0.0f, { bw, bh, bw });
        }
    }

    DrawCube(bodyPos, g_PlayerYaw, body, g_Skins[g_Skin].color, true, g_Skins[g_Skin].face);
    for (const Platform& p : g_Platforms) DrawCube(p.pos, 0.0f, p.scale, p.color, true);
    DrawCube(g_LightPos, 0.0f, { 0.25f, 0.25f, 0.25f }, RGB8(255, 255, 0), false);

    for (int i = 0; i < COIN_COUNT; ++i) {
        if (g_Coins[i].taken) continue;
        float3 p = g_Coins[i].pos;
        p.y += 0.1f * sinf(g_CoinSpin + i);
        DrawCube(p, g_CoinSpin, { 0.35f, 0.35f, 0.12f }, RGB8(0xFF, 0xD7, 0x00), true);
    }

    for (int i = 0; i < g_BouncerCount; ++i) {
        const Bouncer& b = g_Bouncers[i];
        float bh = 2.0f * STRESS_HALF * b.squash.h, bw = 2.0f * STRESS_HALF / sqrtf(b.squash.h);
        DrawCube({ b.pos.x, b.pos.y - STRESS_HALF + bh * 0.5f, b.pos.z }, 0.0f, { bw, bh, bw },
                 b.color, true);
    }
}

// -----------------------------------------------------------------------------
// Game logic
// -----------------------------------------------------------------------------
static void UpdateSquash(Squash& q, float velY, float dt) {
    float target = 1.0f + std::min(fabsf(velY) * 0.04f, 0.3f);
    q.v += ((target - q.h) * 220.0f - q.v * 14.0f) * dt;
    q.h += q.v * dt;
    if (q.h < 0.5f) { q.h = 0.5f; q.v = 0.0f; }
    if (q.h > 1.5f) { q.h = 1.5f; q.v = 0.0f; }
}

static void InitStaircase() {
    float angle = 0.0f, height = 0.225f;
    for (int i = 0; i < TOTAL_STEPS; ++i, angle += 0.45f, height += 0.45f) {
        g_Platforms[i] = { { 3.5f * cosf(angle), height, 3.5f * sinf(angle) },
                           { 1.2f, 0.45f, 1.2f },
                           RGB8(200 - i * 8, 100 + i * 8, 220 - i * 5) };
    }
}

static void InitCoins() {
    for (int i = 0; i < COIN_COUNT - 1; ++i) {
        const float3& p = g_Platforms[i * 2 + 1].pos;
        g_Coins[i] = { { p.x, p.y + 0.7f, p.z }, false };
    }
    g_Coins[COIN_COUNT - 1] = { { 0.0f, 0.5f, 0.0f }, false };
    g_CoinsTaken = 0;
}

static void SpawnBouncers() {
    for (int i = 0; i < STRESS_STEP && g_BouncerCount < MAX_STRESS; ++i) {
        Bouncer& b = g_Bouncers[g_BouncerCount++];
        b.pos = { Random(-12.0f, 12.0f), Random(3.0f, 10.0f), Random(-12.0f, 12.0f) };
        b.vel = { Random(-2.0f, 2.0f), 0.0f, Random(-2.0f, 2.0f) };
        b.squash = { 1.0f, 0.0f };
        b.color = g_CubeFaces[rand() % 6].color;
    }
}

// Ground and arena walls
static void CollideArena(Bouncer& b) {
    if (fabsf(b.pos.x) > 15.5f) { b.vel.x = -b.vel.x; b.pos.x = copysignf(15.5f, b.pos.x); }
    if (fabsf(b.pos.z) > 15.5f) { b.vel.z = -b.vel.z; b.pos.z = copysignf(15.5f, b.pos.z); }
    if (b.pos.y <= STRESS_HALF) {
        b.pos.y = STRESS_HALF;
        if (b.vel.y < 0.0f) {
            b.squash.v += b.vel.y * 0.6f; // squash on impact
            b.vel.y = Random(5.0f, 10.0f);
        }
    }
}

// Bounce off a box that the cube cannot move (a stair or the player).
static void CollideBox(Bouncer& b, const float3& c, const float3& half, const float3& boxVel) {
    float dx = b.pos.x - c.x, dy = b.pos.y - c.y, dz = b.pos.z - c.z;
    float ox = STRESS_HALF + half.x - fabsf(dx);
    if (ox <= 0.0f) return;
    float oz = STRESS_HALF + half.z - fabsf(dz);
    if (oz <= 0.0f) return;
    float oy = STRESS_HALF + half.y - fabsf(dy);
    if (oy <= 0.0f) return;

    if (oy < ox && oy < oz) {
        if (dy > 0.0f) { // landed on top: hop again, with a nudge so it tumbles off
            b.pos.y += oy;
            if (b.vel.y < boxVel.y) {
                b.squash.v += (b.vel.y - boxVel.y) * 0.6f;
                b.vel.y = Random(3.0f, 7.0f) + fmaxf(boxVel.y, 0.0f);
                b.vel.x += Random(-1.0f, 1.0f);
                b.vel.z += Random(-1.0f, 1.0f);
            }
        } else {
            b.pos.y -= oy;
            if (b.vel.y > boxVel.y) b.vel.y = boxVel.y - (b.vel.y - boxVel.y);
        }
    } else if (ox < oz) {
        float side = dx > 0.0f ? 1.0f : -1.0f;
        b.pos.x += side * ox;
        if ((b.vel.x - boxVel.x) * side < 0.0f) {
            b.squash.v -= 1.5f;
            b.vel.x = 2.0f * boxVel.x - b.vel.x + side;
        }
    } else {
        float side = dz > 0.0f ? 1.0f : -1.0f;
        b.pos.z += side * oz;
        if ((b.vel.z - boxVel.z) * side < 0.0f) {
            b.squash.v -= 1.5f;
            b.vel.z = 2.0f * boxVel.z - b.vel.z + side;
        }
    }
}

// Two equal cubes: push them apart and exchange velocity along the contact axis.
static void CollidePair(Bouncer& a, Bouncer& b) {
    const float size = 2.0f * STRESS_HALF;
    float dx = b.pos.x - a.pos.x, ox = size - fabsf(dx);
    if (ox <= 0.0f) return;
    float dz = b.pos.z - a.pos.z, oz = size - fabsf(dz);
    if (oz <= 0.0f) return;
    float dy = b.pos.y - a.pos.y, oy = size - fabsf(dy);
    if (oy <= 0.0f) return;

    float *pa, *pb, *va, *vb, d, overlap;
    if (ox < oy && ox < oz) {
        pa = &a.pos.x; pb = &b.pos.x; va = &a.vel.x; vb = &b.vel.x; d = dx; overlap = ox;
    } else if (oy < oz) {
        pa = &a.pos.y; pb = &b.pos.y; va = &a.vel.y; vb = &b.vel.y; d = dy; overlap = oy;
    } else {
        pa = &a.pos.z; pb = &b.pos.z; va = &a.vel.z; vb = &b.vel.z; d = dz; overlap = oz;
    }

    float side = d >= 0.0f ? 1.0f : -1.0f;
    *pa -= side * overlap * 0.5f;
    *pb += side * overlap * 0.5f;

    float closing = (*va - *vb) * side;
    if (closing <= 0.0f) return; // already separating
    std::swap(*va, *vb);
    float hit = fminf(closing * 0.25f, 2.0f);
    a.squash.v -= hit;
    b.squash.v -= hit;
}

// Broad phase: a grid over the ground with cells the size of one cube, so each
// cube is only tested against cubes in the 3x3 cells around it.
#define GRID 64
static short g_CellHead[GRID * GRID];
static short g_CellNext[MAX_STRESS];

static int CellCoord(float v) {
    int c = (int)((v + 16.0f) * (GRID / 32.0f));
    return c < 1 ? 1 : (c > GRID - 2 ? GRID - 2 : c);
}

static void CollideBouncers() {
    memset(g_CellHead, 0xFF, sizeof(g_CellHead)); // all -1 (empty)
    for (int i = 0; i < g_BouncerCount; ++i) {
        Bouncer& b = g_Bouncers[i];
        int cx = CellCoord(b.pos.x), cz = CellCoord(b.pos.z);
        // test against cubes already in the grid, so each pair is checked once
        for (int z = cz - 1; z <= cz + 1; ++z)
            for (int x = cx - 1; x <= cx + 1; ++x)
                for (int j = g_CellHead[z * GRID + x]; j >= 0; j = g_CellNext[j])
                    CollidePair(g_Bouncers[j], b);
        g_CellNext[i] = g_CellHead[cz * GRID + cx];
        g_CellHead[cz * GRID + cx] = (short)i;
    }
}

static void UpdateBouncers(float dt) {
    for (int i = 0; i < g_BouncerCount; ++i) {
        Bouncer& b = g_Bouncers[i];
        b.vel.y += -18.0f * dt;
        // speed limits keep pile-ups from exploding
        b.vel.x = fmaxf(-8.0f, fminf(8.0f, b.vel.x));
        b.vel.y = fmaxf(-14.0f, fminf(11.0f, b.vel.y));
        b.vel.z = fmaxf(-8.0f, fminf(8.0f, b.vel.z));
        b.pos.x += b.vel.x * dt;
        b.pos.y += b.vel.y * dt;
        b.pos.z += b.vel.z * dt;
        CollideArena(b);
        UpdateSquash(b.squash, b.vel.y, dt);
    }
    if (!g_Collisions || g_BouncerCount == 0) return;

    CollideBouncers();

    // The player pushes cubes around but is not pushed back
    static float3 last = SPAWN;
    float3 pv = { (g_PlayerPos.x - last.x) / dt, (g_PlayerPos.y - last.y) / dt,
                  (g_PlayerPos.z - last.z) / dt };
    last = g_PlayerPos;
    if (fabsf(pv.x) + fabsf(pv.y) + fabsf(pv.z) > 30.0f) pv = { 0.0f, 0.0f, 0.0f }; // respawned
    const float3 playerHalf = { 0.5f, 0.5f, 0.5f };
    const float3 still = { 0.0f, 0.0f, 0.0f };

    for (int i = 0; i < g_BouncerCount; ++i) {
        Bouncer& b = g_Bouncers[i];
        for (int k = 0; k < TOTAL_STEPS; ++k) {
            const Platform& p = g_Platforms[k];
            const float3 half = { p.scale.x * 0.5f, p.scale.y * 0.5f, p.scale.z * 0.5f };
            CollideBox(b, p.pos, half, still);
        }
        CollideBox(b, g_PlayerPos, playerHalf, pv);
        CollideArena(b); // nothing may be pushed through the floor or walls
    }
}

static void ResolvePlatformCollisions() {
    const float half = 0.5f;
    for (const Platform& pl : g_Platforms) {
        float hx = pl.scale.x * 0.5f, hy = pl.scale.y * 0.5f, hz = pl.scale.z * 0.5f;
        float ox = half + hx - fabsf(g_PlayerPos.x - pl.pos.x);
        float oy = half + hy - fabsf(g_PlayerPos.y - pl.pos.y);
        float oz = half + hz - fabsf(g_PlayerPos.z - pl.pos.z);
        if (ox <= 0.0f || oy <= 0.0f || oz <= 0.0f) continue;

        if (oy < ox && oy < oz) {
            if (g_PlayerPos.y > pl.pos.y && g_PlayerVelY <= 0.0f) {
                g_PlayerPos.y = pl.pos.y + hy + half;
                g_PlayerVelY = 0.0f;
                g_IsGrounded = true;
            } else if (g_PlayerPos.y < pl.pos.y && g_PlayerVelY > 0.0f) {
                g_PlayerPos.y = pl.pos.y - hy - half;
                g_PlayerVelY = 0.0f;
            }
        } else if (ox < oz) {
            g_PlayerPos.x += (g_PlayerPos.x > pl.pos.x) ? ox : -ox;
        } else {
            g_PlayerPos.z += (g_PlayerPos.z > pl.pos.z) ? oz : -oz;
        }
    }
}

// First connected controller. Returns false, with a zeroed state, if there is none.
static bool ReadController(XINPUT_GAMEPAD& pad) {
    static int slot = -1;
    static ULONGLONG nextScan = 0;
    XINPUT_STATE state = {};
    pad = XINPUT_GAMEPAD();

    if (slot >= 0 && XInputGetState(slot, &state) == ERROR_SUCCESS) {
        pad = state.Gamepad;
        return true;
    }
    slot = -1;
    // asking about empty slots is slow, so only look for a controller once a second
    if (GetTickCount64() < nextScan) return false;
    nextScan = GetTickCount64() + 1000;
    for (int i = 0; i < 4; ++i) {
        if (XInputGetState(i, &state) == ERROR_SUCCESS) {
            slot = i;
            pad = state.Gamepad;
            return true;
        }
    }
    return false;
}

// Turns raw stick values into -1..1 with a round dead zone
static void Stick(short rawX, short rawY, int deadZone, float& x, float& y) {
    x = y = 0.0f;
    float fx = (float)rawX, fy = (float)rawY;
    float len = sqrtf(fx * fx + fy * fy);
    if (len <= deadZone) return;
    float amount = std::min((len - deadZone) / (32767.0f - deadZone), 1.0f);
    x = fx / len * amount;
    y = fy / len * amount;
}

// Returns true if the number of cubes or the shadow setting changed.
static bool Update(HWND hwnd, float dt) {
    static bool previous[256];
    const bool focused = GetForegroundWindow() == hwnd;
    auto down = [&](int key) { return focused && (GetAsyncKeyState(key) & 0x8000) != 0; };
    auto pressed = [&](int key) {
        bool now = down(key), result = now && !previous[key];
        previous[key] = now;
        return result;
    };

    XINPUT_GAMEPAD pad = XINPUT_GAMEPAD();
    if (focused) ReadController(pad);
    static WORD previousButtons = 0;
    const WORD held = pad.wButtons;
    const WORD tapped = held & ~previousButtons;
    const WORD released = previousButtons & ~held;
    previousButtons = held;

    // Back + A changes skin. Back alone toggles the FPS cap on release.
    static bool comboUsed = false;
    const bool backHeld = (held & XINPUT_GAMEPAD_BACK) != 0;
    const bool skinCombo = backHeld && (held & XINPUT_GAMEPAD_A) &&
                           (tapped & (XINPUT_GAMEPAD_BACK | XINPUT_GAMEPAD_A));
    if (skinCombo) comboUsed = true;
    const bool padCapToggle = (released & XINPUT_GAMEPAD_BACK) && !comboUsed && focused;
    if (!(held & (XINPUT_GAMEPAD_BACK | XINPUT_GAMEPAD_A))) comboUsed = false;

    bool changed = false;
    if (pressed('K') || skinCombo) g_Skin = (g_Skin + 1) % SKIN_COUNT;
    if (pressed('T') || padCapToggle) { g_CapFPS = !g_CapFPS; changed = true; }
    if (pressed('F') || (tapped & XINPUT_GAMEPAD_Y)) { SpawnBouncers(); changed = true; }
    if (pressed('C') || (tapped & XINPUT_GAMEPAD_X)) { g_BouncerCount = 0; changed = true; }
    if (pressed('V') || (tapped & XINPUT_GAMEPAD_B)) { // cycles through all four combinations
        g_BouncerShadows = !g_BouncerShadows;
        if (g_BouncerShadows) g_Collisions = !g_Collisions;
        changed = true;
    }
    if (pressed('R') || (tapped & XINPUT_GAMEPAD_START)) {
        g_PlayerPos = SPAWN;
        g_PlayerVelY = 0.0f;
        if (g_CoinsTaken == COIN_COUNT) InitCoins();
    }

    if (down('Q')) { g_CamYaw -= TURN_SPEED * dt; g_PlayerYaw = g_CamYaw; }
    if (down('E')) { g_CamYaw += TURN_SPEED * dt; g_PlayerYaw = g_CamYaw; }

    // controller camera, rotation and zoom
    float lookX, lookY, stickX, stickY;
    Stick(pad.sThumbRX, pad.sThumbRY, XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE, lookX, lookY);
    Stick(pad.sThumbLX, pad.sThumbLY, XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE, stickX, stickY);
    g_CamYaw -= lookX * 2.8f * dt; // horizontal look is inverted
    g_CamPitch = Clamp(g_CamPitch - lookY * 1.8f * dt, 0.05f, 1.4f); // stick up looks up
    // bumpers turn camera and cube by the same amount, in the PSP's L / R directions
    float turn = 0.0f;
    if (held & XINPUT_GAMEPAD_LEFT_SHOULDER)  turn -= TURN_SPEED * dt;
    if (held & XINPUT_GAMEPAD_RIGHT_SHOULDER) turn += TURN_SPEED * dt;
    g_CamYaw += turn;
    g_PlayerYaw += turn;
    if (held & XINPUT_GAMEPAD_DPAD_UP)   g_CamDistance = Clamp(g_CamDistance - 8.0f * dt, 2.0f, 30.0f);
    if (held & XINPUT_GAMEPAD_DPAD_DOWN) g_CamDistance = Clamp(g_CamDistance + 8.0f * dt, 2.0f, 30.0f);
    // moving with the stick turns the cube to face where the camera looks
    if (stickX != 0.0f || stickY != 0.0f) g_PlayerYaw = g_CamYaw;

    float mx = (down('D') ? 1.0f : 0.0f) - (down('A') ? 1.0f : 0.0f) + stickX;
    float my = (down('W') ? 1.0f : 0.0f) - (down('S') ? 1.0f : 0.0f) + stickY;
    float len = sqrtf(mx * mx + my * my);
    if (len > 1.0f) { mx /= len; my /= len; }
    float s = sinf(g_PlayerYaw), c = cosf(g_PlayerYaw);
    g_PlayerPos.x = Clamp(g_PlayerPos.x + (-s * my + c * mx) * MOVE_SPEED * dt, -15.5f, 15.5f);
    g_PlayerPos.z = Clamp(g_PlayerPos.z + ( c * my + s * mx) * MOVE_SPEED * dt, -15.5f, 15.5f);

    const bool wasGrounded = g_IsGrounded;
    const bool padJump = (held & XINPUT_GAMEPAD_A) && !backHeld && !comboUsed;
    if ((down(VK_SPACE) || padJump) && g_IsGrounded) {
        g_PlayerVelY = JUMP_FORCE;
        g_IsGrounded = false;
        g_PlayerSquash.v += 3.0f;
    }
    g_PlayerVelY += GRAVITY * dt;
    g_PlayerPos.y += g_PlayerVelY * dt;
    const float fallSpeed = -g_PlayerVelY;

    g_IsGrounded = false;
    if (g_PlayerPos.y <= 0.5f) {
        g_PlayerPos.y = 0.5f;
        g_PlayerVelY = 0.0f;
        g_IsGrounded = true;
    }
    ResolvePlatformCollisions();

    if (!wasGrounded && g_IsGrounded && fallSpeed > 2.0f) g_PlayerSquash.v -= fallSpeed * 0.7f;
    UpdateSquash(g_PlayerSquash, g_IsGrounded ? 0.0f : g_PlayerVelY, dt);

    g_CoinSpin += 3.0f * dt;
    for (Coin& coin : g_Coins) {
        if (!coin.taken && fabsf(g_PlayerPos.x - coin.pos.x) < 0.7f &&
            fabsf(g_PlayerPos.y - coin.pos.y) < 0.8f && fabsf(g_PlayerPos.z - coin.pos.z) < 0.7f) {
            coin.taken = true;
            ++g_CoinsTaken;
        }
    }
    LARGE_INTEGER freq, start, end;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&start);
    UpdateBouncers(dt);
    QueryPerformanceCounter(&end);
    g_PhysicsSum += (double)(end.QuadPart - start.QuadPart) * 1000.0 / (double)freq.QuadPart;

    g_LightAngle += 0.8f * dt;
    g_LightPos = { 4.0f * cosf(g_LightAngle), 13.0f + 0.5f * sinf(g_LightAngle * 0.7f),
                   4.0f * sinf(g_LightAngle) };
    return changed;
}

static void DrawHUD(int fps, int baseFps, float workMs, float physicsMs) {
    char text[64];
    const uint32_t black = RGB8(0, 0, 0);
    snprintf(text, sizeof(text), "FPS: %d %s", fps, g_CapFPS ? "[CAP]" : "[UNCAPPED]");
    DrawText(10, 10, text, black);
    snprintf(text, sizeof(text), "COINS: %d/%d%s", g_CoinsTaken, COIN_COUNT,
             g_CoinsTaken == COIN_COUNT ? " ALL COINS!" : "");
    DrawText(10, 30, text, black);
    snprintf(text, sizeof(text), "CUBES: %d  MS: %.1f  PHYS: %.1f", g_BouncerCount, workMs,
             physicsMs);
    DrawText(10, 50, text, black);
    if (g_BouncerCount > 0 && baseFps > 0) {
        snprintf(text, sizeof(text), "FPS CHANGE: %+d", fps - baseFps);
        DrawText(10, 70, text, black);
    }
    snprintf(text, sizeof(text), "SHADOWS: %s  COLLIDE: %s", g_BouncerShadows ? "ON" : "OFF",
             g_Collisions ? "ON" : "OFF");
    DrawText(10, 90, text, black);
    const Skin& skin = g_Skins[g_Skin];
    if (skin.face && !skin.face->pixels) {
        snprintf(text, sizeof(text), "NO %s", skin.file);
        DrawText(10, 110, text, black);
    }
    DrawText(10, SCREEN_HEIGHT - 24, "F: +50 CUBES  C: CLEAR  V: MODE  K: SKIN", black);
}

static LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_LBUTTONDOWN: case WM_RBUTTONDOWN:
            if (msg == WM_LBUTTONDOWN) g_DragLeft = true; else g_DragRight = true;
            g_LastMouse = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            SetCapture(hwnd);
            return 0;
        case WM_LBUTTONUP: case WM_RBUTTONUP:
            if (msg == WM_LBUTTONUP) g_DragLeft = false; else g_DragRight = false;
            if (!g_DragLeft && !g_DragRight) ReleaseCapture();
            return 0;
        case WM_CAPTURECHANGED:
            g_DragLeft = g_DragRight = false;
            return 0;
        case WM_MOUSEMOVE:
            if (g_DragLeft || g_DragRight) {
                int x = GET_X_LPARAM(lParam), y = GET_Y_LPARAM(lParam);
                g_CamYaw += (x - g_LastMouse.x) * MOUSE_SENSITIVITY;
                g_CamPitch = Clamp(g_CamPitch + (y - g_LastMouse.y) * MOUSE_SENSITIVITY, 0.05f, 1.4f);
                if (g_DragRight) g_PlayerYaw = g_CamYaw;
                g_LastMouse = { x, y };
            }
            return 0;
        case WM_MOUSEWHEEL:
            g_CamDistance = Clamp(g_CamDistance - GET_WHEEL_DELTA_WPARAM(wParam) * 0.005f, 2.0f, 30.0f);
            return 0;
        case WM_CLOSE: case WM_DESTROY:
            g_Running = false;
            return 0;
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR, int) {
    SetProcessDPIAware(); // stop Windows from blurring the window on scaled displays
    InitFont();
    InitStaircase();
    InitCoins();
    LoadTexture("assets\\textures\\face.tex", g_FaceTexture);
    LoadTexture("assets\\textures\\face2.tex", g_Face2Texture);

    WNDCLASSA wc = {};
    wc.lpfnWndProc = WindowProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = "SpiralStairsClass";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    RegisterClassA(&wc);

    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT wr = { 0, 0, SCREEN_WIDTH, SCREEN_HEIGHT };
    AdjustWindowRect(&wr, style, FALSE);
    HWND hwnd = CreateWindowExA(0, wc.lpszClassName, "Spiral Staircase Platformer",
                                style | WS_VISIBLE, CW_USEDEFAULT, CW_USEDEFAULT,
                                wr.right - wr.left, wr.bottom - wr.top, NULL, NULL, hInstance, NULL);
    HDC hdc = GetDC(hwnd);

    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = SCREEN_WIDTH;
    bmi.bmiHeader.biHeight = -SCREEN_HEIGHT; // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;

    timeBeginPeriod(1); // 1 ms Sleep accuracy for the frame cap
    LARGE_INTEGER freq, counter;
    QueryPerformanceFrequency(&freq);
    auto seconds = [&]() {
        QueryPerformanceCounter(&counter);
        return (double)counter.QuadPart / (double)freq.QuadPart;
    };

    double last = seconds(), fpsStart = last, workSum = 0.0;
    int frames = 0, fps = 0, baseFps[2] = { 0, 0 };
    float workMs = 0.0f, physicsMs = 0.0f;
    bool mixed = true;

    while (g_Running) {
        MSG msg;
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }

        const double frameStart = seconds();
        float dt = std::min((float)(frameStart - last), 0.05f);
        last = frameStart;

        if (frameStart - fpsStart >= 0.5) {
            fps = (int)(frames / (frameStart - fpsStart) + 0.5);
            workMs = frames ? (float)(workSum / frames * 1000.0) : 0.0f;
            if (!mixed && g_BouncerCount == 0) baseFps[g_CapFPS] = fps;
            mixed = false;
            physicsMs = frames ? (float)(g_PhysicsSum / frames) : 0.0f;
            g_PhysicsSum = 0.0;
            workSum = 0.0;
            frames = 0;
            fpsStart = frameStart;
        }

        if (Update(hwnd, dt)) mixed = true;
        RenderScene();
        DrawHUD(fps, baseFps[g_CapFPS], workMs, physicsMs);
        StretchDIBits(hdc, 0, 0, SCREEN_WIDTH, SCREEN_HEIGHT, 0, 0, SCREEN_WIDTH, SCREEN_HEIGHT,
                      g_Pixels, &bmi, DIB_RGB_COLORS, SRCCOPY);
        workSum += seconds() - frameStart;
        ++frames;

        if (g_CapFPS) {
            const double target = frameStart + 1.0 / 60.0;
            while (seconds() < target)
                if (target - seconds() > 0.002) Sleep(1);
        }
    }

    timeEndPeriod(1);
    ReleaseDC(hwnd, hdc);
    DestroyWindow(hwnd);
    return 0;
}