// Spiral Staircase Platformer - Nintendo DS port (libnds, BlocksDS)
//
//   D-pad        move (the cube snaps to face the camera direction)
//   L / R        turn camera and cube
//   B            jump
//   X / Y        spawn 20 bouncing cubes (max 200) / clear them
//   A            cycle cube shadows / collisions
//   Start        respawn (resets coins once you have them all)
//   Touch        zoom buttons; swipe in the lower area to orbit the camera
//
// Top screen: 3D world. Bottom screen: HUD and touch controls.

#include <nds.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct float3 { float x, y, z; };
struct Color { uint8_t r, g, b; };

// ---------------------------------------------------------------------------
// The DS vertex format only covers -8..8, so the world is drawn at 1/4 size.
// Physics for the many cubes uses 20.12 fixed point (the DS has no FPU).
// ---------------------------------------------------------------------------
#define WORLD_SCALE 0.25f
typedef int32_t fx;
#define FX(v) ((fx)((v) * 4096.0f))

static inline v16 V(float v) { return floattov16(v * WORLD_SCALE); }
static inline v16 VF(fx v) { return (v16)(v >> 2); } // fixed point -> scaled vertex

static const float3 CUBE[8] = {
    {-0.5f, -0.5f, -0.5f}, { 0.5f, -0.5f, -0.5f}, { 0.5f,  0.5f, -0.5f}, {-0.5f,  0.5f, -0.5f},
    {-0.5f, -0.5f,  0.5f}, { 0.5f, -0.5f,  0.5f}, { 0.5f,  0.5f,  0.5f}, {-0.5f,  0.5f,  0.5f}
};
struct Face { int v[4]; float3 n; Color color; };
static const Face FACES[6] = {
    { {0, 1, 2, 3}, { 0,  0, -1}, {0xE7, 0x4C, 0x3C} }, // back
    { {5, 4, 7, 6}, { 0,  0,  1}, {0x2E, 0xCC, 0x71} }, // front
    { {4, 0, 3, 7}, {-1,  0,  0}, {0x34, 0x98, 0xDB} }, // left
    { {1, 5, 6, 2}, { 1,  0,  0}, {0xF1, 0xC4, 0x0F} }, // right
    { {4, 5, 1, 0}, { 0, -1,  0}, {0x9B, 0x59, 0xB6} }, // bottom
    { {3, 2, 6, 7}, { 0,  1,  0}, {0xE6, 0x7E, 0x22} }  // top
};

#define TOTAL_STEPS 18
struct Platform { float3 pos, size; Color color; };
static Platform g_Steps[TOTAL_STEPS];

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------
static const float3 SPAWN = { 3.5f, 0.5f, -2.5f };
static float3 g_Pos = SPAWN;
static float g_Yaw = 0.0f, g_VelY = 0.0f;
static bool g_Grounded = true;
static float g_Squash = 1.0f, g_SquashVel = 0.0f;

static float g_CamYaw = 0.0f, g_CamPitch = 0.4f, g_CamDist = 8.0f;
static float3 g_Eye;
static float3 g_Light = { 4.0f, 13.0f, 0.0f };
static float g_LightAngle = 0.0f;

#define COIN_COUNT 10
struct Coin { float3 pos; bool taken; };
static Coin g_Coins[COIN_COUNT];
static int g_CoinsTaken = 0;
static float g_Spin = 0.0f;

#define MAX_CUBES 200
#define CUBE_STEP 20
#define HALF FX(0.25f)
struct Bouncer { fx x, y, z, vx, vy, vz, h, hv; int color; };
static Bouncer g_Cubes[MAX_CUBES];
static int g_CubeCount = 0;
static bool g_Shadows = true, g_Collide = true;

struct Box { fx x, y, z, hx, hy, hz; };
static Box g_StepBoxes[TOTAL_STEPS];

static volatile int g_Vblanks = 0;
static void OnVblank() { g_Vblanks = g_Vblanks + 1; }

static float Clamp(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
static fx RandomFx(fx lo, fx hi) { return lo + rand() % (hi - lo + 1); }

// ---------------------------------------------------------------------------
// Setup
// ---------------------------------------------------------------------------
static void InitLevel() {
    float angle = 0.0f, height = 0.225f;
    for (int i = 0; i < TOTAL_STEPS; ++i, angle += 0.45f, height += 0.45f) {
        Platform& p = g_Steps[i];
        p.pos = { 3.5f * cosf(angle), height, 3.5f * sinf(angle) };
        p.size = { 1.2f, 0.45f, 1.2f };
        p.color = { (uint8_t)(200 - i * 8), (uint8_t)(100 + i * 8), (uint8_t)(220 - i * 5) };
        g_StepBoxes[i] = { FX(p.pos.x), FX(p.pos.y), FX(p.pos.z), FX(0.6f), FX(0.225f), FX(0.6f) };
    }
}

static void InitCoins() {
    for (int i = 0; i < COIN_COUNT - 1; ++i) {
        const float3& p = g_Steps[i * 2 + 1].pos;
        g_Coins[i] = { { p.x, p.y + 0.7f, p.z }, false };
    }
    g_Coins[COIN_COUNT - 1] = { { 0.0f, 0.5f, 0.0f }, false };
    g_CoinsTaken = 0;
}

static void SpawnCubes() {
    for (int i = 0; i < CUBE_STEP && g_CubeCount < MAX_CUBES; ++i) {
        Bouncer& b = g_Cubes[g_CubeCount++];
        b.x = RandomFx(FX(-12), FX(12));
        b.y = RandomFx(FX(3), FX(10));
        b.z = RandomFx(FX(-12), FX(12));
        b.vx = RandomFx(FX(-2), FX(2));
        b.vy = 0;
        b.vz = RandomFx(FX(-2), FX(2));
        b.h = FX(1);
        b.hv = 0;
        b.color = rand() % 6;
    }
}

// ---------------------------------------------------------------------------
// Cube physics (fixed point)
// ---------------------------------------------------------------------------
static void CollideArena(Bouncer& b) {
    const fx wall = FX(15.5f);
    if (b.x > wall)  { b.x = wall;  b.vx = -abs(b.vx); }
    if (b.x < -wall) { b.x = -wall; b.vx = abs(b.vx); }
    if (b.z > wall)  { b.z = wall;  b.vz = -abs(b.vz); }
    if (b.z < -wall) { b.z = -wall; b.vz = abs(b.vz); }
    if (b.y <= HALF) {
        b.y = HALF;
        if (b.vy < 0) {
            b.hv += (b.vy * 3) / 5; // squash on impact
            b.vy = RandomFx(FX(5), FX(10));
        }
    }
}

// Bounce off a box the cube can't move (a step or the player)
static void CollideBox(Bouncer& b, const Box& c) {
    fx dx = b.x - c.x, ox = HALF + c.hx - abs(dx);
    if (ox <= 0) return;
    fx dz = b.z - c.z, oz = HALF + c.hz - abs(dz);
    if (oz <= 0) return;
    fx dy = b.y - c.y, oy = HALF + c.hy - abs(dy);
    if (oy <= 0) return;

    if (oy < ox && oy < oz) {
        if (dy > 0) {
            b.y += oy;
            if (b.vy < 0) {
                b.hv += (b.vy * 3) / 5;
                b.vy = RandomFx(FX(3), FX(7));
                b.vx += RandomFx(FX(-1), FX(1));
                b.vz += RandomFx(FX(-1), FX(1));
            }
        } else {
            b.y -= oy;
            if (b.vy > 0) b.vy = -b.vy;
        }
    } else if (ox < oz) {
        int side = dx > 0 ? 1 : -1;
        b.x += side * ox;
        if (b.vx * side <= 0) b.vx = side * (abs(b.vx) + FX(1));
    } else {
        int side = dz > 0 ? 1 : -1;
        b.z += side * oz;
        if (b.vz * side <= 0) b.vz = side * (abs(b.vz) + FX(1));
    }
}

// Separate along one axis and exchange velocity (equal masses)
static void Resolve(fx& pa, fx& pb, fx& va, fx& vb, fx d, fx overlap) {
    int side = d >= 0 ? 1 : -1;
    pa -= side * (overlap / 2);
    pb += side * (overlap / 2);
    if ((va - vb) * side > 0) { fx t = va; va = vb; vb = t; }
}

static void CollidePair(Bouncer& a, Bouncer& b) {
    const fx size = HALF * 2;
    fx dx = b.x - a.x, ox = size - abs(dx);
    if (ox <= 0) return;
    fx dz = b.z - a.z, oz = size - abs(dz);
    if (oz <= 0) return;
    fx dy = b.y - a.y, oy = size - abs(dy);
    if (oy <= 0) return;

    if (ox < oy && ox < oz) Resolve(a.x, b.x, a.vx, b.vx, dx, ox);
    else if (oy < oz)       Resolve(a.y, b.y, a.vy, b.vy, dy, oy);
    else                    Resolve(a.z, b.z, a.vz, b.vz, dz, oz);
}

// Grid broad phase: cells are one cube wide, so only 3x3 cells need checking
#define GRID 64
static int16_t g_Head[GRID * GRID];
static int16_t g_Next[MAX_CUBES];

static int Cell(fx v) {
    int c = (v + FX(16)) >> 11; // 0.5 world units per cell
    return c < 1 ? 1 : (c > GRID - 2 ? GRID - 2 : c);
}

static void CollideCubes() {
    memset(g_Head, 0xFF, sizeof(g_Head));
    for (int i = 0; i < g_CubeCount; ++i) {
        Bouncer& b = g_Cubes[i];
        int cx = Cell(b.x), cz = Cell(b.z);
        for (int z = cz - 1; z <= cz + 1; ++z)
            for (int x = cx - 1; x <= cx + 1; ++x)
                for (int j = g_Head[z * GRID + x]; j >= 0; j = g_Next[j])
                    CollidePair(g_Cubes[j], b);
        g_Next[i] = g_Head[cz * GRID + cx];
        g_Head[cz * GRID + cx] = i;
    }
}

// ticks = number of 1/60 s steps since the last update
static void UpdateCubes(int ticks) {
    for (int i = 0; i < g_CubeCount; ++i) {
        Bouncer& b = g_Cubes[i];
        b.vy -= FX(18) * ticks / 60;
        if (b.vx > FX(8)) b.vx = FX(8);
        if (b.vx < FX(-8)) b.vx = FX(-8);
        if (b.vz > FX(8)) b.vz = FX(8);
        if (b.vz < FX(-8)) b.vz = FX(-8);
        if (b.vy > FX(11)) b.vy = FX(11);
        if (b.vy < FX(-14)) b.vy = FX(-14);
        b.x += b.vx * ticks / 60;
        b.y += b.vy * ticks / 60;
        b.z += b.vz * ticks / 60;
        CollideArena(b);

        fx stretch = abs(b.vy) / 25;
        if (stretch > FX(0.3f)) stretch = FX(0.3f);
        fx accel = (FX(1) + stretch - b.h) * 220 - b.hv * 14;
        b.hv += accel * ticks / 60;
        b.h += b.hv * ticks / 60;
        if (b.h < FX(0.5f)) { b.h = FX(0.5f); b.hv = 0; }
        if (b.h > FX(1.5f)) { b.h = FX(1.5f); b.hv = 0; }
    }
    if (!g_Collide || g_CubeCount == 0) return;

    CollideCubes();
    const Box player = { FX(g_Pos.x), FX(g_Pos.y), FX(g_Pos.z), FX(0.5f), FX(0.5f), FX(0.5f) };
    for (int i = 0; i < g_CubeCount; ++i) {
        Bouncer& b = g_Cubes[i];
        for (int k = 0; k < TOTAL_STEPS; ++k) CollideBox(b, g_StepBoxes[k]);
        CollideBox(b, player);
        CollideArena(b);
    }
}

// ---------------------------------------------------------------------------
// Player
// ---------------------------------------------------------------------------
static void CollidePlayer() {
    for (int i = 0; i < TOTAL_STEPS; ++i) {
        const Platform& p = g_Steps[i];
        float hx = p.size.x * 0.5f, hy = p.size.y * 0.5f, hz = p.size.z * 0.5f;
        float ox = 0.5f + hx - fabsf(g_Pos.x - p.pos.x);
        if (ox <= 0.0f) continue;
        float oz = 0.5f + hz - fabsf(g_Pos.z - p.pos.z);
        if (oz <= 0.0f) continue;
        float oy = 0.5f + hy - fabsf(g_Pos.y - p.pos.y);
        if (oy <= 0.0f) continue;

        if (oy < ox && oy < oz) {
            if (g_Pos.y > p.pos.y && g_VelY <= 0.0f) {
                g_Pos.y = p.pos.y + hy + 0.5f;
                g_VelY = 0.0f;
                g_Grounded = true;
            } else if (g_Pos.y < p.pos.y && g_VelY > 0.0f) {
                g_Pos.y = p.pos.y - hy - 0.5f;
                g_VelY = 0.0f;
            }
        } else if (ox < oz) {
            g_Pos.x += g_Pos.x > p.pos.x ? ox : -ox;
        } else {
            g_Pos.z += g_Pos.z > p.pos.z ? oz : -oz;
        }
    }
}

static void UpdatePlayer(uint32_t held, float dt) {
    if (held & KEY_L) { g_CamYaw -= 2.2f * dt; g_Yaw -= 2.2f * dt; }
    if (held & KEY_R) { g_CamYaw += 2.2f * dt; g_Yaw += 2.2f * dt; }

    float mx = ((held & KEY_RIGHT) ? 1.0f : 0.0f) - ((held & KEY_LEFT) ? 1.0f : 0.0f);
    float my = ((held & KEY_UP) ? 1.0f : 0.0f) - ((held & KEY_DOWN) ? 1.0f : 0.0f);
    if (mx != 0.0f || my != 0.0f) {
        g_Yaw = g_CamYaw;
        if (mx != 0.0f && my != 0.0f) { mx *= 0.7071f; my *= 0.7071f; }
        float s = sinf(g_Yaw), c = cosf(g_Yaw);
        g_Pos.x = Clamp(g_Pos.x + (-s * my + c * mx) * 4.5f * dt, -15.5f, 15.5f);
        g_Pos.z = Clamp(g_Pos.z + ( c * my + s * mx) * 4.5f * dt, -15.5f, 15.5f);
    }

    const bool wasGrounded = g_Grounded;
    if ((held & KEY_B) && g_Grounded) {
        g_VelY = 7.0f;
        g_Grounded = false;
        g_SquashVel += 3.0f;
    }
    g_VelY += -18.0f * dt;
    g_Pos.y += g_VelY * dt;
    const float fall = -g_VelY;

    g_Grounded = false;
    if (g_Pos.y <= 0.5f) { g_Pos.y = 0.5f; g_VelY = 0.0f; g_Grounded = true; }
    CollidePlayer();

    if (!wasGrounded && g_Grounded && fall > 2.0f) g_SquashVel -= fall * 0.7f;
    float target = 1.0f + (g_Grounded ? 0.0f : fminf(fabsf(g_VelY) * 0.04f, 0.3f));
    g_SquashVel += ((target - g_Squash) * 220.0f - g_SquashVel * 14.0f) * dt;
    g_Squash += g_SquashVel * dt;
    if (g_Squash < 0.5f) { g_Squash = 0.5f; g_SquashVel = 0.0f; }
    if (g_Squash > 1.5f) { g_Squash = 1.5f; g_SquashVel = 0.0f; }

    g_Spin += 3.0f * dt;
    for (int i = 0; i < COIN_COUNT; ++i) {
        Coin& c = g_Coins[i];
        if (!c.taken && fabsf(g_Pos.x - c.pos.x) < 0.7f && fabsf(g_Pos.y - c.pos.y) < 0.8f &&
            fabsf(g_Pos.z - c.pos.z) < 0.7f) {
            c.taken = true;
            ++g_CoinsTaken;
        }
    }

    g_LightAngle += 0.8f * dt;
    g_Light.x = 4.0f * cosf(g_LightAngle);
    g_Light.z = 4.0f * sinf(g_LightAngle);
}

// ---------------------------------------------------------------------------
// Rendering
// ---------------------------------------------------------------------------
static void SetColor(Color c, float k) {
    glColor3b((uint8_t)(c.r * k), (uint8_t)(c.g * k), (uint8_t)(c.b * k));
}

static float Shade(const float3& n) {
    float len = sqrtf(g_Light.x * g_Light.x + g_Light.y * g_Light.y + g_Light.z * g_Light.z);
    return Clamp((n.x * g_Light.x + n.y * g_Light.y + n.z * g_Light.z) / len, 0.35f, 1.0f);
}

// A box with yaw. color == NULL uses the per-face colors. Call inside glBegin(GL_QUADS).
static void DrawBox(float3 pos, float yaw, float3 size, const Color* color, bool lit) {
    float s = sinf(yaw), c = cosf(yaw);
    v16 vx[8], vy[8], vz[8];
    for (int i = 0; i < 8; ++i) {
        float x = CUBE[i].x * size.x, z = CUBE[i].z * size.z;
        vx[i] = V(x * c - z * s + pos.x);
        vy[i] = V(CUBE[i].y * size.y + pos.y);
        vz[i] = V(x * s + z * c + pos.z);
    }
    for (int i = 0; i < 6; ++i) {
        const Face& f = FACES[i];
        float3 n = { f.n.x * c - f.n.z * s, f.n.y, f.n.x * s + f.n.z * c };
        float3 mid = { pos.x + n.x * size.x * 0.5f, pos.y + n.y * size.y * 0.5f,
                       pos.z + n.z * size.z * 0.5f };
        // don't waste polygons on faces turned away from the camera
        if (n.x * (g_Eye.x - mid.x) + n.y * (g_Eye.y - mid.y) + n.z * (g_Eye.z - mid.z) <= 0.0f)
            continue;
        SetColor(color ? *color : f.color, lit ? Shade(n) : 1.0f);
        for (int k = 0; k < 4; ++k) glVertex3v16(vx[f.v[k]], vy[f.v[k]], vz[f.v[k]]);
    }
}

// Bouncing cubes: axis aligned, integer math only per cube
static void DrawCubes() {
    Color shaded[6][6]; // [cube color][face]
    for (int f = 0; f < 6; ++f) {
        float k = Shade(FACES[f].n);
        for (int c = 0; c < 6; ++c)
            shaded[c][f] = { (uint8_t)(FACES[c].color.r * k), (uint8_t)(FACES[c].color.g * k),
                             (uint8_t)(FACES[c].color.b * k) };
    }
    const fx ex = FX(g_Eye.x), ey = FX(g_Eye.y), ez = FX(g_Eye.z);

    for (int i = 0; i < g_CubeCount; ++i) {
        const Bouncer& b = g_Cubes[i];
        fx height = b.h >> 1;                  // 0.5 * h
        fx width = (FX(3) - b.h) >> 2;         // 0.5 * (1.5 - h/2), about 0.5 / sqrt(h)
        fx x0 = b.x - width / 2, x1 = x0 + width;
        fx y0 = b.y - HALF,      y1 = y0 + height;
        fx z0 = b.z - width / 2, z1 = z0 + width;

        const bool visible[6] = { ez < z0, ez > z1, ex < x0, ex > x1, ey < y0, ey > y1 };
        const fx xs[2] = { x0, x1 }, ys[2] = { y0, y1 }, zs[2] = { z0, z1 };
        for (int f = 0; f < 6; ++f) {
            if (!visible[f]) continue;
            const Color& col = shaded[b.color][f];
            glColor3b(col.r, col.g, col.b);
            for (int k = 0; k < 4; ++k) {
                const float3& p = CUBE[FACES[f].v[k]];
                glVertex3v16(VF(xs[p.x > 0]), VF(ys[p.y > 0]), VF(zs[p.z > 0]));
            }
        }
    }
}

// A flat square on the ground, under a box, as seen from the light
static void DrawShadow(float x, float y, float z, float half) {
    if (y >= g_Light.y - 1.0f) return;
    float t = g_Light.y / (g_Light.y - y);
    float cx = g_Light.x + t * (x - g_Light.x), cz = g_Light.z + t * (z - g_Light.z);
    float h = half * t;
    if (fabsf(cx) + h > 16.0f || fabsf(cz) + h > 16.0f) return;
    const v16 up = V(0.1f);        // was V(0.03f)
    glVertex3v16(V(cx - h), up, V(cz - h));
    glVertex3v16(V(cx + h), up, V(cz - h));
    glVertex3v16(V(cx + h), up, V(cz + h));
    glVertex3v16(V(cx - h), up, V(cz + h));
}

static void Render() {
    g_Eye = { g_Pos.x + g_CamDist * sinf(g_CamYaw) * cosf(g_CamPitch),
              g_Pos.y + g_CamDist * sinf(g_CamPitch),
              g_Pos.z - g_CamDist * cosf(g_CamYaw) * cosf(g_CamPitch) };

    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    gluPerspective(65.0f, 256.0f / 192.0f, 0.25f, 20.0f);   // was 0.1f
    glScalef32(inttof32(-1), inttof32(1), inttof32(1)); // the game is left-handed

    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    gluLookAt(g_Eye.x * WORLD_SCALE, g_Eye.y * WORLD_SCALE, g_Eye.z * WORLD_SCALE,
              g_Pos.x * WORLD_SCALE, g_Pos.y * WORLD_SCALE, g_Pos.z * WORLD_SCALE,
              0.0f, 1.0f, 0.0f);

    glPolyFmt(POLY_ALPHA(31) | POLY_CULL_NONE | POLY_ID(0));
    glBegin(GL_QUADS);
    // ground: 16 x 16 tiles of 2 x 2 units
    for (int z = 0; z < 16; ++z) {
        for (int x = 0; x < 16; ++x) {
            if ((x + z) & 1) glColor3b(0x2E, 0xCC, 0x71);
            else             glColor3b(0x27, 0xAE, 0x60);
            v16 x0 = V(x * 2 - 16), x1 = V(x * 2 - 14), z0 = V(z * 2 - 16), z1 = V(z * 2 - 14);
            glVertex3v16(x0, 0, z0);
            glVertex3v16(x1, 0, z0);
            glVertex3v16(x1, 0, z1);
            glVertex3v16(x0, 0, z1);
        }
    }

    for (int i = 0; i < TOTAL_STEPS; ++i)
        DrawBox(g_Steps[i].pos, 0.0f, g_Steps[i].size, &g_Steps[i].color, true);

    float w = 1.0f / sqrtf(g_Squash);
    float3 body = { g_Pos.x, g_Pos.y - 0.5f + g_Squash * 0.5f, g_Pos.z };
    DrawBox(body, g_Yaw, { w, g_Squash, w }, NULL, true);

    const Color gold = { 0xFF, 0xD7, 0x00 }, yellow = { 0xFF, 0xFF, 0x00 };
    for (int i = 0; i < COIN_COUNT; ++i) {
        if (g_Coins[i].taken) continue;
        float3 p = g_Coins[i].pos;
        p.y += 0.1f * sinf(g_Spin + i);
        DrawBox(p, g_Spin, { 0.35f, 0.35f, 0.12f }, &gold, true);
    }
    DrawBox(g_Light, 0.0f, { 0.25f, 0.25f, 0.25f }, &yellow, false);
    DrawCubes();
    glEnd();

    // Translucent shadows. They share one polygon ID, so overlaps don't darken twice.
    glPolyFmt(POLY_ALPHA(14) | POLY_CULL_NONE | POLY_ID(1));
    glBegin(GL_QUADS);
    glColor3b(0, 0, 0);
    DrawShadow(g_Pos.x, g_Pos.y, g_Pos.z, 0.5f);
    for (int i = 0; i < TOTAL_STEPS; ++i)
        DrawShadow(g_Steps[i].pos.x, g_Steps[i].pos.y, g_Steps[i].pos.z, 0.6f);
    if (g_Shadows) {
        for (int i = 0; i < g_CubeCount; ++i) {
            const Bouncer& b = g_Cubes[i];
            DrawShadow(b.x / 4096.0f, b.y / 4096.0f, b.z / 4096.0f, 0.25f);
        }
    }
    glEnd();

    glFlush(0);
}

// ---------------------------------------------------------------------------
// Bottom screen: 32 x 24 text cells of 8 x 8 pixels
// ---------------------------------------------------------------------------
static void DrawControls() {
    // zoom buttons: rows 9-11 (y 72..95)
    printf("\x1b[9;1H+------------+  +------------+");
    printf("\x1b[10;1H|  ZOOM IN   |  |  ZOOM OUT  |");
    printf("\x1b[11;1H+------------+  +------------+");
    // swipe area: rows 13-21 (y 104..)
    printf("\x1b[13;1H+----------------------------+");
    for (int r = 14; r < 21; ++r) printf("\x1b[%d;1H|                            |", r);
    printf("\x1b[17;5HSWIPE TO ROTATE CAMERA");
    printf("\x1b[21;1H+----------------------------+");
    printf("\x1b[23;0HX:+20  Y:CLEAR  A:MODE  B:JUMP");
}

static void DrawStats(int fps, int usec) {
    int polys = 0;
    glGetInt(GL_GET_POLYGON_RAM_COUNT, &polys);
    printf("\x1b[1;1HFPS: %-3d   MS: %d.%d   ", fps, usec / 1000, (usec % 1000) / 100);
    printf("\x1b[2;1HCOINS: %d/%d %s", g_CoinsTaken, COIN_COUNT,
            g_CoinsTaken == COIN_COUNT ? "ALL COINS!" : "          ");
    printf("\x1b[3;1HCUBES: %-3d / %d", g_CubeCount, MAX_CUBES);
    printf("\x1b[4;1HPOLYGONS: %-4d / 2048", polys);
    printf("\x1b[6;1HSHADOWS: %-3s  COLLIDE: %-3s", g_Shadows ? "ON" : "OFF",
            g_Collide ? "ON" : "OFF");
}

int main() {
    videoSetMode(MODE_0_3D);
    consoleDemoInit(); // text console on the bottom (sub) screen
    lcdMainOnTop();

    glInit();
    glEnable(GL_ANTIALIAS);
    glEnable(GL_BLEND);
    glClearColor(17, 24, 30, 31); // sky
    glClearPolyID(63);
    glClearDepth(0x7FFF);
    glViewport(0, 0, 255, 191);

    irqSet(IRQ_VBLANK, OnVblank);
    irqEnable(IRQ_VBLANK);

    InitLevel();
    InitCoins();
    DrawControls();

    int lastVblank = g_Vblanks, secondStart = g_Vblanks;
    int frames = 0, fps = 0, usec = 0, sinceStats = 0;
    bool swiping = false;
    int lastX = 0, lastY = 0;

    while (1) {
        swiWaitForVBlank();
        int now = g_Vblanks;
        int ticks = now - lastVblank;
        lastVblank = now;
        if (ticks < 1) ticks = 1;
        if (ticks > 3) ticks = 3;
        const float dt = ticks / 60.0f;

        cpuStartTiming(0);
        scanKeys();
        const uint32_t held = keysHeld(), down = keysDown();

        if (down & KEY_X) SpawnCubes();
        if (down & KEY_Y) g_CubeCount = 0;
        if (down & KEY_A) { // all four combinations
            g_Shadows = !g_Shadows;
            if (g_Shadows) g_Collide = !g_Collide;
        }
        if (down & KEY_START) {
            g_Pos = SPAWN;
            g_VelY = 0.0f;
            if (g_CoinsTaken == COIN_COUNT) InitCoins();
        }

        if (held & KEY_TOUCH) {
            touchPosition t;
            touchRead(&t);
            if (down & KEY_TOUCH) {
                swiping = t.py >= 104;
                lastX = t.px;
                lastY = t.py;
            } else if (swiping) {
                g_CamYaw += (t.px - lastX) * 0.012f;
                g_CamPitch = Clamp(g_CamPitch + (t.py - lastY) * 0.01f, 0.05f, 1.4f);
                lastX = t.px;
                lastY = t.py;
            } else if (t.py >= 72 && t.py < 96) { // hold a zoom button
                float step = t.px < 128 ? -8.0f : 8.0f;
                g_CamDist = Clamp(g_CamDist + step * dt, 3.0f, 16.0f);
            }
        } else {
            swiping = false;
        }

        UpdatePlayer(held, dt);
        UpdateCubes(ticks);
        Render();
        usec = timerTicks2usec(cpuEndTiming());

        ++frames;
        if (now - secondStart >= 60) {
            fps = frames * 60 / (now - secondStart);
            frames = 0;
            secondStart = now;
        }
        if (++sinceStats >= 15) {
            sinceStats = 0;
            DrawStats(fps, usec);
        }
    }
    return 0;
}