// Spiral Staircase Platformer - PS2 NTSC 60 Hz port (gsKit + libpad, no skins)
//
// Controls (DualShock 2 / PCSX2 pad 1)
//   Left stick      move / strafe (cube snaps to face camera direction)
//   L1 / R1         orbit camera around the cube
//   Right stick     orbit camera / pitch
//   D-pad up/down   camera pitch
//   D-pad left/right zoom in / out
//   Cross           jump
//   Triangle        stress test: spawn 50 bouncing cubes
//   Square          stress test: remove all bouncing cubes
//   Circle          stress test: cycle shadows / collisions
//   Start           respawn (resets coins once all 10 are collected)
//   Select          toggle 60 Hz vsync wait

#include <kernel.h>
#include <sifrpc.h>
#include <loadfile.h>
#include <libpad.h>
#include <timer.h>
#include <gsKit.h>
#include <dmaKit.h>
#include <gsInit.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
#include <algorithm>
#include <initializer_list>

#define SCREEN_WIDTH  640
#define SCREEN_HEIGHT 448

// GS ABGR8888 helper (alpha 0x80 = 1.0 in GS fixed point)
#define GS_RGB(r, g, b) GS_SETREG_RGBA((r), (g), (b), 0x80)
#define GS_SHADOW_COL   GS_SETREG_RGBA(0x00, 0x00, 0x00, 0x48)

struct float3 { float x, y, z; };

// -----------------------------------------------------------------------------
// Geometry & game state
// -----------------------------------------------------------------------------
static const float3 g_CubeVertices[8] = {
    {-0.5f, -0.5f, -0.5f}, { 0.5f, -0.5f, -0.5f}, { 0.5f,  0.5f, -0.5f}, {-0.5f,  0.5f, -0.5f},
    {-0.5f, -0.5f,  0.5f}, { 0.5f, -0.5f,  0.5f}, { 0.5f,  0.5f,  0.5f}, {-0.5f,  0.5f,  0.5f}
};

struct Face { int v[4]; float3 normal; u64 color; };
static const Face g_CubeFaces[6] = {
    { {0, 1, 2, 3}, { 0.0f,  0.0f, -1.0f}, GS_RGB(0xE7, 0x4C, 0x3C) },
    { {5, 4, 7, 6}, { 0.0f,  0.0f,  1.0f}, GS_RGB(0x2E, 0xCC, 0x71) },
    { {4, 0, 3, 7}, {-1.0f,  0.0f,  0.0f}, GS_RGB(0x34, 0x98, 0xDB) },
    { {1, 5, 6, 2}, { 1.0f,  0.0f,  0.0f}, GS_RGB(0xF1, 0xC4, 0x0F) },
    { {4, 5, 1, 0}, { 0.0f, -1.0f,  0.0f}, GS_RGB(0x9B, 0x59, 0xB6) },
    { {3, 2, 6, 7}, { 0.0f,  1.0f,  0.0f}, GS_RGB(0xE6, 0x7E, 0x22) }
};

struct Platform { float3 pos, scale; u64 color; };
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
static float g_CamDistance = 7.5f;
static bool g_CapFPS = true;

static const float MOVE_SPEED = 4.5f;
static const float JUMP_FORCE = 7.0f;
static const float GRAVITY = -18.0f;
static const float TURN_SPEED = 2.2f;
static const float PITCH_SPEED = 1.2f;
static const float ZOOM_SPEED = 8.0f;
static const float LIGHT_ORBIT_SPEED = 0.8f;

struct Squash { float h, v; };
static Squash g_PlayerSquash = { 1.0f, 0.0f };

#define COIN_COUNT 10
struct Coin { float3 pos; bool taken; };
static Coin g_Coins[COIN_COUNT];
static int g_CoinsTaken = 0;
static float g_CoinSpin = 0.0f;

#define MAX_STRESS 1000
#define STRESS_STEP 50
#define STRESS_HALF 0.25f
struct Bouncer { float3 pos, vel; Squash squash; u64 color; };
static Bouncer g_Bouncers[MAX_STRESS];
static int g_BouncerCount = 0;
static bool g_BouncerShadows = true;
static bool g_Collisions = true;
static float g_PhysicsSum = 0.0f;

static float Clamp(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
static float Random(float lo, float hi) { return lo + (hi - lo) * (rand() / (float)RAND_MAX); }

// GetTimerSystemTime() counts bus clocks (147.456 MHz), not microseconds
static u64 NowUs() { return GetTimerSystemTime() * 1000ULL / 147456ULL; }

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
}

// -----------------------------------------------------------------------------
// Physics & world setup
// -----------------------------------------------------------------------------
static void UpdateSquash(Squash& q, float velY, float dt) {
    float target = 1.0f + fminf(fabsf(velY) * 0.04f, 0.3f);
    q.v += ((target - q.h) * 220.0f - q.v * 14.0f) * dt;
    q.h += q.v * dt;
    if (q.h < 0.5f) { q.h = 0.5f; q.v = 0.0f; }
    if (q.h > 1.5f) { q.h = 1.5f; q.v = 0.0f; }
}

static void InitStaircase() {
    const float radius = 3.5f;
    float angle = 0.0f, height = 0.225f;
    for (int i = 0; i < TOTAL_STEPS; ++i, angle += 0.45f, height += 0.45f) {
        g_Platforms[i] = {
            { radius * cosf(angle), height, radius * sinf(angle) },
            { 1.2f, 0.45f, 1.2f },
            GS_RGB(200 - i * 8, 100 + i * 8, 220 - i * 5)
        };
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
    float ox = STRESS_HALF + half.x - fabsf(dx);
    if (ox <= 0.0f) return;
    float oz = STRESS_HALF + half.z - fabsf(dz);
    if (oz <= 0.0f) return;
    float oy = STRESS_HALF + half.y - fabsf(dy);
    if (oy <= 0.0f) return;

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
    for (int i = 0; i < TOTAL_STEPS; ++i) {
        const Platform& pl = g_Platforms[i];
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

// -----------------------------------------------------------------------------
// GS / DMA rendering (CPU-transformed triangles via gsKit)
// -----------------------------------------------------------------------------
struct Camera { float3 pos; float sY, cY, sP, cP; };
static Camera g_Camera;
static const float FOCAL = 460.0f;
static const float NEAR_Z = 0.25f;

static float3 ToWorld(float3 v, float3 pos, float s, float c, float3 scale) {
    v.x *= scale.x; v.y *= scale.y; v.z *= scale.z;
    return { v.x * c - v.z * s + pos.x, v.y + pos.y, v.x * s + v.z * c + pos.z };
}

static float3 ToCamera(const float3& p) {
    float x = p.x - g_Camera.pos.x, y = p.y - g_Camera.pos.y, z = p.z - g_Camera.pos.z;
    float x1 = x * g_Camera.cY - z * g_Camera.sY;
    float z1 = x * g_Camera.sY + z * g_Camera.cY;
    return { x1, y * g_Camera.cP - z1 * g_Camera.sP, y * g_Camera.sP + z1 * g_Camera.cP };
}

static u64 Shade(u64 color, float k) {
    int r = (int)((color & 0xFF) * k);
    int g = (int)(((color >> 8) & 0xFF) * k);
    int b = (int)(((color >> 16) & 0xFF) * k);
    return GS_RGB(Clamp((float)r, 0, 255), Clamp((float)g, 0, 255), Clamp((float)b, 0, 255));
}

// Depth: larger = nearer (GEQUAL test). Fits in the 24-bit Z buffer down to NEAR_Z.
static const float Z_SCALE = 4000000.0f;
static const int Z_GROUND = 1, Z_SHADOW = 2, Z_HUD = 0xFFFFFF;

// flatZ >= 0 overrides the per-vertex depth (ground and shadows)
static void DrawTriCam(GSGLOBAL* gs, float3 a, float3 b, float3 c, u64 color, int flatZ = -1) {
    // Clip against the near plane instead of dropping the whole triangle
    const float3 in[3] = { a, b, c };
    float3 out[4];
    int n = 0;
    for (int i = 0; i < 3; ++i) {
        const float3 &p = in[i], &q = in[(i + 1) % 3];
        if (p.z >= NEAR_Z) out[n++] = p;
        if ((p.z >= NEAR_Z) != (q.z >= NEAR_Z)) {
            float t = (NEAR_Z - p.z) / (q.z - p.z);
            out[n++] = { p.x + t * (q.x - p.x), p.y + t * (q.y - p.y), NEAR_Z };
        }
    }
    if (n < 3) return;

    float sx[4], sy[4];
    int sz[4];
    for (int i = 0; i < n; ++i) {
        float inv = 1.0f / out[i].z;
        sx[i] = SCREEN_WIDTH * 0.5f + out[i].x * FOCAL * inv;
        sy[i] = SCREEN_HEIGHT * 0.5f - out[i].y * FOCAL * inv;
        sz[i] = flatZ >= 0 ? flatZ : (int)(Z_SCALE * inv);
    }
    for (int i = 1; i + 1 < n; ++i)
        gsKit_prim_triangle_3d(gs, sx[0], sy[0], sz[0], sx[i], sy[i], sz[i],
                               sx[i + 1], sy[i + 1], sz[i + 1], color);
}

static void DrawGround(GSGLOBAL* gs) {
    static float3 cam[33][33];
    for (int z = 0; z <= 32; ++z)
        for (int x = 0; x <= 32; ++x)
            cam[z][x] = ToCamera({ x - 16.0f, 0.0f, z - 16.0f });

    for (int z = 0; z < 32; ++z) {
        for (int x = 0; x < 32; ++x) {
            u64 col = ((x + z) % 2 == 0) ? GS_RGB(0x27, 0xAE, 0x60) : GS_RGB(0x2E, 0xCC, 0x71);
            DrawTriCam(gs, cam[z][x], cam[z][x + 1], cam[z + 1][x + 1], col, Z_GROUND);
            DrawTriCam(gs, cam[z][x], cam[z + 1][x + 1], cam[z + 1][x], col, Z_GROUND);
        }
    }
}

static void DrawCube(GSGLOBAL* gs, float3 pos, float yaw, float3 scale, u64 color, bool lit) {
    float s = sinf(yaw), c = cosf(yaw);
    float3 cam[8];
    for (int i = 0; i < 8; ++i) cam[i] = ToCamera(ToWorld(g_CubeVertices[i], pos, s, c, scale));

    for (int i = 0; i < 6; ++i) {
        const Face& f = g_CubeFaces[i];
        float3 n = { f.normal.x * c - f.normal.z * s, f.normal.y, f.normal.x * s + f.normal.z * c };
        float3 center = { pos.x + n.x * 0.5f * scale.x, pos.y + n.y * 0.5f * scale.y,
                          pos.z + n.z * 0.5f * scale.z };
        if (n.x * (g_Camera.pos.x - center.x) + n.y * (g_Camera.pos.y - center.y) +
            n.z * (g_Camera.pos.z - center.z) <= 0.0f) continue;

        u64 col = color ? color : f.color;
        if (lit) {
            float3 d = { g_LightPos.x - center.x, g_LightPos.y - center.y, g_LightPos.z - center.z };
            float len = sqrtf(d.x * d.x + d.y * d.y + d.z * d.z);
            float dot = len > 0.0001f ? (n.x * d.x + n.y * d.y + n.z * d.z) / len : 0.0f;
            col = Shade(col, Clamp(dot, 0.35f, 1.0f));
        }
        DrawTriCam(gs, cam[f.v[0]], cam[f.v[1]], cam[f.v[2]], col);
        DrawTriCam(gs, cam[f.v[0]], cam[f.v[2]], cam[f.v[3]], col);
    }
}

static float Cross2D(const float3& o, const float3& a, const float3& b) {
    return (a.x - o.x) * (b.z - o.z) - (a.z - o.z) * (b.x - o.x);
}

// Convex hull (on the XZ plane) of 8 points. hull needs room for 17.
static int BuildHull(float3* pts, float3* hull) {
    std::sort(pts, pts + 8, [](const float3& a, const float3& b) {
        return a.x != b.x ? a.x < b.x : a.z < b.z;
    });
    int n = 0;
    for (int i = 0; i < 8; ++i) {
        while (n >= 2 && Cross2D(hull[n - 2], hull[n - 1], pts[i]) <= 0) --n;
        hull[n++] = pts[i];
    }
    for (int i = 6, lower = n + 1; i >= 0; --i) {
        while (n >= lower && Cross2D(hull[n - 2], hull[n - 1], pts[i]) <= 0) --n;
        hull[n++] = pts[i];
    }
    return n - 1;
}

static void DrawShadow(GSGLOBAL* gs, float3 pos, float yaw, float3 scale) {
    float s = sinf(yaw), c = cosf(yaw);
    float3 pts[8];
    for (int i = 0; i < 8; ++i) {
        float3 p = ToWorld(g_CubeVertices[i], pos, s, c, scale);
        if (p.y >= g_LightPos.y - 0.5f) return;
        float t = g_LightPos.y / (g_LightPos.y - fmaxf(p.y, 0.0f));
        pts[i] = { g_LightPos.x + t * (p.x - g_LightPos.x), 0.0f,
                   g_LightPos.z + t * (p.z - g_LightPos.z) };
    }
    float3 hull[17];
    int n = BuildHull(pts, hull);
    for (int i = 0; i < n; ++i) hull[i] = ToCamera(hull[i]);
    for (int i = 1; i + 1 < n; ++i)
        DrawTriCam(gs, hull[0], hull[i], hull[i + 1], GS_SHADOW_COL, Z_SHADOW);
}

static void DrawHudText(GSGLOBAL* gs, int x, int y, const char* text, u64 color) {
    const int scale = 2;
    for (; *text; ++text, x += 6 * scale) {
        for (int row = 0; row < 7; ++row) {
            for (int col = 0; col < 5; ++col) {
                if (!(g_Font[*text & 127][row] & (1 << (4 - col)))) continue;
                float px = (float)(x + col * scale);
                float py = (float)(y + row * scale);
                gsKit_prim_sprite(gs, px, py, px + scale, py + scale, Z_HUD, color);
            }
        }
    }
}

// -----------------------------------------------------------------------------
// Controller (libpad port 0)
// -----------------------------------------------------------------------------
static char g_PadBuf[256] __attribute__((aligned(64)));

static bool InitPad() {
    padInit(0);
    return padPortOpen(0, 0, g_PadBuf) != 0;
}

// The pad starts in digital mode, where the stick bytes are not valid. Ask for
// analog mode once it is ready. This never blocks reading the buttons.
static void ConfigurePad() {
    static bool configured = false;
    int state = padGetState(0, 0);
    if (state == PAD_STATE_DISCONN) configured = false;
    if (configured || (state != PAD_STATE_STABLE && state != PAD_STATE_FINDCTP1)) return;
    if (padInfoMode(0, 0, PAD_MODETABLE, -1) > 0)
        configured = padSetMainMode(0, 0, PAD_MMODE_DUALSHOCK, PAD_MMODE_LOCK) != 0;
}

static float Axis(u8 raw) {
    float v = ((float)raw - 127.5f) / 127.5f;
    const float dead = 0.25f;
    if (fabsf(v) < dead) return 0.0f;
    return (v > 0.0f ? v - dead : v + dead) / (1.0f - dead);
}

static void Update(u32 buttons, u32 pressed, u8 lx, u8 ly, u8 rx, u8 ry, float dt) {
    if (pressed & PAD_SELECT) g_CapFPS = !g_CapFPS;
    if (pressed & PAD_START) {
        g_PlayerPos = SPAWN;
        g_PlayerVelY = 0.0f;
        if (g_CoinsTaken == COIN_COUNT) InitCoins();
    }
    if (pressed & PAD_TRIANGLE) SpawnBouncers();
    if (pressed & PAD_SQUARE) g_BouncerCount = 0;
    if (pressed & PAD_CIRCLE) {
        g_BouncerShadows = !g_BouncerShadows;
        if (g_BouncerShadows) g_Collisions = !g_Collisions;
    }

    if (buttons & PAD_L1) g_CamYaw -= TURN_SPEED * dt;
    if (buttons & PAD_R1) g_CamYaw += TURN_SPEED * dt;
    if (buttons & PAD_UP)    g_CamPitch += PITCH_SPEED * dt;
    if (buttons & PAD_DOWN)  g_CamPitch -= PITCH_SPEED * dt;
    if (buttons & PAD_LEFT)  g_CamDistance -= ZOOM_SPEED * dt;
    if (buttons & PAD_RIGHT) g_CamDistance += ZOOM_SPEED * dt;
    g_CamYaw += Axis(rx) * TURN_SPEED * dt;
    g_CamPitch -= Axis(ry) * PITCH_SPEED * dt; // stick up = pitch up
    g_CamPitch = Clamp(g_CamPitch, 0.05f, 1.4f);
    g_CamDistance = Clamp(g_CamDistance, 2.0f, 20.0f);

    float mx = Axis(lx);
    float my = -Axis(ly);
    float len = sqrtf(mx * mx + my * my);
    if (len > 1.0f) { mx /= len; my /= len; }
    if (len > 0.0f) g_PlayerYaw = g_CamYaw;

    float s = sinf(g_PlayerYaw), c = cosf(g_PlayerYaw);
    g_PlayerPos.x = Clamp(g_PlayerPos.x + (-s * my + c * mx) * MOVE_SPEED * dt, -15.5f, 15.5f);
    g_PlayerPos.z = Clamp(g_PlayerPos.z + ( c * my + s * mx) * MOVE_SPEED * dt, -15.5f, 15.5f);

    const bool wasGrounded = g_IsGrounded;
    if ((buttons & PAD_CROSS) && g_IsGrounded) {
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

    if (!wasGrounded && g_IsGrounded && fallSpeed > 2.0f)
        g_PlayerSquash.v -= fallSpeed * 0.7f;
    UpdateSquash(g_PlayerSquash, g_IsGrounded ? 0.0f : g_PlayerVelY, dt);

    g_CoinSpin += 3.0f * dt;
    for (int i = 0; i < COIN_COUNT; ++i) {
        Coin& coin = g_Coins[i];
        if (!coin.taken && fabsf(g_PlayerPos.x - coin.pos.x) < 0.7f &&
            fabsf(g_PlayerPos.y - coin.pos.y) < 0.8f && fabsf(g_PlayerPos.z - coin.pos.z) < 0.7f) {
            coin.taken = true;
            ++g_CoinsTaken;
        }
    }

    u64 physStart = NowUs();
    UpdateBouncers(dt);
    g_PhysicsSum += (float)(NowUs() - physStart) / 1000.0f;

    g_LightAngle += LIGHT_ORBIT_SPEED * dt;
    g_LightPos.x = 4.0f * cosf(g_LightAngle);
    g_LightPos.z = 4.0f * sinf(g_LightAngle);
    g_LightPos.y = 13.0f + 0.5f * sinf(g_LightAngle * 0.7f);
}

int main() {
    SifInitRpc(0);
    SifLoadModule("rom0:SIO2MAN", 0, NULL);
    SifLoadModule("rom0:PADMAN", 0, NULL);

    InitFont();
    InitStaircase();
    InitCoins();
    InitPad();

    // The default 1 MB one-shot queue overflows (unchecked) at around 800 cubes.
    GSGLOBAL* gs = gsKit_init_global_custom(4 * 1024 * 1024, GS_RENDER_QUEUE_PER_POOLSIZE);
    gs->Mode = GS_MODE_NTSC;
    gs->Interlace = GS_INTERLACED;
    gs->Field = GS_FIELD;
    gs->Width = SCREEN_WIDTH;
    gs->Height = SCREEN_HEIGHT;
    gs->PSM = GS_PSM_CT32;
    gs->PSMZ = GS_PSMZ_24;
    gs->DoubleBuffering = GS_SETTING_ON;
    gs->ZBuffering = GS_SETTING_ON;

    dmaKit_init(D_CTRL_RELE_OFF, D_CTRL_MFD_OFF, D_CTRL_STS_UNSPEC,
            D_CTRL_STD_OFF, 0, 0);
    dmaKit_chan_init(DMA_CHANNEL_GIF);

    gsKit_init_screen(gs);
    gsKit_mode_switch(gs, GS_ONESHOT);

    u32 prevButtons = 0;
    u64 lastTime = NowUs();
    u64 fpsStart = lastTime;
    int frames = 0, fps = 0;
    float workSum = 0.0f, workMs = 0.0f, physicsMs = 0.0f;

    while (true) {
        u64 now = NowUs();
        float dt = fminf((float)(now - lastTime) * 0.000001f, 0.05f);
        lastTime = now;

        if (now - fpsStart >= 500000) {
            fps = (int)(frames * 1000000.0f / (float)(now - fpsStart) + 0.5f);
            workMs = frames ? workSum / frames : 0.0f;
            physicsMs = frames ? g_PhysicsSum / frames : 0.0f;
            g_PhysicsSum = 0.0f;
            workSum = 0.0f;
            frames = 0;
            fpsStart = now;
        }

        struct padButtonStatus pad;
        u32 buttons = 0;
        u8 lx = 128, ly = 128, rx = 128, ry = 128;
        ConfigurePad();
        memset(&pad, 0, sizeof(pad));
        // ok == 0 and a non-zero mode mean the buffer holds a real pad report
        if (padRead(0, 0, &pad) != 0 && pad.ok == 0 && pad.mode != 0) {
            buttons = pad.btns ^ 0xFFFF;
            int type = pad.mode >> 4;
            if (type == PAD_TYPE_DUALSHOCK || type == PAD_TYPE_ANALOG) {
                lx = pad.ljoy_h;
                ly = pad.ljoy_v;
                rx = pad.rjoy_h;
                ry = pad.rjoy_v;
            }
        }
        u32 pressed = buttons & ~prevButtons;
        prevButtons = buttons;

        u64 workStart = now;
        Update(buttons, pressed, lx, ly, rx, ry, dt);

        gsKit_clear(gs, GS_RGB(0xC8, 0xE1, 0xF0));

        g_Camera.pos = {
            g_PlayerPos.x + g_CamDistance * sinf(g_CamYaw) * cosf(g_CamPitch),
            g_PlayerPos.y + g_CamDistance * sinf(g_CamPitch),
            g_PlayerPos.z - g_CamDistance * cosf(g_CamYaw) * cosf(g_CamPitch)
        };
        g_Camera.sY = sinf(-g_CamYaw);   g_Camera.cY = cosf(-g_CamYaw);
        g_Camera.sP = sinf(-g_CamPitch); g_Camera.cP = cosf(-g_CamPitch);

        DrawGround(gs);

        float h = g_PlayerSquash.h, w = 1.0f / sqrtf(h);
        const float3 body = { w, h, w };
        const float3 bodyPos = { g_PlayerPos.x, g_PlayerPos.y - 0.5f + h * 0.5f, g_PlayerPos.z };

        // Strict "greater" test: the first shadow raises a ground pixel to Z_SHADOW,
        // so overlapping shadows fail and don't darken it twice.
        gs->PrimAlphaEnable = GS_SETTING_ON;
        gs->Test->ZTST = 3;
        gsKit_set_test(gs, GS_ATEST_OFF); // re-sends the TEST register
        DrawShadow(gs, bodyPos, g_PlayerYaw, body);
        for (int i = 0; i < TOTAL_STEPS; ++i)
            DrawShadow(gs, g_Platforms[i].pos, 0.0f, g_Platforms[i].scale);
        if (g_BouncerShadows) {
            for (int i = 0; i < g_BouncerCount; ++i) {
                const Bouncer& b = g_Bouncers[i];
                float bh = 2.0f * STRESS_HALF * b.squash.h, bw = 2.0f * STRESS_HALF / sqrtf(b.squash.h);
                DrawShadow(gs, { b.pos.x, b.pos.y - STRESS_HALF + bh * 0.5f, b.pos.z }, 0.0f, { bw, bh, bw });
            }
        }

        gsKit_set_test(gs, GS_ZTEST_ON); // back to greater-or-equal
        gs->PrimAlphaEnable = GS_SETTING_OFF;

        DrawCube(gs, bodyPos, g_PlayerYaw, body, 0, true);
        for (int i = 0; i < TOTAL_STEPS; ++i)
            DrawCube(gs, g_Platforms[i].pos, 0.0f, g_Platforms[i].scale, g_Platforms[i].color, true);
        DrawCube(gs, g_LightPos, 0.0f, { 0.25f, 0.25f, 0.25f }, GS_RGB(255, 255, 0), false);

        for (int i = 0; i < COIN_COUNT; ++i) {
            if (g_Coins[i].taken) continue;
            float3 p = g_Coins[i].pos;
            p.y += 0.1f * sinf(g_CoinSpin + i);
            DrawCube(gs, p, g_CoinSpin, { 0.35f, 0.35f, 0.12f }, GS_RGB(0xFF, 0xD7, 0x00), true);
        }
        for (int i = 0; i < g_BouncerCount; ++i) {
            const Bouncer& b = g_Bouncers[i];
            float bh = 2.0f * STRESS_HALF * b.squash.h, bw = 2.0f * STRESS_HALF / sqrtf(b.squash.h);
            DrawCube(gs, { b.pos.x, b.pos.y - STRESS_HALF + bh * 0.5f, b.pos.z }, 0.0f, { bw, bh, bw }, b.color, true);
        }

        char line[64];
        const u64 black = GS_RGB(0, 0, 0);
        snprintf(line, sizeof(line), "FPS: %d %s", fps, g_CapFPS ? "[60HZ]" : "[UNCAPPED]");
        DrawHudText(gs, 12, 12, line, black);
        snprintf(line, sizeof(line), "COINS: %d/%d%s", g_CoinsTaken, COIN_COUNT,
                 g_CoinsTaken == COIN_COUNT ? " ALL COINS!" : "");
        DrawHudText(gs, 12, 32, line, black);
        snprintf(line, sizeof(line), "CUBES: %d  MS: %.1f  PHYS: %.1f", g_BouncerCount, workMs, physicsMs);
        DrawHudText(gs, 12, 52, line, black);
        snprintf(line, sizeof(line), "SHADOWS: %s  COLLIDE: %s",
                 g_BouncerShadows ? "ON" : "OFF", g_Collisions ? "ON" : "OFF");
        DrawHudText(gs, 12, 72, line, black);
        snprintf(line, sizeof(line), "PAD STATE: %d  MODE: %d", padGetState(0, 0), pad.mode >> 4);
        DrawHudText(gs, 12, 92, line, black);

        gsKit_queue_exec(gs);
        if (g_CapFPS) gsKit_sync_flip(gs);
        else if (!gs->FirstFrame) {
            gsKit_finish(); // wait for drawing, then flip without waiting for vsync
            GS_SET_DISPFB2(gs->ScreenBuffer[gs->ActiveBuffer & 1] / 8192, gs->Width / 64, gs->PSM, 0, 0);
            gs->ActiveBuffer ^= 1;
            gsKit_setactive(gs);
        }

        workSum += (float)(NowUs() - workStart) / 1000.0f;
        ++frames;
    }
    return 0;
}