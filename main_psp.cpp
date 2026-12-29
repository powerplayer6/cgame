// Spiral Staircase Platformer - PSP port (sceGu / sceGum)
//
// Controls
//   Analog nub      move / strafe (the cube snaps to face the camera direction)
//   L / R           orbit the camera around the cube
//   D-pad up/down   camera pitch
//   D-pad left/right zoom in / out
//   Cross           jump
//   Triangle        stress test: spawn 50 bouncing cubes
//   Square          stress test: remove them all
//   Circle          stress test: cycle cube shadows / collisions on and off
//   Start           respawn (resets coins once you have them all)
//   Select          toggle 60 FPS cap (acts when released)
//   Select + Cross  next player skin
//   HOME            quit

#include <pspkernel.h>
#include <pspdisplay.h>
#include <pspctrl.h>
#include <psppower.h>
#include <pspgu.h>
#include <pspgum.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
#include <malloc.h>
#include <algorithm>
#include <initializer_list>

PSP_MODULE_INFO("SpiralStairs", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(THREAD_ATTR_USER | THREAD_ATTR_VFPU);
PSP_HEAP_SIZE_KB(-1024);

#define SCREEN_WIDTH  480
#define SCREEN_HEIGHT 272
#define BUF_WIDTH     512
#define FRAME_BYTES   (BUF_WIDTH * SCREEN_HEIGHT * 4)

// GU colors are 0xAABBGGRR
#define RGB8(r, g, b) (0xFF000000u | ((uint32_t)(b) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(r))

struct float3 { float x, y, z; };
struct Vertex { uint32_t color; float x, y, z; };

#define VERTEX_3D (GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_3D)
#define VERTEX_2D (GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_2D)

static unsigned int __attribute__((aligned(16))) g_List[262144]; // 1 MB

// -----------------------------------------------------------------------------
// Textures (.tex files made by png2tex.py)
// -----------------------------------------------------------------------------
struct TexVertex { float u, v; uint32_t color; float x, y, z; }; // the GU needs this order
#define VERTEX_TEX (GU_TEXTURE_32BITF | GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_3D)

struct Texture { int w, h; void* pixels; };
static Texture g_FaceTexture  = { 0, 0, NULL }; // face.tex
static Texture g_Face2Texture = { 0, 0, NULL }; // face2.tex

// Player skins, in the order Select + Cross cycles through them
struct Skin { uint32_t color; const Texture* face; const char* file; }; // color 0 = per-face colors
static const Skin g_Skins[] = {
    { 0,                       NULL,            NULL        }, // default
    { RGB8(0xE7, 0x72, 0xA6), &g_FaceTexture,  "FACE.TEX"  },
    { RGB8(0xC6, 0xCD, 0xD0), &g_Face2Texture, "FACE2.TEX" }
};
#define SKIN_COUNT ((int)(sizeof(g_Skins) / sizeof(g_Skins[0])))
static int g_Skin = 0;

// name is relative to the folder containing the EBOOT (taken from argv[0])
static bool LoadTexture(const char* program, const char* name, Texture& tex) {
    char path[512];
    const char* slash = program ? strrchr(program, '/') : NULL;
    if (slash) snprintf(path, sizeof(path), "%.*s/%s", (int)(slash - program), program, name);
    else snprintf(path, sizeof(path), "%s", name);

    FILE* f = fopen(path, "rb");
    if (!f) return false;

    uint8_t header[16];
    bool ok = fread(header, 1, sizeof(header), f) == sizeof(header) && memcmp(header, "TEX1", 4) == 0;
    int w = ok ? header[4] | (header[5] << 8) : 0;
    int h = ok ? header[6] | (header[7] << 8) : 0;
    int format = ok ? header[8] | (header[9] << 8) : -1;
    // power-of-two sides, 8..512; the pixels are already in GU_PSM_5650 order
    ok = ok && format == 0 && w >= 8 && h >= 8 && w <= 512 && h <= 512 &&
         (w & (w - 1)) == 0 && (h & (h - 1)) == 0;

    void* pixels = ok ? memalign(16, w * h * 2) : NULL;
    ok = pixels && fread(pixels, 2, w * h, f) == (size_t)(w * h);
    fclose(f);

    if (!ok) { free(pixels); return false; }
    sceKernelDcacheWritebackAll(); // make sure the GPU sees the data
    tex.w = w; tex.h = h; tex.pixels = pixels;
    return true;
}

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

struct Platform { float3 pos; float3 scale; uint32_t color; };

#define TOTAL_STEPS 18
static Platform g_Platforms[TOTAL_STEPS];

#define GROUND_TILES 32
#define GROUND_VERTS (GROUND_TILES * GROUND_TILES * 6)
static Vertex __attribute__((aligned(16))) g_Ground[GROUND_VERTS];

// -----------------------------------------------------------------------------
// Game state
// -----------------------------------------------------------------------------
static const float3 SPAWN = { 3.5f, 0.5f, -2.5f }; // just before the first step

static float3 g_PlayerPos = SPAWN;
static float g_PlayerYaw = 0.0f;
static float g_PlayerVelY = 0.0f;
static bool g_IsGrounded = true;

static float3 g_LightPos = { 4.0f, 13.0f, 0.0f };
static float g_LightAngle = 0.0f;

static float g_CamYaw = 0.0f;
static float g_CamPitch = 0.35f;
static float g_CamDistance = 7.0f;

static bool g_CapFPS = true;
static volatile bool g_Running = true;

static const float MOVE_SPEED = 4.5f;
static const float JUMP_FORCE = 7.0f;
static const float GRAVITY    = -18.0f;
static const float TURN_SPEED = 2.2f;
static const float PITCH_SPEED = 1.2f;
static const float ZOOM_SPEED = 8.0f;
static const float LIGHT_ORBIT_SPEED = 0.8f;

// Squash and stretch: a damped spring on the cube's height (1 = normal)
struct Squash { float h, v; };
static Squash g_PlayerSquash = { 1.0f, 0.0f };

static void UpdateSquash(Squash& q, float velY, float dt) {
    float target = 1.0f + fminf(fabsf(velY) * 0.04f, 0.3f); // stretch with speed
    q.v += ((target - q.h) * 220.0f - q.v * 14.0f) * dt;
    q.h += q.v * dt;
    if (q.h < 0.5f) { q.h = 0.5f; q.v = 0.0f; }
    if (q.h > 1.5f) { q.h = 1.5f; q.v = 0.0f; }
}

// Collectibles
#define COIN_COUNT 10
struct Coin { float3 pos; bool taken; };
static Coin g_Coins[COIN_COUNT];
static int g_CoinsTaken = 0;
static float g_CoinSpin = 0.0f;

// Stress test
#define MAX_STRESS 1000
#define STRESS_STEP 50
#define STRESS_HALF 0.25f
struct Bouncer { float3 pos, vel; Squash squash; uint32_t color; };
static Bouncer g_Bouncers[MAX_STRESS];
static int g_BouncerCount = 0;
static bool g_BouncerShadows = true;
static bool g_Collisions = true;
static float g_PhysicsSum = 0.0f; // ms spent on cube physics, for the HUD

static float Random(float lo, float hi) { return lo + (hi - lo) * (rand() / (float)RAND_MAX); }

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

static void InitCoins() {
    for (int i = 0; i < COIN_COUNT - 1; ++i) { // every other step
        const float3& p = g_Platforms[i * 2 + 1].pos;
        g_Coins[i] = { { p.x, p.y + 0.7f, p.z }, false };
    }
    g_Coins[COIN_COUNT - 1] = { { 0.0f, 0.5f, 0.0f }, false }; // center of the spiral
    g_CoinsTaken = 0;
}

// -----------------------------------------------------------------------------
// HOME button
// -----------------------------------------------------------------------------
static int ExitCallback(int, int, void*) { g_Running = false; return 0; }

static int CallbackThread(SceSize, void*) {
    int id = sceKernelCreateCallback("exit", ExitCallback, NULL);
    sceKernelRegisterExitCallback(id);
    sceKernelSleepThreadCB();
    return 0;
}

static void SetupCallbacks() {
    int th = sceKernelCreateThread("callbacks", CallbackThread, 0x11, 0xFA0, 0, NULL);
    if (th >= 0) sceKernelStartThread(th, 0, NULL);
}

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
    SetChar('F', { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10 });
    SetChar('P', { 0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10 });
    SetChar('S', { 0x0E, 0x11, 0x10, 0x0E, 0x01, 0x11, 0x0E });
    SetChar('C', { 0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E });
    SetChar('A', { 0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 });
    SetChar('U', { 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E });
    SetChar('N', { 0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11 });
    SetChar('E', { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F });
    SetChar('D', { 0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C });
    SetChar(':', { 0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00 });
    SetChar('[', { 0x0E, 0x08, 0x08, 0x08, 0x08, 0x08, 0x0E });
    SetChar(']', { 0x0E, 0x02, 0x02, 0x02, 0x02, 0x02, 0x0E });
    SetChar('B', { 0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E });
    SetChar('I', { 0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E });
    SetChar('L', { 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F });
    SetChar('M', { 0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11 });
    SetChar('O', { 0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E });
    SetChar('Q', { 0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D });
    SetChar('R', { 0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11 });
    SetChar('T', { 0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04 });
    SetChar('/', { 0x01, 0x01, 0x02, 0x04, 0x08, 0x10, 0x10 });
    SetChar('+', { 0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00 });
    SetChar('-', { 0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00 });
    SetChar('.', { 0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C });
    SetChar('G', { 0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F });
    SetChar('H', { 0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 });
    SetChar('W', { 0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A });
    SetChar('Y', { 0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04 });
    SetChar('X', { 0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11 });
    SetChar('!', { 0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x04 });
}

// Each lit font pixel becomes a 2x2 sprite. All sprites go in one draw call.
static void DrawText(int x, int y, const char* text, uint32_t color) {
    const int scale = 2;
    int count = 0;
    for (const char* t = text; *t; ++t)
        for (int row = 0; row < 7; ++row)
            count += __builtin_popcount(g_Font[*t & 127][row]) * 2;
    if (count == 0) return;

    Vertex* v = (Vertex*)sceGuGetMemory(count * sizeof(Vertex));
    int n = 0;
    for (const char* t = text; *t; ++t, x += 6 * scale) {
        for (int row = 0; row < 7; ++row) {
            for (int col = 0; col < 5; ++col) {
                if (!(g_Font[*t & 127][row] & (1 << (4 - col)))) continue;
                float px = (float)(x + col * scale);
                float py = (float)(y + row * scale);
                v[n++] = { color, px, py, 0.0f };
                v[n++] = { color, px + scale, py + scale, 0.0f };
            }
        }
    }
    sceGuDrawArray(GU_SPRITES, VERTEX_2D, n, 0, v);
}

// -----------------------------------------------------------------------------
// Scene setup
// -----------------------------------------------------------------------------
static void InitStaircase() {
    const float radius = 3.5f;
    float angle = 0.0f;
    float height = 0.225f;
    for (int i = 0; i < TOTAL_STEPS; ++i) {
        g_Platforms[i].pos = { radius * cosf(angle), height, radius * sinf(angle) };
        g_Platforms[i].scale = { 1.2f, 0.45f, 1.2f };
        g_Platforms[i].color = RGB8(200 - i * 8, 100 + i * 8, 220 - i * 5);
        angle += 0.45f;
        height += 0.45f;
    }
}

// The ground never changes, so build it once.
static void InitGround() {
    int n = 0;
    for (int z = 0; z < GROUND_TILES; ++z) {
        for (int x = 0; x < GROUND_TILES; ++x) {
            uint32_t color = ((x + z) % 2 == 0) ? RGB8(0x27, 0xAE, 0x60) : RGB8(0x2E, 0xCC, 0x71);
            float x0 = (float)x - 16.0f, x1 = x0 + 1.0f;
            float z0 = (float)z - 16.0f, z1 = z0 + 1.0f;
            g_Ground[n++] = { color, x0, 0.0f, z0 };
            g_Ground[n++] = { color, x1, 0.0f, z0 };
            g_Ground[n++] = { color, x1, 0.0f, z1 };
            g_Ground[n++] = { color, x0, 0.0f, z0 };
            g_Ground[n++] = { color, x1, 0.0f, z1 };
            g_Ground[n++] = { color, x0, 0.0f, z1 };
        }
    }
    sceKernelDcacheWritebackAll(); // make sure the GPU sees the data
}

static void InitGraphics() {
    sceGuInit();
    sceGuStart(GU_DIRECT, g_List);
    // VRAM layout: draw buffer, display buffer, depth buffer
    sceGuDrawBuffer(GU_PSM_8888, (void*)0, BUF_WIDTH);
    sceGuDispBuffer(SCREEN_WIDTH, SCREEN_HEIGHT, (void*)FRAME_BYTES, BUF_WIDTH);
    sceGuDepthBuffer((void*)(FRAME_BYTES * 2), BUF_WIDTH);
    sceGuOffset(2048 - SCREEN_WIDTH / 2, 2048 - SCREEN_HEIGHT / 2);
    sceGuViewport(2048, 2048, SCREEN_WIDTH, SCREEN_HEIGHT);
    sceGuDepthRange(65535, 0);
    sceGuDepthFunc(GU_GEQUAL);
    sceGuScissor(0, 0, SCREEN_WIDTH, SCREEN_HEIGHT);
    sceGuEnable(GU_SCISSOR_TEST);
    sceGuEnable(GU_CLIP_PLANES);
    sceGuDisable(GU_CULL_FACE);
    sceGuDisable(GU_TEXTURE_2D);
    sceGuShadeModel(GU_SMOOTH);
    sceGuFinish();
    sceGuSync(0, 0);
    sceDisplayWaitVblankStart();
    sceGuDisplay(GU_TRUE);
}

static float3 SetCamera() {
    float3 eye = {
        g_PlayerPos.x + g_CamDistance * sinf(g_CamYaw) * cosf(g_CamPitch),
        g_PlayerPos.y + g_CamDistance * sinf(g_CamPitch),
        g_PlayerPos.z - g_CamDistance * cosf(g_CamYaw) * cosf(g_CamPitch)
    };
    ScePspFVector3 e = { eye.x, eye.y, eye.z };
    ScePspFVector3 c = { g_PlayerPos.x, g_PlayerPos.y, g_PlayerPos.z };
    ScePspFVector3 up = { 0.0f, 1.0f, 0.0f };
    // The original game is left-handed, so mirror X to keep left and right the same.
    ScePspFVector3 mirror = { -1.0f, 1.0f, 1.0f };

    sceGumMatrixMode(GU_PROJECTION);
    sceGumLoadIdentity();
    sceGumPerspective(65.0f, 16.0f / 9.0f, 0.3f, 100.0f);
    sceGumScale(&mirror);

    sceGumMatrixMode(GU_VIEW);
    sceGumLoadIdentity();
    sceGumLookAt(&e, &c, &up);

    sceGumMatrixMode(GU_MODEL);
    sceGumLoadIdentity(); // all vertices are already in world space
    return eye;
}

// -----------------------------------------------------------------------------
// Rendering
// -----------------------------------------------------------------------------
static float3 ToWorld(float3 v, float3 pos, float s, float c, float3 scale) {
    v.x *= scale.x; v.y *= scale.y; v.z *= scale.z;
    return { v.x * c - v.z * s + pos.x, v.y + pos.y, v.x * s + v.z * c + pos.z };
}

static uint32_t Shade(uint32_t color, float intensity) {
    return RGB8((int)((color & 0xFF) * intensity),
                (int)(((color >> 8) & 0xFF) * intensity),
                (int)(((color >> 16) & 0xFF) * intensity));
}

// color == 0 uses the per-face colors. lit == false draws flat color.
// face, if given and loaded, is drawn on the front side.
static void DrawCube(float3 pos, float yaw, float3 scale, uint32_t color, bool lit,
                     const Texture* face = NULL) {
    float s = sinf(yaw), c = cosf(yaw);
    float3 w[8];
    for (int i = 0; i < 8; ++i) w[i] = ToWorld(g_CubeVertices[i], pos, s, c, scale);

    Vertex* v = (Vertex*)sceGuGetMemory(36 * sizeof(Vertex));
    int n = 0;
    for (int i = 0; i < 6; ++i) {
        const Face& f = g_CubeFaces[i];
        uint32_t col = color ? color : f.color;
        const bool textured = face && face->pixels && i == 1; // 1 = front (+Z)
        if (textured) col = RGB8(255, 255, 255); // don't tint the picture pink

        if (lit) {
            float3 nrm = { f.normal.x * c - f.normal.z * s, f.normal.y,
                           f.normal.x * s + f.normal.z * c };
            float3 d = { g_LightPos.x - (pos.x + nrm.x * 0.5f * scale.x),
                         g_LightPos.y - (pos.y + nrm.y * 0.5f * scale.y),
                         g_LightPos.z - (pos.z + nrm.z * 0.5f * scale.z) };
            float len = sqrtf(d.x * d.x + d.y * d.y + d.z * d.z);
            float dot = len > 0.0001f ? (nrm.x * d.x + nrm.y * d.y + nrm.z * d.z) / len : 0.0f;
            col = Shade(col, fmaxf(0.35f, fminf(1.0f, dot)));
        }

        static const int order[6] = { 0, 1, 2, 0, 2, 3 };
        if (textured) {
            // texture corners matching the front face's vertex order
            static const float uv[4][2] = { {0, 1}, {1, 1}, {1, 0}, {0, 0} };
            TexVertex* t = (TexVertex*)sceGuGetMemory(6 * sizeof(TexVertex));
            for (int k = 0; k < 6; ++k) {
                const float3& p = w[f.v[order[k]]];
                t[k] = { uv[order[k]][0], uv[order[k]][1], col, p.x, p.y, p.z };
            }
            sceGuEnable(GU_TEXTURE_2D);
            sceGuTexMode(GU_PSM_5650, 0, 0, 0); // not swizzled
            sceGuTexImage(0, face->w, face->h, face->w, face->pixels);
            sceGuTexFlush(); // the image may differ from the last one drawn
            sceGuTexFunc(GU_TFX_MODULATE, GU_TCC_RGB); // texture x lighting
            sceGuTexFilter(GU_NEAREST, GU_NEAREST);
            sceGuTexScale(1.0f, 1.0f);
            sceGuTexOffset(0.0f, 0.0f);
            sceGumDrawArray(GU_TRIANGLES, VERTEX_TEX, 6, 0, t);
            sceGuDisable(GU_TEXTURE_2D);
            continue;
        }
        for (int k = 0; k < 6; ++k) {
            const float3& p = w[f.v[order[k]]];
            v[n++] = { col, p.x, p.y, p.z };
        }
    }
    sceGumDrawArray(GU_TRIANGLES, VERTEX_3D, n, 0, v);
}

// All bouncing cubes go in one draw call. They never rotate, so only the faces
// turned towards the camera are generated (at most 3 of 6).
static void DrawBouncers(float3 eye) {
    if (g_BouncerCount == 0) return;

    float len = sqrtf(g_LightPos.x * g_LightPos.x + g_LightPos.y * g_LightPos.y +
                      g_LightPos.z * g_LightPos.z);
    float light[6];
    for (int f = 0; f < 6; ++f) {
        const float3& n = g_CubeFaces[f].normal;
        float dot = (n.x * g_LightPos.x + n.y * g_LightPos.y + n.z * g_LightPos.z) / len;
        light[f] = fmaxf(0.35f, fminf(1.0f, dot));
    }

    Vertex* v = (Vertex*)sceGuGetMemory(g_BouncerCount * 18 * sizeof(Vertex));
    int n = 0;
    for (int i = 0; i < g_BouncerCount; ++i) {
        const Bouncer& b = g_Bouncers[i];
        float height = 2.0f * STRESS_HALF * b.squash.h;
        float width = 2.0f * STRESS_HALF / sqrtf(b.squash.h); // keeps the volume
        float3 pos = { b.pos.x, b.pos.y - STRESS_HALF + height * 0.5f, b.pos.z };

        const bool visible[6] = {
            eye.z < pos.z - width * 0.5f,  eye.z > pos.z + width * 0.5f,
            eye.x < pos.x - width * 0.5f,  eye.x > pos.x + width * 0.5f,
            eye.y < pos.y - height * 0.5f, eye.y > pos.y + height * 0.5f
        };

        int faces = 0;
        for (int f = 0; f < 6 && faces < 3; ++f) {
            if (!visible[f]) continue;
            ++faces;
            uint32_t col = Shade(b.color, light[f]);
            static const int order[6] = { 0, 1, 2, 0, 2, 3 };
            for (int k = 0; k < 6; ++k) {
                const float3& c = g_CubeVertices[g_CubeFaces[f].v[order[k]]];
                v[n++] = { col, pos.x + c.x * width, pos.y + c.y * height, pos.z + c.z * width };
            }
        }
    }
    if (n) sceGumDrawArray(GU_TRIANGLES, VERTEX_3D, n, 0, v);
}

// Gradient from deep blue down to the fog color at the horizon
static void DrawSky(uint32_t horizonColor) {
    float horizon = SCREEN_HEIGHT * 0.5f - 213.5f * tanf(g_CamPitch); // 65 degree FOV
    if (horizon <= 0.0f) return; // looking down too steeply to see sky

    uint32_t top = RGB8(0x3A, 0x7B, 0xD5);
    Vertex* v = (Vertex*)sceGuGetMemory(4 * sizeof(Vertex));
    v[0] = { top, 0.0f, horizon - 150.0f, 0.0f };
    v[1] = { top, (float)SCREEN_WIDTH, horizon - 150.0f, 0.0f };
    v[2] = { horizonColor, 0.0f, horizon, 0.0f };
    v[3] = { horizonColor, (float)SCREEN_WIDTH, horizon, 0.0f };
    sceGuDrawArray(GU_TRIANGLE_STRIP, VERTEX_2D, 4, 0, v);
}

static float Cross(const float3& o, const float3& a, const float3& b) {
    return (a.x - o.x) * (b.z - o.z) - (a.z - o.z) * (b.x - o.x);
}

// Convex hull (on the XZ plane) of 8 points. hull needs room for 17.
static int BuildHull(float3* pts, float3* hull) {
    std::sort(pts, pts + 8, [](const float3& a, const float3& b) {
        return a.x != b.x ? a.x < b.x : a.z < b.z;
    });

    int n = 0;
    for (int i = 0; i < 8; ++i) {               // lower chain
        while (n >= 2 && Cross(hull[n - 2], hull[n - 1], pts[i]) <= 0) --n;
        hull[n++] = pts[i];
    }
    for (int i = 6, lower = n + 1; i >= 0; --i) { // upper chain
        while (n >= lower && Cross(hull[n - 2], hull[n - 1], pts[i]) <= 0) --n;
        hull[n++] = pts[i];
    }
    --n; // last point repeats the first
    return n;
}

// Project the cube's corners from the light onto y = 0 and fill their convex hull.
static void DrawShadow(float3 pos, float yaw, float3 scale) {
    float s = sinf(yaw), c = cosf(yaw);
    float3 pts[8];
    for (int i = 0; i < 8; ++i) {
        float3 p = ToWorld(g_CubeVertices[i], pos, s, c, scale);
        if (p.y >= g_LightPos.y - 0.5f) return; // at or above the light: no shadow
        float t = g_LightPos.y / (g_LightPos.y - fmaxf(p.y, 0.0f));
        pts[i] = { g_LightPos.x + t * (p.x - g_LightPos.x), 0.0f,
                   g_LightPos.z + t * (p.z - g_LightPos.z) };
    }

    float3 hull[17];
    int n = BuildHull(pts, hull);
    if (n < 3) return;

    Vertex* v = (Vertex*)sceGuGetMemory(n * sizeof(Vertex));
    for (int i = 0; i < n; ++i) v[i] = { 0x8C000000u, hull[i].x, 0.0f, hull[i].z };
    sceGumDrawArray(GU_TRIANGLE_FAN, VERTEX_3D, n, 0, v);
}

// Shadows for every bouncing cube, batched into one draw call
static void DrawBouncerShadows() {
    if (!g_BouncerShadows || g_BouncerCount == 0) return;

    // a hull of 8 points is at most 6 triangles
    Vertex* v = (Vertex*)sceGuGetMemory(g_BouncerCount * 18 * sizeof(Vertex));
    int total = 0;
    for (int i = 0; i < g_BouncerCount; ++i) {
        const Bouncer& b = g_Bouncers[i];
        float height = 2.0f * STRESS_HALF * b.squash.h;
        float width = 2.0f * STRESS_HALF / sqrtf(b.squash.h);
        float bottom = b.pos.y - STRESS_HALF;

        float3 pts[8];
        for (int k = 0; k < 8; ++k) {
            const float3& c = g_CubeVertices[k];
            float x = b.pos.x + c.x * width;
            float y = bottom + (c.y + 0.5f) * height;
            float z = b.pos.z + c.z * width;
            float t = g_LightPos.y / (g_LightPos.y - fminf(y, g_LightPos.y - 0.5f));
            pts[k] = { g_LightPos.x + t * (x - g_LightPos.x), 0.0f,
                       g_LightPos.z + t * (z - g_LightPos.z) };
        }

        float3 hull[17];
        int n = BuildHull(pts, hull);
        for (int k = 1; k + 1 < n; ++k) {
            v[total++] = { 0x8C000000u, hull[0].x, 0.0f, hull[0].z };
            v[total++] = { 0x8C000000u, hull[k].x, 0.0f, hull[k].z };
            v[total++] = { 0x8C000000u, hull[k + 1].x, 0.0f, hull[k + 1].z };
        }
    }
    if (total) sceGumDrawArray(GU_TRIANGLES, VERTEX_3D, total, 0, v);
}

static void RenderFrame(int fps, int baseFps, float workMs, float physicsMs) {
    sceGuStart(GU_DIRECT, g_List);
    const uint32_t haze = RGB8(0xC8, 0xE1, 0xF0);
    sceGuClearColor(haze & 0x00FFFFFF); // alpha (= stencil) 0
    sceGuClearDepth(0);
    sceGuClearStencil(0);
    sceGuClear(GU_COLOR_BUFFER_BIT | GU_DEPTH_BUFFER_BIT | GU_STENCIL_BUFFER_BIT);
    sceGuDisable(GU_DEPTH_TEST);
    DrawSky(haze);
    float3 eye = SetCamera();
    sceGuFog(g_CamDistance + 5.0f, g_CamDistance + 26.0f, haze & 0x00FFFFFF);
    sceGuEnable(GU_FOG);

    // 1. Ground, marking its pixels with stencil = 1
    sceGuEnable(GU_DEPTH_TEST);
    sceGuEnable(GU_STENCIL_TEST);
    sceGuStencilFunc(GU_ALWAYS, 1, 0xFF);
    sceGuStencilOp(GU_KEEP, GU_KEEP, GU_REPLACE);
    sceGumDrawArray(GU_TRIANGLES, VERTEX_3D, GROUND_VERTS, 0, g_Ground);

    // 2. Shadows: only on ground pixels, and only darkened once each
    sceGuDisable(GU_DEPTH_TEST); // they lie flat on the ground; avoids z-fighting
    sceGuStencilFunc(GU_EQUAL, 1, 0xFF);
    sceGuStencilOp(GU_KEEP, GU_KEEP, GU_INCR);
    sceGuEnable(GU_BLEND);
    sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
    float h = g_PlayerSquash.h, w = 1.0f / sqrtf(h);
    const float3 body = { w, h, w };
    const float3 bodyPos = { g_PlayerPos.x, g_PlayerPos.y - 0.5f + h * 0.5f, g_PlayerPos.z };
    DrawShadow(bodyPos, g_PlayerYaw, body);
    for (int i = 0; i < TOTAL_STEPS; ++i)
        DrawShadow(g_Platforms[i].pos, 0.0f, g_Platforms[i].scale);
    DrawBouncerShadows();
    sceGuDisable(GU_BLEND);
    sceGuDisable(GU_STENCIL_TEST);

    // 3. Solid objects
    sceGuEnable(GU_DEPTH_TEST);
    DrawCube(bodyPos, g_PlayerYaw, body, g_Skins[g_Skin].color, true, g_Skins[g_Skin].face);
    for (int i = 0; i < TOTAL_STEPS; ++i)
        DrawCube(g_Platforms[i].pos, 0.0f, g_Platforms[i].scale, g_Platforms[i].color, true);
    const float3 lightSize = { 0.25f, 0.25f, 0.25f };
    DrawCube(g_LightPos, 0.0f, lightSize, RGB8(255, 255, 0), false);

    const float3 coinSize = { 0.35f, 0.35f, 0.12f };
    for (int i = 0; i < COIN_COUNT; ++i) {
        if (g_Coins[i].taken) continue;
        float3 p = g_Coins[i].pos;
        p.y += 0.1f * sinf(g_CoinSpin + i);
        DrawCube(p, g_CoinSpin, coinSize, RGB8(0xFF, 0xD7, 0x00), true);
    }
    DrawBouncers(eye);
    sceGuDisable(GU_FOG);

    // 4. HUD
    sceGuDisable(GU_DEPTH_TEST);
    char text[64];
    const uint32_t black = RGB8(0, 0, 0);
    snprintf(text, sizeof(text), "FPS: %d %s", fps, g_CapFPS ? "[CAP]" : "[UNCAPPED]");
    DrawText(8, 8, text, black);
    snprintf(text, sizeof(text), "COINS: %d/%d%s", g_CoinsTaken, COIN_COUNT,
             g_CoinsTaken == COIN_COUNT ? " ALL COINS!" : "");
    DrawText(8, 26, text, black);
    snprintf(text, sizeof(text), "CUBES: %d  MS: %.1f  PHYS: %.1f", g_BouncerCount, workMs,
             physicsMs);
    DrawText(8, 44, text, black);
    if (g_BouncerCount > 0 && baseFps > 0) {
        snprintf(text, sizeof(text), "FPS CHANGE: %+d", fps - baseFps);
        DrawText(8, 62, text, black);
    }
    snprintf(text, sizeof(text), "SHADOWS: %s  COLLIDE: %s", g_BouncerShadows ? "ON" : "OFF",
             g_Collisions ? "ON" : "OFF");
    DrawText(8, 80, text, black);
    const Skin& skin = g_Skins[g_Skin];
    if (skin.face && !skin.face->pixels) {
        snprintf(text, sizeof(text), "NO %s", skin.file);
        DrawText(8, 98, text, black);
    }
    DrawText(8, SCREEN_HEIGHT - 22, "TRI: +50  SQUARE: CLEAR  O: MODE", black);

    sceGuFinish();
    sceGuSync(0, 0);
}

// -----------------------------------------------------------------------------
// Game logic
// -----------------------------------------------------------------------------
static void ResolvePlatformCollisions() {
    const float half = 0.5f; // player half size

    for (int i = 0; i < TOTAL_STEPS; ++i) {
        const Platform& pl = g_Platforms[i];
        float hx = pl.scale.x * 0.5f, hy = pl.scale.y * 0.5f, hz = pl.scale.z * 0.5f;

        // penetration depth on each axis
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

// Nub reads 0..255 with the center near 128. Returns -1..1 with a dead zone.
static float Axis(unsigned char raw) {
    float v = ((float)raw - 127.5f) / 127.5f;
    const float dead = 0.25f;
    if (fabsf(v) < dead) return 0.0f;
    return (v > 0.0f ? v - dead : v + dead) / (1.0f - dead);
}

static float Clamp(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

static void Update(const SceCtrlData& pad, unsigned int pressed, float dt) {
    // Select + Cross changes skin. Select alone toggles the FPS cap on release,
    // so that starting the combo doesn't toggle it too.
    static bool comboUsed = false;
    static bool selectWasDown = false;
    const bool selectDown = (pad.Buttons & PSP_CTRL_SELECT) != 0;
    if (selectDown && (pad.Buttons & PSP_CTRL_CROSS) &&
        (pressed & (PSP_CTRL_SELECT | PSP_CTRL_CROSS))) {
        g_Skin = (g_Skin + 1) % SKIN_COUNT;
        comboUsed = true;
    }
    if (!selectDown && selectWasDown && !comboUsed) g_CapFPS = !g_CapFPS;
    // stays set until both are let go, so releasing Select first doesn't cause a jump
    if (!selectDown && !(pad.Buttons & PSP_CTRL_CROSS)) comboUsed = false;
    selectWasDown = selectDown;
    if (pressed & PSP_CTRL_START) {
        g_PlayerPos = SPAWN;
        g_PlayerVelY = 0.0f;
        if (g_CoinsTaken == COIN_COUNT) InitCoins();
    }
    if (pressed & PSP_CTRL_TRIANGLE) SpawnBouncers();
    if (pressed & PSP_CTRL_SQUARE) g_BouncerCount = 0;
    if (pressed & PSP_CTRL_CIRCLE) {
        // cycles through all four combinations
        g_BouncerShadows = !g_BouncerShadows;
        if (g_BouncerShadows) g_Collisions = !g_Collisions;
    }
    const bool wasGrounded = g_IsGrounded;

    // Camera
    if (pad.Buttons & PSP_CTRL_LTRIGGER) g_CamYaw -= TURN_SPEED * dt;
    if (pad.Buttons & PSP_CTRL_RTRIGGER) g_CamYaw += TURN_SPEED * dt;
    if (pad.Buttons & PSP_CTRL_UP)    g_CamPitch += PITCH_SPEED * dt;
    if (pad.Buttons & PSP_CTRL_DOWN)  g_CamPitch -= PITCH_SPEED * dt;
    if (pad.Buttons & PSP_CTRL_LEFT)  g_CamDistance -= ZOOM_SPEED * dt;
    if (pad.Buttons & PSP_CTRL_RIGHT) g_CamDistance += ZOOM_SPEED * dt;
    g_CamPitch = Clamp(g_CamPitch, 0.05f, 1.4f);
    g_CamDistance = Clamp(g_CamDistance, 2.0f, 20.0f);

    // Movement
    float mx = Axis(pad.Lx);
    float my = -Axis(pad.Ly); // up is positive
    float len = sqrtf(mx * mx + my * my);
    if (len > 1.0f) { mx /= len; my /= len; }

    // L/R only orbit the camera; moving turns the cube to face where the camera looks
    if (len > 0.0f) g_PlayerYaw = g_CamYaw;

    float s = sinf(g_PlayerYaw), c = cosf(g_PlayerYaw);
    g_PlayerPos.x += (-s * my + c * mx) * MOVE_SPEED * dt;
    g_PlayerPos.z += ( c * my + s * mx) * MOVE_SPEED * dt;
    g_PlayerPos.x = Clamp(g_PlayerPos.x, -15.5f, 15.5f);
    g_PlayerPos.z = Clamp(g_PlayerPos.z, -15.5f, 15.5f);

    // Jump and gravity
    if ((pad.Buttons & PSP_CTRL_CROSS) && !selectDown && !comboUsed && g_IsGrounded) {
        g_PlayerVelY = JUMP_FORCE;
        g_IsGrounded = false;
        g_PlayerSquash.v += 3.0f;
    }
    g_PlayerVelY += GRAVITY * dt;
    g_PlayerPos.y += g_PlayerVelY * dt;
    const float fallSpeed = -g_PlayerVelY; // before collisions zero it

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
    SceInt64 physicsStart = sceKernelGetSystemTimeWide();
    UpdateBouncers(dt);
    g_PhysicsSum += (float)(sceKernelGetSystemTimeWide() - physicsStart) * 0.001f;

    // Orbiting light, kept above the top step so every shadow is valid
    g_LightAngle += LIGHT_ORBIT_SPEED * dt;
    g_LightPos.x = 4.0f * cosf(g_LightAngle);
    g_LightPos.z = 4.0f * sinf(g_LightAngle);
    g_LightPos.y = 13.0f + 0.5f * sinf(g_LightAngle * 0.7f);
}

int main(int argc, char* argv[]) {
    SetupCallbacks();
    scePowerSetClockFrequency(333, 333, 166); // full speed

    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);

    InitFont();
    InitStaircase();
    InitCoins();
    InitGround();
    InitGraphics();
    const char* program = argc > 0 ? argv[0] : NULL;
    LoadTexture(program, "assets/textures/face.tex", g_FaceTexture);
    LoadTexture(program, "assets/textures/face2.tex", g_Face2Texture);

    SceInt64 last = sceKernelGetSystemTimeWide();
    SceInt64 fpsStart = last;
    int frames = 0, fps = 0;
    int baseFps[2] = { 0, 0 };   // FPS with no extra cubes: [uncapped, capped]
    float workMs = 0.0f, workSum = 0.0f, physicsMs = 0.0f;
    bool mixed = true;           // skip baseline if settings changed mid-interval
    unsigned int previousButtons = 0;

    while (g_Running) {
        SceInt64 now = sceKernelGetSystemTimeWide(); // microseconds
        float dt = fminf((float)(now - last) * 0.000001f, 0.05f);
        last = now;

        if (now - fpsStart >= 500000) {
            fps = (int)(frames * 1000000.0f / (float)(now - fpsStart) + 0.5f);
            workMs = frames ? workSum / frames : 0.0f;
            if (!mixed && g_BouncerCount == 0) baseFps[g_CapFPS] = fps;
            mixed = false;
            physicsMs = frames ? g_PhysicsSum / frames : 0.0f;
            g_PhysicsSum = 0.0f;
            workSum = 0.0f;
            frames = 0;
            fpsStart = now;
        }

        SceCtrlData pad;
        sceCtrlPeekBufferPositive(&pad, 1); // Peek does not wait for vblank
        unsigned int pressed = pad.Buttons & ~previousButtons;
        previousButtons = pad.Buttons;

        const bool capBefore = g_CapFPS;
        if (pressed & (PSP_CTRL_TRIANGLE | PSP_CTRL_SQUARE | PSP_CTRL_CIRCLE)) mixed = true;

        SceInt64 workStart = sceKernelGetSystemTimeWide();
        Update(pad, pressed, dt);
        if (g_CapFPS != capBefore) mixed = true;
        RenderFrame(fps, baseFps[g_CapFPS], workMs, physicsMs);
        workSum += (float)(sceKernelGetSystemTimeWide() - workStart) * 0.001f;

        if (g_CapFPS) sceDisplayWaitVblankStart();
        sceGuSwapBuffers();
        ++frames;
    }

    sceGuTerm();
    sceKernelExitGame();
    return 0;
}