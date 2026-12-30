// Spiral Staircase Platformer - Android port (NativeActivity + EGL + GLES2)
//
// Controls
//   Gamepad:
//     left stick   move (cube snaps to the camera direction), right stick   orbit camera
//     A jump, Y spawn, X clear, B cycle mode
//     LB/RB turn camera and cube, D-pad up/down zoom
//     Start respawn, Select toggle FPS cap (on release), Select+A skin
//   Touch:
//     left side    floating virtual stick
//     right side   drag = orbit camera, tap = jump
//     JUMP button, button grid under CTRL (+50 CLR MODE RSPN SKIN CAP Z+ Z-)
//     CTRL button (top-right, always visible) toggles on-screen controls
//   On-screen controls auto-hide when a gamepad is used.

#include <android_native_app_glue.h>
#include <android/log.h>
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
#include <time.h>
#include <algorithm>
#include <initializer_list>

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO,  "Spiral", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "Spiral", __VA_ARGS__)

struct float3 { float x, y, z; };

static float Clamp(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
static float Random(float lo, float hi) { return lo + (hi - lo) * (rand() / (float)RAND_MAX); }

// =============================================================================
//   COLOR
// =============================================================================
#define RGB8(r, g, b) (0xFF000000u | ((uint32_t)(b) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(r))
static const uint32_t HAZE    = RGB8(0xC8, 0xE1, 0xF0);
static const uint32_t SKY_TOP = RGB8(0x3A, 0x7B, 0xD5);

// =============================================================================
//   GAME STATE
// =============================================================================
static const float3 g_CubeVertices[8] = {
    {-0.5f, -0.5f, -0.5f}, { 0.5f, -0.5f, -0.5f}, { 0.5f,  0.5f, -0.5f}, {-0.5f,  0.5f, -0.5f},
    {-0.5f, -0.5f,  0.5f}, { 0.5f, -0.5f,  0.5f}, { 0.5f,  0.5f,  0.5f}, {-0.5f,  0.5f,  0.5f}
};

struct Face { int v[4]; float3 normal; uint32_t color; };
static const Face g_CubeFaces[6] = {
    { {0, 1, 2, 3}, { 0.0f,  0.0f, -1.0f}, RGB8(0xE7, 0x4C, 0x3C) },
    { {5, 4, 7, 6}, { 0.0f,  0.0f,  1.0f}, RGB8(0x2E, 0xCC, 0x71) },
    { {4, 0, 3, 7}, {-1.0f,  0.0f,  0.0f}, RGB8(0x34, 0x98, 0xDB) },
    { {1, 5, 6, 2}, { 1.0f,  0.0f,  0.0f}, RGB8(0xF1, 0xC4, 0x0F) },
    { {4, 5, 1, 0}, { 0.0f, -1.0f,  0.0f}, RGB8(0x9B, 0x59, 0xB6) },
    { {3, 2, 6, 7}, { 0.0f,  1.0f,  0.0f}, RGB8(0xE6, 0x7E, 0x22) }
};

struct Platform { float3 pos, scale; uint32_t color; };
#define TOTAL_STEPS 18
static Platform g_Platforms[TOTAL_STEPS];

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

static bool g_CapFPS = true;

// Touch input state (declared early: RenderScene draws the on-screen stick knob)
static int g_StickPointer = -1;
static float g_StickStartX, g_StickStartY, g_StickCurX, g_StickCurY;
static int g_CamPointer = -1;
static float g_CamLastX, g_CamLastY;
static double g_CamDownTime = 0.0;
static bool g_CamMoved = false;
static int g_JumpPointer = -1;
static int g_ZoomPointer = -1;
static float g_ZoomTouch = 0.0f;

// On-screen control visibility
static bool g_ShowControls = true;

static const float MOVE_SPEED = 4.5f;
static const float JUMP_FORCE = 7.0f;
static const float GRAVITY = -18.0f;
static const float TURN_SPEED = 2.2f;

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
static double g_PhysicsSum = 0.0;

struct Skin { uint32_t color; int faceKind; };
static const Skin g_Skins[] = {
    { 0,                       0 },
    { RGB8(0xE7, 0x72, 0xA6),  1 },
    { RGB8(0xC6, 0xCD, 0xD0),  2 },
};
static const int SKIN_COUNT = (int)(sizeof(g_Skins) / sizeof(g_Skins[0]));
static int g_Skin = 0;

// =============================================================================
//   GAME LOGIC
// =============================================================================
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

static void CollideArena(Bouncer& b) {
    if (fabsf(b.pos.x) > 15.5f) { b.vel.x = -b.vel.x; b.pos.x = copysignf(15.5f, b.pos.x); }
    if (fabsf(b.pos.z) > 15.5f) { b.vel.z = -b.vel.z; b.pos.z = copysignf(15.5f, b.pos.z); }
    if (b.pos.y <= STRESS_HALF) {
        b.pos.y = STRESS_HALF;
        if (b.vel.y < 0.0f) {
            b.squash.v += b.vel.y * 0.6f;
            b.vel.y = Random(5.0f, 10.0f);
        }
    }
}

static void CollideBox(Bouncer& b, const float3& c, const float3& half, const float3& boxVel) {
    float dx = b.pos.x - c.x, dy = b.pos.y - c.y, dz = b.pos.z - c.z;
    float ox = STRESS_HALF + half.x - fabsf(dx); if (ox <= 0.0f) return;
    float oz = STRESS_HALF + half.z - fabsf(dz); if (oz <= 0.0f) return;
    float oy = STRESS_HALF + half.y - fabsf(dy); if (oy <= 0.0f) return;

    if (oy < ox && oy < oz) {
        if (dy > 0.0f) {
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

static void CollidePair(Bouncer& a, Bouncer& b) {
    const float size = 2.0f * STRESS_HALF;
    float dx = b.pos.x - a.pos.x, ox = size - fabsf(dx); if (ox <= 0.0f) return;
    float dz = b.pos.z - a.pos.z, oz = size - fabsf(dz); if (oz <= 0.0f) return;
    float dy = b.pos.y - a.pos.y, oy = size - fabsf(dy); if (oy <= 0.0f) return;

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
    if (closing <= 0.0f) return;
    std::swap(*va, *vb);
    float hit = fminf(closing * 0.25f, 2.0f);
    a.squash.v -= hit;
    b.squash.v -= hit;
}

#define GRID 64
static short g_CellHead[GRID * GRID];
static short g_CellNext[MAX_STRESS];
static int CellCoord(float v) {
    int c = (int)((v + 16.0f) * (GRID / 32.0f));
    return c < 1 ? 1 : (c > GRID - 2 ? GRID - 2 : c);
}
static void CollideBouncers() {
    memset(g_CellHead, 0xFF, sizeof(g_CellHead));
    for (int i = 0; i < g_BouncerCount; ++i) {
        Bouncer& b = g_Bouncers[i];
        int cx = CellCoord(b.pos.x), cz = CellCoord(b.pos.z);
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

    static float3 last = SPAWN;
    float3 pv = { (g_PlayerPos.x - last.x) / dt, (g_PlayerPos.y - last.y) / dt,
                  (g_PlayerPos.z - last.z) / dt };
    last = g_PlayerPos;
    if (fabsf(pv.x) + fabsf(pv.y) + fabsf(pv.z) > 30.0f) pv = { 0.0f, 0.0f, 0.0f };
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
        CollideArena(b);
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

// =============================================================================
//   MATH (mat4)
// =============================================================================
struct Mat4 { float m[16]; };
static Mat4 Mul(const Mat4& a, const Mat4& b) {
    Mat4 r = {};
    for (int c = 0; c < 4; ++c)
        for (int row = 0; row < 4; ++row) {
            float s = 0;
            for (int k = 0; k < 4; ++k) s += a.m[k * 4 + row] * b.m[c * 4 + k];
            r.m[c * 4 + row] = s;
        }
    return r;
}
static Mat4 Persp(float fovY, float aspect, float n, float f) {
    float ff = 1.0f / tanf(fovY * 0.5f);
    Mat4 r = {};
    r.m[0] = -ff / aspect; // mirrored: the game is left-handed
    r.m[5] = ff;
    r.m[10] = (f + n) / (n - f);
    r.m[11] = -1.0f;
    r.m[14] = 2.0f * f * n / (n - f);
    return r;
}
static Mat4 LookAt(const float3& e, const float3& c, const float3& u) {
    float3 f = { c.x - e.x, c.y - e.y, c.z - e.z };
    float l = sqrtf(f.x*f.x + f.y*f.y + f.z*f.z);
    f.x /= l; f.y /= l; f.z /= l;
    float3 s = { f.y * u.z - f.z * u.y, f.z * u.x - f.x * u.z, f.x * u.y - f.y * u.x };
    l = sqrtf(s.x*s.x + s.y*s.y + s.z*s.z);
    s.x /= l; s.y /= l; s.z /= l;
    float3 v = { s.y * f.z - s.z * f.y, s.z * f.x - s.x * f.z, s.x * f.y - s.y * f.x };
    Mat4 r = {};
    r.m[0] = s.x;  r.m[4] = s.y;  r.m[8]  = s.z;  r.m[12] = -(s.x*e.x + s.y*e.y + s.z*e.z);
    r.m[1] = v.x;  r.m[5] = v.y;  r.m[9]  = v.z;  r.m[13] = -(v.x*e.x + v.y*e.y + v.z*e.z);
    r.m[2] = -f.x; r.m[6] = -f.y; r.m[10] = -f.z; r.m[14] =  (f.x*e.x + f.y*e.y + f.z*e.z);
    r.m[3] = 0;    r.m[7] = 0;    r.m[11] = 0;    r.m[15] = 1;
    return r;
}
static double Now() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}

// =============================================================================
//   HUD FONT
// =============================================================================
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
    SetChar('X', { 0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11 });
    SetChar('Y', { 0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04 });
    SetChar(':', { 0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00 });
    SetChar('[', { 0x0E, 0x08, 0x08, 0x08, 0x08, 0x08, 0x0E });
    SetChar(']', { 0x0E, 0x02, 0x02, 0x02, 0x02, 0x02, 0x0E });
    SetChar('/', { 0x01, 0x01, 0x02, 0x04, 0x08, 0x10, 0x10 });
    SetChar('+', { 0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00 });
    SetChar('-', { 0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00 });
    SetChar('.', { 0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C });
    SetChar('!', { 0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x04 });
    SetChar(127, { 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F });
    SetChar(' ', { });
}

// =============================================================================
//   GL RESOURCES & SHADERS
// =============================================================================
static EGLDisplay g_Display = EGL_NO_DISPLAY;
static EGLSurface g_Surface = EGL_NO_SURFACE;
static EGLContext g_Context = EGL_NO_CONTEXT;
static int g_Width = 0, g_Height = 0;
static bool g_Animating = false;
static bool g_HasWindow = false;

static GLuint g_SolidProg = 0, g_TexProg = 0, g_HudProg = 0, g_SkyProg = 0;
static GLuint g_FontTex = 0;

static GLuint g_SolidMVP, g_SolidMV, g_SolidFogColor, g_SolidFogStart, g_SolidFogEnd;
static GLint  g_SolidPos, g_SolidCol;
static GLuint g_TexMVP, g_TexMV, g_TexFogColor, g_TexFogStart, g_TexFogEnd, g_TexSampler;
static GLint  g_TexPos, g_TexCol, g_TexUV;
static GLuint g_HudSampler;
static GLint  g_HudPos, g_HudUV, g_HudCol;
static GLuint g_SkyTop, g_SkyHaze, g_SkyHorizon;
static GLint  g_SkyPos;

struct V3C   { float x, y, z; uint32_t color; };
struct V3CT  { float x, y, z; uint32_t color; float u, v; };
struct V2CT  { float x, y; float u, v; uint32_t color; };

static V3C  g_SolidPool[160000];
static int  g_SolidCount;
static V3CT g_TexPool[2000];
static int  g_TexCount;
static V2CT g_HudPool[40000];
static int  g_HudCount;

static const int MAX_GROUND = 32 * 32 * 6;
static V3C g_GroundVerts[MAX_GROUND];

static GLuint CompileShader(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512]; glGetShaderInfoLog(s, sizeof(log), NULL, log);
        LOGE("shader compile error: %s", log);
    }
    return s;
}
static GLuint LinkProgram(const char* vs, const char* fs) {
    GLuint v = CompileShader(GL_VERTEX_SHADER, vs);
    GLuint f = CompileShader(GL_FRAGMENT_SHADER, fs);
    GLuint p = glCreateProgram();
    glAttachShader(p, v);
    glAttachShader(p, f);
    glLinkProgram(p);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[512]; glGetProgramInfoLog(p, sizeof(log), NULL, log);
        LOGE("program link error: %s", log);
    }
    glDeleteShader(v);
    glDeleteShader(f);
    return p;
}

static const char* SOLID_VS =
    "uniform mat4 uMVP;\n"
    "uniform mat4 uMV;\n"
    "attribute vec3 aPos;\n"
    "attribute vec4 aColor;\n"
    "varying vec4 vColor;\n"
    "varying float vDist;\n"
    "void main() {\n"
    "    gl_Position = uMVP * vec4(aPos, 1.0);\n"
    "    vColor = aColor;\n"
    "    vDist = -(uMV * vec4(aPos, 1.0)).z;\n"
    "}\n";
static const char* SOLID_FS =
    "precision mediump float;\n"
    "varying vec4 vColor;\n"
    "varying float vDist;\n"
    "uniform vec4 uFogColor;\n"
    "uniform float uFogStart;\n"
    "uniform float uFogEnd;\n"
    "void main() {\n"
    "    float f = clamp((vDist - uFogStart) / (uFogEnd - uFogStart), 0.0, 1.0);\n"
    "    gl_FragColor = mix(vColor, uFogColor, f);\n"
    "}\n";

static const char* TEX_VS =
    "uniform mat4 uMVP;\n"
    "uniform mat4 uMV;\n"
    "attribute vec3 aPos;\n"
    "attribute vec4 aColor;\n"
    "attribute vec2 aUV;\n"
    "varying vec4 vColor;\n"
    "varying vec2 vUV;\n"
    "varying float vDist;\n"
    "void main() {\n"
    "    gl_Position = uMVP * vec4(aPos, 1.0);\n"
    "    vColor = aColor;\n"
    "    vUV = aUV;\n"
    "    vDist = -(uMV * vec4(aPos, 1.0)).z;\n"
    "}\n";
static const char* TEX_FS =
    "precision mediump float;\n"
    "varying vec4 vColor;\n"
    "varying vec2 vUV;\n"
    "varying float vDist;\n"
    "uniform sampler2D uTex;\n"
    "uniform vec4 uFogColor;\n"
    "uniform float uFogStart;\n"
    "uniform float uFogEnd;\n"
    "void main() {\n"
    "    vec4 c = vColor * texture2D(uTex, vUV);\n"
    "    float f = clamp((vDist - uFogStart) / (uFogEnd - uFogStart), 0.0, 1.0);\n"
    "    gl_FragColor = mix(c, uFogColor, f);\n"
    "}\n";

static const char* HUD_VS =
    "attribute vec2 aPos;\n"
    "attribute vec2 aUV;\n"
    "attribute vec4 aColor;\n"
    "varying vec2 vUV;\n"
    "varying vec4 vColor;\n"
    "void main() {\n"
    "    gl_Position = vec4(aPos, 0.0, 1.0);\n"
    "    vUV = aUV;\n"
    "    vColor = aColor;\n"
    "}\n";
static const char* HUD_FS =
    "#ifdef GL_FRAGMENT_PRECISION_HIGH\n"
    "precision highp float;\n"
    "#else\n"
    "precision mediump float;\n"
    "#endif\n"
    "varying vec2 vUV;\n"
    "varying vec4 vColor;\n"
    "uniform sampler2D uTex;\n"
    "void main() {\n"
    "    gl_FragColor = vec4(vColor.rgb, vColor.a * texture2D(uTex, vUV).a);\n"
    "}\n";

static const char* SKY_VS =
    "attribute vec2 aPos;\n"
    "varying vec2 vPos;\n"
    "void main() {\n"
    "    gl_Position = vec4(aPos, 0.9999, 1.0);\n"
    "    vPos = aPos;\n"
    "}\n";
static const char* SKY_FS =
    "precision mediump float;\n"
    "varying vec2 vPos;\n"
    "uniform vec4 uTop;\n"
    "uniform vec4 uHaze;\n"
    "uniform float uHorizon;\n"
    "void main() {\n"
    "    float t = clamp((vPos.y - uHorizon) / max(1.0 - uHorizon, 0.001), 0.0, 1.0);\n"
    "    gl_FragColor = mix(uHaze, uTop, t);\n"
    "}\n";

static void InitGL() {
    g_SolidProg = LinkProgram(SOLID_VS, SOLID_FS);
    g_TexProg   = LinkProgram(TEX_VS, TEX_FS);
    g_HudProg   = LinkProgram(HUD_VS, HUD_FS);
    g_SkyProg   = LinkProgram(SKY_VS, SKY_FS);

    g_SolidMVP     = glGetUniformLocation(g_SolidProg, "uMVP");
    g_SolidMV      = glGetUniformLocation(g_SolidProg, "uMV");
    g_SolidFogColor= glGetUniformLocation(g_SolidProg, "uFogColor");
    g_SolidFogStart= glGetUniformLocation(g_SolidProg, "uFogStart");
    g_SolidFogEnd  = glGetUniformLocation(g_SolidProg, "uFogEnd");
    g_SolidPos     = glGetAttribLocation(g_SolidProg, "aPos");
    g_SolidCol     = glGetAttribLocation(g_SolidProg, "aColor");

    g_TexMVP     = glGetUniformLocation(g_TexProg, "uMVP");
    g_TexMV      = glGetUniformLocation(g_TexProg, "uMV");
    g_TexFogColor= glGetUniformLocation(g_TexProg, "uFogColor");
    g_TexFogStart= glGetUniformLocation(g_TexProg, "uFogStart");
    g_TexFogEnd  = glGetUniformLocation(g_TexProg, "uFogEnd");
    g_TexSampler = glGetUniformLocation(g_TexProg, "uTex");
    g_TexPos     = glGetAttribLocation(g_TexProg, "aPos");
    g_TexCol     = glGetAttribLocation(g_TexProg, "aColor");
    g_TexUV      = glGetAttribLocation(g_TexProg, "aUV");

    g_HudCol     = glGetAttribLocation(g_HudProg, "aColor");
    g_HudSampler = glGetUniformLocation(g_HudProg, "uTex");
    g_HudPos     = glGetAttribLocation(g_HudProg, "aPos");
    g_HudUV      = glGetAttribLocation(g_HudProg, "aUV");

    g_SkyTop     = glGetUniformLocation(g_SkyProg, "uTop");
    g_SkyHaze    = glGetUniformLocation(g_SkyProg, "uHaze");
    g_SkyHorizon = glGetUniformLocation(g_SkyProg, "uHorizon");
    g_SkyPos     = glGetAttribLocation(g_SkyProg, "aPos");

    int n = 0;
    for (int z = 0; z < 32; ++z)
        for (int x = 0; x < 32; ++x) {
            uint32_t color = ((x + z) % 2 == 0) ? RGB8(0x27, 0xAE, 0x60) : RGB8(0x2E, 0xCC, 0x71);
            float x0 = (float)x - 16.0f, x1 = x0 + 1.0f;
            float z0 = (float)z - 16.0f, z1 = z0 + 1.0f;
            g_GroundVerts[n++] = { x0, 0.0f, z0, color };
            g_GroundVerts[n++] = { x1, 0.0f, z0, color };
            g_GroundVerts[n++] = { x1, 0.0f, z1, color };
            g_GroundVerts[n++] = { x0, 0.0f, z0, color };
            g_GroundVerts[n++] = { x1, 0.0f, z1, color };
            g_GroundVerts[n++] = { x0, 0.0f, z1, color };
        }

    static uint8_t fontPixels[128 * 64 * 4];
    memset(fontPixels, 0, sizeof(fontPixels));
    for (int c = 0; c < 128; ++c)
        for (int row = 0; row < 7; ++row) {
            uint8_t bits = g_Font[c][row];
            for (int col = 0; col < 5; ++col)
                if (bits & (1 << (4 - col))) {
                    int x = (c % 16) * 8 + col;
                    int y = (c / 16) * 8 + row;
                    uint8_t* p = &fontPixels[(y * 128 + x) * 4];
                    p[0] = p[1] = p[2] = p[3] = 255;
                }
        }
    glGenTextures(1, &g_FontTex);
    glBindTexture(GL_TEXTURE_2D, g_FontTex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 128, 64, 0, GL_RGBA, GL_UNSIGNED_BYTE, fontPixels);

    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
}

// =============================================================================
//   RENDERING HELPERS
// =============================================================================
static void EmitSolid(const float3& p, uint32_t c) {
    if (g_SolidCount < (int)(sizeof(g_SolidPool) / sizeof(g_SolidPool[0])))
        g_SolidPool[g_SolidCount++] = { p.x, p.y, p.z, c };
}
static void EmitTri(const float3& a, const float3& b, const float3& c, uint32_t col) {
    EmitSolid(a, col); EmitSolid(b, col); EmitSolid(c, col);
}
static void EmitQuad(const float3& a, const float3& b, const float3& c, const float3& d, uint32_t col) {
    EmitTri(a, b, c, col);
    EmitTri(a, c, d, col);
}

static float3 ToWorld(float3 v, float3 pos, float s, float c, float3 scale) {
    v.x *= scale.x; v.y *= scale.y; v.z *= scale.z;
    return { v.x * c - v.z * s + pos.x, v.y + pos.y, v.x * s + v.z * c + pos.z };
}
static uint32_t Shade(uint32_t color, float k) {
    return RGB8((int)((color & 0xFF) * k),
                (int)(((color >> 8) & 0xFF) * k),
                (int)(((color >> 16) & 0xFF) * k));
}

static void DrawCubeSolid(float3 pos, float yaw, float3 scale, uint32_t color, bool lit) {
    float s = sinf(yaw), c = cosf(yaw);
    float3 w[8];
    for (int i = 0; i < 8; ++i) w[i] = ToWorld(g_CubeVertices[i], pos, s, c, scale);

    for (int i = 0; i < 6; ++i) {
        const Face& f = g_CubeFaces[i];
        float3 n = { f.normal.x * c - f.normal.z * s, f.normal.y, f.normal.x * s + f.normal.z * c };
        float3 center = { pos.x + n.x * 0.5f * scale.x, pos.y + n.y * 0.5f * scale.y,
                          pos.z + n.z * 0.5f * scale.z };
        float dx = g_PlayerPos.x + g_CamDistance * sinf(g_CamYaw) * cosf(g_CamPitch) - center.x;
        float dy = g_PlayerPos.y + g_CamDistance * sinf(g_CamPitch) - center.y;
        float dz = g_PlayerPos.z - g_CamDistance * cosf(g_CamYaw) * cosf(g_CamPitch) - center.z;
        if (n.x * dx + n.y * dy + n.z * dz <= 0.0f) continue;

        uint32_t col = color ? color : f.color;
        if (lit) {
            float3 d = { g_LightPos.x - center.x, g_LightPos.y - center.y, g_LightPos.z - center.z };
            float len = sqrtf(d.x*d.x + d.y*d.y + d.z*d.z);
            float dot = len > 0.0001f ? (n.x*d.x + n.y*d.y + n.z*d.z) / len : 0.0f;
            col = Shade(col, Clamp(dot, 0.35f, 1.0f));
        }
        EmitQuad(w[f.v[0]], w[f.v[1]], w[f.v[2]], w[f.v[3]], col);
    }
}

static void DrawCubeTextured(float3 pos, float yaw, float3 scale, uint32_t color) {
    float s = sinf(yaw), c = cosf(yaw);
    float3 w[8];
    for (int i = 0; i < 8; ++i) w[i] = ToWorld(g_CubeVertices[i], pos, s, c, scale);
    DrawCubeSolid(pos, yaw, scale, color, true);

    const Face& f = g_CubeFaces[1];
    float3 p0 = w[f.v[0]], p1 = w[f.v[1]], p2 = w[f.v[2]], p3 = w[f.v[3]];
    uint32_t dark = RGB8(0x00, 0x00, 0x00);
    auto quadInFront = [&](float u0, float v0, float u1, float v1, uint32_t col) {
        auto lerp = [](const float3& a, const float3& b, float t) {
            return float3{ a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t };
        };
        float3 a = lerp(p0, p1, u0); float3 b = lerp(p0, p1, u1);
        float3 c2 = lerp(p3, p2, u1); float3 d = lerp(p3, p2, u0);
        float3 A = lerp(a, d, v0); float3 B = lerp(b, c2, v0);
        float3 C = lerp(b, c2, v1); float3 D = lerp(a, d, v1);
        float3 n = { f.normal.x * c - f.normal.z * s, f.normal.y, f.normal.x * s + f.normal.z * c };
        A.x += n.x * 0.001f; A.y += n.y * 0.001f; A.z += n.z * 0.001f;
        B.x += n.x * 0.001f; B.y += n.y * 0.001f; B.z += n.z * 0.001f;
        C.x += n.x * 0.001f; C.y += n.y * 0.001f; C.z += n.z * 0.001f;
        D.x += n.x * 0.001f; D.y += n.y * 0.001f; D.z += n.z * 0.001f;
        EmitQuad(A, B, C, D, col);
    };
    quadInFront(0.15f, 0.25f, 0.35f, 0.45f, dark);
    quadInFront(0.65f, 0.25f, 0.85f, 0.45f, dark);
    quadInFront(0.25f, 0.65f, 0.75f, 0.80f, dark);
}

static float Cross(const float3& o, const float3& a, const float3& b) {
    return (a.x - o.x) * (b.z - o.z) - (a.z - o.z) * (b.x - o.x);
}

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
    if (n < 3) return;
    uint32_t col = 0x8C000000u;
    for (int i = 1; i + 1 < n; ++i)
        EmitTri(hull[0], hull[i], hull[i + 1], col);
}

static void HudQuad(float px, float py, float pw, float ph,
                    float u0, float v0, float u1, float v1, uint32_t color) {
    if (g_HudCount + 6 > (int)(sizeof(g_HudPool) / sizeof(g_HudPool[0]))) return;
    float x0 = 2.0f * px / g_Width - 1.0f;
    float y0 = 1.0f - 2.0f * py / g_Height;
    float x1 = 2.0f * (px + pw) / g_Width - 1.0f;
    float y1 = 1.0f - 2.0f * (py + ph) / g_Height;
    g_HudPool[g_HudCount++] = { x0, y0, u0, v0, color };
    g_HudPool[g_HudCount++] = { x1, y0, u1, v0, color };
    g_HudPool[g_HudCount++] = { x0, y1, u0, v1, color };
    g_HudPool[g_HudCount++] = { x1, y0, u1, v0, color };
    g_HudPool[g_HudCount++] = { x1, y1, u1, v1, color };
    g_HudPool[g_HudCount++] = { x0, y1, u0, v1, color };
}

static void DrawText(int x, int y, const char* text, uint32_t color, int scale) {
    for (; *text; ++text, x += 6 * scale) {
        int c = *text & 127;
        float u = (float)((c % 16) * 8), v = (float)((c / 16) * 8);
        HudQuad(x, y, 5 * scale, 7 * scale,
                u / 128.0f, v / 64.0f, (u + 5) / 128.0f, (v + 7) / 64.0f, color);
    }
}

static void DrawHudQuadPixels(float px, float py, float pw, float ph, uint32_t color) {
    // middle of the solid glyph (127)
    const float u = 122.5f / 128.0f, v = 59.5f / 64.0f;
    HudQuad(px, py, pw, ph, u, v, u, v, color);
}

static void DrawButton(float x, float y, float size, const char* label) {
    DrawHudQuadPixels(x, y, size, size, 0x80000000u); // translucent black
    int len = (int)strlen(label);
    int scale = std::max(1, (int)(size * 0.85f / (len * 6)));
    DrawText((int)(x + (size - (len * 6 - 1) * scale) * 0.5f), (int)(y + (size - 7 * scale) * 0.5f),
             label, 0xFFFFFFFFu, scale);
}

// =============================================================================
//   SCENE RENDER
// =============================================================================
static void DrawSolidPool(const Mat4& mvp, const Mat4& mv, float fogStart, float fogEnd,
                          const float* fogColor) {
    if (g_SolidCount == 0) return;
    glUseProgram(g_SolidProg);
    glUniformMatrix4fv(g_SolidMVP, 1, GL_FALSE, mvp.m);
    glUniformMatrix4fv(g_SolidMV,  1, GL_FALSE, mv.m);
    glUniform4fv(g_SolidFogColor, 1, fogColor);
    glUniform1f(g_SolidFogStart, fogStart);
    glUniform1f(g_SolidFogEnd,   fogEnd);
    glEnableVertexAttribArray(g_SolidPos);
    glEnableVertexAttribArray(g_SolidCol);
    glVertexAttribPointer(g_SolidPos, 3, GL_FLOAT, GL_FALSE, sizeof(V3C), &g_SolidPool[0].x);
    glVertexAttribPointer(g_SolidCol, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(V3C), &g_SolidPool[0].color);
    glDrawArrays(GL_TRIANGLES, 0, g_SolidCount);
    glDisableVertexAttribArray(g_SolidPos);
    glDisableVertexAttribArray(g_SolidCol);
}

static float JumpBtnSize() { return g_Height * 0.18f; }
static float JumpBtnX() { return g_Width - JumpBtnSize() - 20; }
static float JumpBtnY() { return g_Height - JumpBtnSize() - 20; }

static float CtrlBtnSize() { return g_Height * 0.11f; }
static float CtrlBtnX() { return g_Width - CtrlBtnSize() - g_Height * 0.04f; }
static float CtrlBtnY() { return g_Height * 0.03f; }

// 4 x 2 grid under the CTRL button, away from the stick and jump areas
#define UTIL_COUNT 8
static float UtilBtnSize() { return g_Height * 0.11f; }
static float UtilBtnX(int i) { return CtrlBtnX() - (3 - i % 4) * (UtilBtnSize() + 10); }
static float UtilBtnY(int i) { return CtrlBtnY() + CtrlBtnSize() + 10 + (i / 4) * (UtilBtnSize() + 10); }

static float StickRadius() { return g_Height * 0.15f; }

static void RenderScene(int fps, int baseFps, float workMs, float physicsMs) {
    if (!g_HasWindow || g_Width == 0 || g_Height == 0) return;

    float3 eye = {
        g_PlayerPos.x + g_CamDistance * sinf(g_CamYaw) * cosf(g_CamPitch),
        g_PlayerPos.y + g_CamDistance * sinf(g_CamPitch),
        g_PlayerPos.z - g_CamDistance * cosf(g_CamYaw) * cosf(g_CamPitch)
    };
    float3 center = { g_PlayerPos.x, g_PlayerPos.y, g_PlayerPos.z };
    float3 up = { 0.0f, 1.0f, 0.0f };

    const float fovY = 65.0f * (float)M_PI / 180.0f;
    float aspect = (float)g_Width / (float)g_Height;
    Mat4 proj = Persp(fovY, aspect, 0.1f, 100.0f);
    Mat4 view = LookAt(eye, center, up);
    Mat4 mvp  = Mul(proj, view);

    float fogStart = g_CamDistance + 5.0f;
    float fogEnd   = g_CamDistance + 26.0f;
    float fogCol[4] = { 0xC8 / 255.0f, 0xE1 / 255.0f, 0xF0 / 255.0f, 1.0f };

    glViewport(0, 0, g_Width, g_Height);
    glClearColor(fogCol[0], fogCol[1], fogCol[2], 1.0f);
    glStencilMask(0xFF);
    glClearStencil(0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);

    // --- sky ---
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glUseProgram(g_SkyProg);
    float fproj = 1.0f / tanf(fovY * 0.5f);
    float horizon = tanf(g_CamPitch) * fproj;
    glUniform4f(g_SkyTop,     0x3A / 255.0f, 0x7B / 255.0f, 0xD5 / 255.0f, 1.0f);
    glUniform4f(g_SkyHaze,    fogCol[0], fogCol[1], fogCol[2], 1.0f);
    glUniform1f(g_SkyHorizon, horizon);
    float skyVerts[8] = { -1, -1, 1, -1, -1, 1, 1, 1 };
    glEnableVertexAttribArray(g_SkyPos);
    glVertexAttribPointer(g_SkyPos, 2, GL_FLOAT, GL_FALSE, 0, skyVerts);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisableVertexAttribArray(g_SkyPos);

    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);

    // --- ground ---
    g_SolidCount = 0;
    for (int i = 0; i < MAX_GROUND; ++i) g_SolidPool[g_SolidCount++] = g_GroundVerts[i];
    glEnable(GL_STENCIL_TEST);
    glStencilFunc(GL_ALWAYS, 1, 0xFF);
    glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE); // mark ground pixels with 1
    DrawSolidPool(mvp, view, fogStart, fogEnd, fogCol);

    // --- shadows ---
    g_SolidCount = 0;
    float h = g_PlayerSquash.h, w = 1.0f / sqrtf(h);
    float3 body = { w, h, w };
    float3 bodyPos = { g_PlayerPos.x, g_PlayerPos.y - 0.5f + h * 0.5f, g_PlayerPos.z };
    DrawShadow(bodyPos, g_PlayerYaw, body);
    for (const Platform& p : g_Platforms) DrawShadow(p.pos, 0.0f, p.scale);
    if (g_BouncerShadows) {
        for (int i = 0; i < g_BouncerCount; ++i) {
            const Bouncer& b = g_Bouncers[i];
            float bh = 2.0f * STRESS_HALF * b.squash.h;
            float bw = 2.0f * STRESS_HALF / sqrtf(b.squash.h);
            DrawShadow({ b.pos.x, b.pos.y - STRESS_HALF + bh * 0.5f, b.pos.z },
                       0.0f, { bw, bh, bw });
        }
    }
    if (g_SolidCount > 0) {
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glDisable(GL_DEPTH_TEST); // flat on the ground, so no z-fighting
        glStencilFunc(GL_EQUAL, 1, 0xFF);
        glStencilOp(GL_KEEP, GL_KEEP, GL_INCR); // a darkened pixel no longer passes
        DrawSolidPool(mvp, view, fogStart, fogEnd, fogCol);
        glEnable(GL_DEPTH_TEST);
        glDisable(GL_BLEND);
    }
    glDisable(GL_STENCIL_TEST);

    // --- solid objects ---
    g_SolidCount = 0;
    const Skin& skin = g_Skins[g_Skin];
    if (skin.faceKind == 0) DrawCubeSolid(bodyPos, g_PlayerYaw, body, skin.color, true);
    else DrawCubeTextured(bodyPos, g_PlayerYaw, body, skin.color);
    for (const Platform& p : g_Platforms) DrawCubeSolid(p.pos, 0.0f, p.scale, p.color, true);
    DrawCubeSolid(g_LightPos, 0.0f, { 0.25f, 0.25f, 0.25f }, RGB8(255, 255, 0), false);

    for (int i = 0; i < COIN_COUNT; ++i) {
        if (g_Coins[i].taken) continue;
        float3 p = g_Coins[i].pos;
        p.y += 0.1f * sinf(g_CoinSpin + i);
        DrawCubeSolid(p, g_CoinSpin, { 0.35f, 0.35f, 0.12f }, RGB8(0xFF, 0xD7, 0x00), true);
    }
    for (int i = 0; i < g_BouncerCount; ++i) {
        const Bouncer& b = g_Bouncers[i];
        float bh = 2.0f * STRESS_HALF * b.squash.h;
        float bw = 2.0f * STRESS_HALF / sqrtf(b.squash.h);
        DrawCubeSolid({ b.pos.x, b.pos.y - STRESS_HALF + bh * 0.5f, b.pos.z },
                      0.0f, { bw, bh, bw }, b.color, true);
    }
    DrawSolidPool(mvp, view, fogStart, fogEnd, fogCol);

    // --- HUD ---
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    g_HudCount = 0;
    int scale = std::max(2, g_Height / 360);
    char text[96];
    uint32_t black = 0xFF000000u;
    int hx = (int)(g_Height * 0.06f), hy = (int)(g_Height * 0.04f);
    snprintf(text, sizeof(text), "FPS: %d %s", fps, g_CapFPS ? "[CAP]" : "[UNCAPPED]");
    DrawText(hx, hy, text, black, scale); hy += 10 * scale;
    snprintf(text, sizeof(text), "COINS: %d/%d%s", g_CoinsTaken, COIN_COUNT,
             g_CoinsTaken == COIN_COUNT ? " ALL COINS!" : "");
    DrawText(hx, hy, text, black, scale); hy += 10 * scale;
    snprintf(text, sizeof(text), "CUBES: %d  MS: %.1f  PHYS: %.1f", g_BouncerCount, workMs, physicsMs);
    DrawText(hx, hy, text, black, scale); hy += 10 * scale;
    if (g_BouncerCount > 0 && baseFps > 0) {
        snprintf(text, sizeof(text), "FPS CHANGE: %+d", fps - baseFps);
        DrawText(hx, hy, text, black, scale); hy += 10 * scale;
    }
    snprintf(text, sizeof(text), "SHADOWS: %s  COLLIDE: %s",
             g_BouncerShadows ? "ON" : "OFF", g_Collisions ? "ON" : "OFF");
    DrawText(hx, hy, text, black, scale);

    // On-screen controls
    if (g_ShowControls) {
        DrawButton(JumpBtnX(), JumpBtnY(), JumpBtnSize(), "JUMP");

        static const char* labels[UTIL_COUNT] = { "+50", "CLR", "MODE", "RSPN", "SKIN", "CAP", "Z+", "Z-" };
        for (int i = 0; i < UTIL_COUNT; ++i)
            DrawButton(UtilBtnX(i), UtilBtnY(i), UtilBtnSize(), labels[i]);

        // the stick appears wherever the thumb lands
        float r = StickRadius();
        float cx = g_Width * 0.16f, cy = g_Height - r - 40;
        float dx = 0.0f, dy = 0.0f;
        if (g_StickPointer >= 0) {
            cx = g_StickStartX; cy = g_StickStartY;
            dx = g_StickCurX - cx; dy = g_StickCurY - cy;
            float len = sqrtf(dx * dx + dy * dy);
            if (len > r) { dx *= r / len; dy *= r / len; }
        }
        DrawHudQuadPixels(cx - r, cy - r, r * 2, r * 2, 0x40000000u);
        float kr = r * 0.4f;
        DrawHudQuadPixels(cx + dx - kr, cy + dy - kr, kr * 2, kr * 2, 0xA0FFFFFFu);
    }

    // CTRL toggle is always visible
    DrawButton(CtrlBtnX(), CtrlBtnY(), CtrlBtnSize(), "CTRL");

    glUseProgram(g_HudProg);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, g_FontTex);
    glUniform1i(g_HudSampler, 0);
    glEnableVertexAttribArray(g_HudCol);
    glVertexAttribPointer(g_HudCol, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(V2CT), &g_HudPool[0].color);
    glEnableVertexAttribArray(g_HudPos);
    glEnableVertexAttribArray(g_HudUV);
    glVertexAttribPointer(g_HudPos, 2, GL_FLOAT, GL_FALSE, sizeof(V2CT), &g_HudPool[0].x);
    glVertexAttribPointer(g_HudUV,  2, GL_FLOAT, GL_FALSE, sizeof(V2CT), &g_HudPool[0].u);
    glDrawArrays(GL_TRIANGLES, 0, g_HudCount);
    glDisableVertexAttribArray(g_HudPos);
    glDisableVertexAttribArray(g_HudUV);
    glDisableVertexAttribArray(g_HudCol);

    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
}

// =============================================================================
//   INPUT STATE
// =============================================================================
static float g_PadMoveX = 0.0f, g_PadMoveY = 0.0f;
static float g_TouchMoveX = 0.0f, g_TouchMoveY = 0.0f;
static bool  g_JumpPressed = false;
static bool  g_PadJump = false, g_PadSelect = false, g_ComboUsed = false;
static bool  g_SpawnPressed = false;
static bool  g_ClearPressed = false;
static bool  g_CyclePressed = false;
static bool  g_RespawnPressed = false;
static bool  g_CapPressed = false;
static bool  g_SkinPressed = false;
static bool  g_TurnLeft = false, g_TurnRight = false;
static float g_HatZoom = 0.0f;
static bool  g_KeyZoomIn = false, g_KeyZoomOut = false;
static float g_LookX = 0.0f, g_LookY = 0.0f;
static bool  g_Mixed = true; // settings changed: don't use this interval as FPS baseline

static void ResetInput() {
    g_StickPointer = g_CamPointer = g_JumpPointer = g_ZoomPointer = -1;
    g_PadMoveX = g_PadMoveY = g_TouchMoveX = g_TouchMoveY = 0.0f;
    g_LookX = g_LookY = g_HatZoom = g_ZoomTouch = 0.0f;
    g_PadJump = g_PadSelect = g_ComboUsed = false;
    g_TurnLeft = g_TurnRight = g_KeyZoomIn = g_KeyZoomOut = false;
}

// =============================================================================
//   GAME UPDATE
// =============================================================================
static void UpdateGame(float dt) {
    float mx = g_PadMoveX + g_TouchMoveX, my = g_PadMoveY + g_TouchMoveY;
    float len = sqrtf(mx*mx + my*my);
    if (len > 1.0f) { mx /= len; my /= len; }

    float turn = 0.0f;
    if (g_TurnLeft)  turn -= TURN_SPEED * dt;
    if (g_TurnRight) turn += TURN_SPEED * dt;
    g_CamYaw += turn;
    g_PlayerYaw += turn;

    float zoom = g_HatZoom + g_ZoomTouch + (g_KeyZoomOut ? 1.0f : 0.0f) - (g_KeyZoomIn ? 1.0f : 0.0f);
    g_CamDistance = Clamp(g_CamDistance + Clamp(zoom, -1.0f, 1.0f) * 8.0f * dt, 2.0f, 30.0f);
    if (g_CamYaw > 1e6f || g_CamYaw < -1e6f) g_CamYaw = fmodf(g_CamYaw, 6.2831853f);

    // right analog stick rotates camera
    g_CamYaw -= g_LookX * 2.8f * dt; // inverted, like the PC version
    g_CamPitch = Clamp(g_CamPitch - g_LookY * 1.8f * dt, 0.05f, 1.4f);

    if (len > 0.0f) g_PlayerYaw = g_CamYaw;

    float s = sinf(g_PlayerYaw), c = cosf(g_PlayerYaw);
    g_PlayerPos.x = Clamp(g_PlayerPos.x + (-s * my + c * mx) * MOVE_SPEED * dt, -15.5f, 15.5f);
    g_PlayerPos.z = Clamp(g_PlayerPos.z + ( c * my + s * mx) * MOVE_SPEED * dt, -15.5f, 15.5f);

    if (g_SpawnPressed || g_ClearPressed || g_CyclePressed || g_CapPressed) g_Mixed = true;
    if (g_SpawnPressed)   SpawnBouncers();
    if (g_ClearPressed)   g_BouncerCount = 0;
    if (g_CyclePressed) {
        g_BouncerShadows = !g_BouncerShadows;
        if (g_BouncerShadows) g_Collisions = !g_Collisions;
    }
    if (g_RespawnPressed) {
        g_PlayerPos = SPAWN; g_PlayerVelY = 0.0f;
        if (g_CoinsTaken == COIN_COUNT) InitCoins();
    }
    if (g_CapPressed)     g_CapFPS = !g_CapFPS;
    if (g_SkinPressed)    g_Skin = (g_Skin + 1) % SKIN_COUNT;
    g_SpawnPressed = g_ClearPressed = g_CyclePressed = false;
    g_RespawnPressed = g_CapPressed = g_SkinPressed = false;

    const bool wasGrounded = g_IsGrounded;
    const bool jumpHeld = g_JumpPointer >= 0 || (g_PadJump && !g_PadSelect && !g_ComboUsed);
    if ((g_JumpPressed || jumpHeld) && g_IsGrounded) {
        g_PlayerVelY = JUMP_FORCE;
        g_IsGrounded = false;
        g_PlayerSquash.v += 3.0f;
    }
    g_JumpPressed = false;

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
            fabsf(g_PlayerPos.y - coin.pos.y) < 0.8f &&
            fabsf(g_PlayerPos.z - coin.pos.z) < 0.7f) {
            coin.taken = true;
            ++g_CoinsTaken;
        }
    }

    double t0 = Now();
    UpdateBouncers(dt);
    g_PhysicsSum += (Now() - t0) * 1000.0;

    g_LightAngle += 0.8f * dt;
    g_LightPos = { 4.0f * cosf(g_LightAngle), 13.0f + 0.5f * sinf(g_LightAngle * 0.7f),
                   4.0f * sinf(g_LightAngle) };
}

// =============================================================================
//   ANDROID INPUT
// =============================================================================
static bool TouchInRect(float x, float y, float rx, float ry, float rw, float rh) {
    return x >= rx && x <= rx + rw && y >= ry && y <= ry + rh;
}

static float DeadZone(float v) {
    const float dead = 0.18f;
    if (fabsf(v) < dead) return 0.0f;
    return (v > 0.0f ? v - dead : v + dead) / (1.0f - dead);
}

static bool HasSource(int32_t source, int32_t wanted) { return (source & wanted) == wanted; }

static int32_t HandleKey(AInputEvent* event) {
    int32_t source = AInputEvent_getSource(event);
    // leave the phone's own back and volume keys to Android
    if (!HasSource(source, AINPUT_SOURCE_GAMEPAD) && !HasSource(source, AINPUT_SOURCE_JOYSTICK) &&
        !HasSource(source, AINPUT_SOURCE_DPAD)) return 0;

    int32_t key = AKeyEvent_getKeyCode(event);
    int32_t action = AKeyEvent_getAction(event);
    if (action != AKEY_EVENT_ACTION_DOWN && action != AKEY_EVENT_ACTION_UP) return 0;
    const bool down = action == AKEY_EVENT_ACTION_DOWN;
    const bool first = down && AKeyEvent_getRepeatCount(event) == 0;

    switch (key) {
        case AKEYCODE_BUTTON_A:
            g_PadJump = down;
            if (first && g_PadSelect) { g_SkinPressed = true; g_ComboUsed = true; }
            else if (first) g_JumpPressed = true;
            if (!down && !g_PadSelect) g_ComboUsed = false;
            break;
        case AKEYCODE_BUTTON_SELECT:
        case AKEYCODE_BACK:
            if (first) {
                g_PadSelect = true;
                if (g_PadJump) { g_SkinPressed = true; g_ComboUsed = true; }
            } else if (!down) {
                if (!g_ComboUsed) g_CapPressed = true;
                g_PadSelect = false;
                if (!g_PadJump) g_ComboUsed = false;
            }
            break;
        case AKEYCODE_BUTTON_Y:     if (first) g_SpawnPressed = true; break;
        case AKEYCODE_BUTTON_X:     if (first) g_ClearPressed = true; break;
        case AKEYCODE_BUTTON_B:     if (first) g_CyclePressed = true; break;
        case AKEYCODE_BUTTON_START: if (first) g_RespawnPressed = true; break;
        case AKEYCODE_BUTTON_L1:    g_TurnLeft = down; break;
        case AKEYCODE_BUTTON_R1:    g_TurnRight = down; break;
        case AKEYCODE_DPAD_UP:      g_KeyZoomIn = down; break;
        case AKEYCODE_DPAD_DOWN:    g_KeyZoomOut = down; break;
        case AKEYCODE_DPAD_LEFT:
        case AKEYCODE_DPAD_RIGHT:   break;
        default: return 0;
    }
    g_ShowControls = false;
    return 1;
}

static void UpdateTouchStick(float x, float y) {
    g_StickCurX = x; g_StickCurY = y;
    float dx = (x - g_StickStartX) / StickRadius();
    float dy = (y - g_StickStartY) / StickRadius();
    g_TouchMoveX = DeadZone(Clamp(dx, -1.0f, 1.0f));
    g_TouchMoveY = DeadZone(Clamp(-dy, -1.0f, 1.0f)); // screen up = forward
}

static void TouchDown(int id, float x, float y) {
    if (TouchInRect(x, y, CtrlBtnX(), CtrlBtnY(), CtrlBtnSize(), CtrlBtnSize())) {
        bool show = !g_ShowControls;
        ResetInput();
        g_ShowControls = show;
        return;
    }
    if (g_ShowControls) {
        if (TouchInRect(x, y, JumpBtnX(), JumpBtnY(), JumpBtnSize(), JumpBtnSize())) {
            g_JumpPressed = true;
            g_JumpPointer = id;
            return;
        }
        for (int i = 0; i < UTIL_COUNT; ++i) {
            if (!TouchInRect(x, y, UtilBtnX(i), UtilBtnY(i), UtilBtnSize(), UtilBtnSize())) continue;
            switch (i) {
                case 0: g_SpawnPressed = true; break;
                case 1: g_ClearPressed = true; break;
                case 2: g_CyclePressed = true; break;
                case 3: g_RespawnPressed = true; break;
                case 4: g_SkinPressed = true; break;
                case 5: g_CapPressed = true; break;
                default: g_ZoomPointer = id; g_ZoomTouch = i == 6 ? -1.0f : 1.0f; break;
            }
            return;
        }
    }
    if (x < g_Width * 0.45f) {
        if (g_StickPointer < 0) {
            g_StickPointer = id;
            g_StickStartX = x; g_StickStartY = y;
            UpdateTouchStick(x, y);
        }
    } else if (g_CamPointer < 0) {
        g_CamPointer = id;
        g_CamLastX = x; g_CamLastY = y;
        g_CamDownTime = Now();
        g_CamMoved = false;
    }
}

static void TouchUp(int id, bool cancelled) {
    if (id == g_JumpPointer) g_JumpPointer = -1;
    if (id == g_ZoomPointer) { g_ZoomPointer = -1; g_ZoomTouch = 0.0f; }
    if (id == g_StickPointer) { g_StickPointer = -1; g_TouchMoveX = g_TouchMoveY = 0.0f; }
    if (id == g_CamPointer) {
        if (!cancelled && !g_CamMoved && Now() - g_CamDownTime < 0.3) g_JumpPressed = true;
        g_CamPointer = -1;
    }
}

static int32_t HandleInput(struct android_app* app, AInputEvent* event) {
    (void)app;
    int32_t type = AInputEvent_getType(event);
    if (type == AINPUT_EVENT_TYPE_KEY) return HandleKey(event);
    if (type != AINPUT_EVENT_TYPE_MOTION) return 0;

    int32_t source = AInputEvent_getSource(event);
    if (HasSource(source, AINPUT_SOURCE_JOYSTICK)) {
        auto axis = [event](int32_t a) { return AMotionEvent_getAxisValue(event, a, 0); };
        g_PadMoveX = DeadZone(axis(AMOTION_EVENT_AXIS_X));
        g_PadMoveY = -DeadZone(axis(AMOTION_EVENT_AXIS_Y));

        // most Android gamepads report the right stick as Z / RZ, a few as RX / RY
        float rx = DeadZone(axis(AMOTION_EVENT_AXIS_Z));
        float ry = DeadZone(axis(AMOTION_EVENT_AXIS_RZ));
        if (rx == 0.0f && ry == 0.0f) {
            rx = DeadZone(axis(AMOTION_EVENT_AXIS_RX));
            ry = DeadZone(axis(AMOTION_EVENT_AXIS_RY));
        }
        g_LookX = rx;
        g_LookY = -ry; // Android's Y axes point down; stick up looks up

        float hatY = axis(AMOTION_EVENT_AXIS_HAT_Y);
        g_HatZoom = hatY < -0.5f ? -1.0f : (hatY > 0.5f ? 1.0f : 0.0f);

        if (g_PadMoveX != 0.0f || g_PadMoveY != 0.0f || g_LookX != 0.0f || g_LookY != 0.0f ||
            g_HatZoom != 0.0f) g_ShowControls = false;
        return 1;
    }

    if (!HasSource(source, AINPUT_SOURCE_TOUCHSCREEN)) return 0;

    int32_t action = AMotionEvent_getAction(event);
    int32_t masked = action & AMOTION_EVENT_ACTION_MASK;
    int32_t idx = (action & AMOTION_EVENT_ACTION_POINTER_INDEX_MASK) >>
                  AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT;
    int count = (int)AMotionEvent_getPointerCount(event);

    switch (masked) {
        case AMOTION_EVENT_ACTION_DOWN:
        case AMOTION_EVENT_ACTION_POINTER_DOWN: // second and later fingers
            TouchDown(AMotionEvent_getPointerId(event, idx),
                      AMotionEvent_getX(event, idx), AMotionEvent_getY(event, idx));
            break;
        case AMOTION_EVENT_ACTION_MOVE:
            for (int i = 0; i < count; ++i) {
                int id = AMotionEvent_getPointerId(event, i);
                float x = AMotionEvent_getX(event, i), y = AMotionEvent_getY(event, i);
                if (id == g_StickPointer) UpdateTouchStick(x, y);
                if (id == g_CamPointer) {
                    float dx = x - g_CamLastX, dy = y - g_CamLastY;
                    if (fabsf(dx) + fabsf(dy) > 3.0f) g_CamMoved = true;
                    g_CamYaw += dx * 0.005f;
                    g_CamPitch = Clamp(g_CamPitch + dy * 0.005f, 0.05f, 1.4f);
                    g_CamLastX = x; g_CamLastY = y;
                }
            }
            break;
        case AMOTION_EVENT_ACTION_UP:
        case AMOTION_EVENT_ACTION_POINTER_UP:
            TouchUp(AMotionEvent_getPointerId(event, idx), false);
            break;
        case AMOTION_EVENT_ACTION_CANCEL:
            for (int i = 0; i < count; ++i) TouchUp(AMotionEvent_getPointerId(event, i), true);
            break;
    }
    return 1;
}

// =============================================================================
//   ANDROID LIFECYCLE
// =============================================================================
static void InitEGL(struct android_app* app) {
    g_Display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    eglInitialize(g_Display, NULL, NULL);
    const EGLint configAttribs[] = {
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_DEPTH_SIZE, 24,
        EGL_STENCIL_SIZE, 8,
        EGL_NONE
    };
    EGLConfig config;
    EGLint numConfigs;
    eglChooseConfig(g_Display, configAttribs, &config, 1, &numConfigs);
    const EGLint contextAttribs[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    g_Context = eglCreateContext(g_Display, config, EGL_NO_CONTEXT, contextAttribs);
    g_Surface = eglCreateWindowSurface(g_Display, config, app->window, NULL);
    eglMakeCurrent(g_Display, g_Surface, g_Surface, g_Context);
    eglSwapInterval(g_Display, 0);
    eglQuerySurface(g_Display, g_Surface, EGL_WIDTH, &g_Width);
    eglQuerySurface(g_Display, g_Surface, EGL_HEIGHT, &g_Height);
    g_HasWindow = true;
    InitGL();
}

static void HandleCmd(struct android_app* app, int32_t cmd) {
    switch (cmd) {
        case APP_CMD_INIT_WINDOW:
            if (app->window != NULL) {
                InitEGL(app);
                g_Animating = true;
            }
            break;
        case APP_CMD_TERM_WINDOW:
            g_Animating = false;
            g_HasWindow = false;
            if (g_Display != EGL_NO_DISPLAY) {
                eglMakeCurrent(g_Display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
                eglDestroySurface(g_Display, g_Surface);
                eglDestroyContext(g_Display, g_Context);
                eglTerminate(g_Display);
            }
            g_Display = EGL_NO_DISPLAY;
            g_Surface = EGL_NO_SURFACE;
            g_Context = EGL_NO_CONTEXT;
            break;
        case APP_CMD_GAINED_FOCUS:
            g_Animating = true;
            break;
        case APP_CMD_LOST_FOCUS:
            g_Animating = false;
            ResetInput();
            break;
        default: break;
    }
}

// =============================================================================
//   MAIN LOOP
// =============================================================================
void android_main(struct android_app* app) {
    app->onAppCmd = HandleCmd;
    app->onInputEvent = HandleInput;

    InitFont();
    InitStaircase();
    InitCoins();

    double last = Now();
    double fpsStart = last;
    double workSum = 0.0;
    int frames = 0, fps = 0, baseFps[2] = { 0, 0 };
    float workMs = 0.0f, physicsMs = 0.0f;

    while (1) {
        int events;
        struct android_poll_source* source;
        int timeout = g_Animating ? 0 : -1;
        while (ALooper_pollAll(timeout, NULL, &events, (void**)&source) >= 0) {
            if (source) source->process(app, source);
            if (app->destroyRequested) {
                if (g_Display != EGL_NO_DISPLAY) eglTerminate(g_Display);
                return;
            }
            timeout = 0;
        }

        if (!g_Animating) continue;

        double frameStart = Now();
        float dt = (float)fmin(frameStart - last, 0.05);
        last = frameStart;

        if (frameStart - fpsStart >= 0.5) {
            fps = (int)(frames / (frameStart - fpsStart) + 0.5);
            workMs = frames ? (float)(workSum / frames * 1000.0) : 0.0f;
            physicsMs = frames ? (float)(g_PhysicsSum / frames) : 0.0f;
            if (!g_Mixed && g_BouncerCount == 0) baseFps[g_CapFPS] = fps;
            g_Mixed = false;
            g_PhysicsSum = 0.0;
            workSum = 0.0;
            frames = 0;
            fpsStart = frameStart;
        }

        UpdateGame(dt);
        RenderScene(fps, baseFps[g_CapFPS], workMs, physicsMs);
        eglSwapBuffers(g_Display, g_Surface);
        workSum += Now() - frameStart;
        ++frames;

        if (g_CapFPS) {
            double target = frameStart + 1.0 / 60.0;
            while (Now() < target) {
                struct timespec ts = { 0, 1000000 };
                nanosleep(&ts, NULL);
            }
        }
    }
}