#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <windowsx.h>
#include <stdint.h>
#include <math.h>
#include <stdlib.h>
#include <float.h>
#include <algorithm>
#include <vector>
#include <stdio.h>
#include <initializer_list>

const int SCREEN_WIDTH  = 800;
const int SCREEN_HEIGHT = 600;
const float SCREEN_CX   = SCREEN_WIDTH / 2.0f;
const float SCREEN_CY   = SCREEN_HEIGHT / 2.0f;

static uint32_t* g_PixelBuffer = nullptr;
static float* g_ZBuffer = nullptr;
static bool* g_ShadowMask = nullptr;
static BITMAPINFO g_BitmapInfo = { 0 };
static bool g_Running = true;

static bool g_IsDraggingLeft  = false;
static bool g_IsDraggingRight = false;
static POINT g_LastMousePos = { 0, 0 };

// FPS Control Variables
static bool g_CapFPS = true;
static bool g_TPressedLastFrame = false;

struct float3 { float x, y, z; };
struct float2 { float x, y; };

static float3 g_GroundVerts[33][33]; // Expanded ground grid to fit stair range

float3 g_CubeVertices[] = {
    {-0.5f, -0.5f, -0.5f}, { 0.5f, -0.5f, -0.5f}, { 0.5f,  0.5f, -0.5f}, {-0.5f,  0.5f, -0.5f},
    {-0.5f, -0.5f,  0.5f}, { 0.5f, -0.5f,  0.5f}, { 0.5f,  0.5f,  0.5f}, {-0.5f,  0.5f,  0.5f}
};

struct Face { int v[4]; uint32_t color; };

Face g_CubeFaces[] = {
    { {0, 1, 2, 3}, 0xFFE74C3C }, // Back
    { {5, 4, 7, 6}, 0xFF2ECC71 }, // Front
    { {4, 0, 3, 7}, 0xFF3498DB }, // Left
    { {1, 5, 6, 2}, 0xFFF1C40F }, // Right
    { {4, 5, 1, 0}, 0xFF9B59B6 }, // Bottom
    { {3, 2, 6, 7}, 0xFFE67E22 }  // Top
};

// Platform structure for the staircase
struct Platform {
    float3 pos;
    float3 scale;
    uint32_t color;
};

std::vector<Platform> g_StaircasePlatforms;

float3 g_PlayerPos = { 3.0f, 0.5f, 0.0f }; // Spawn near the bottom of the staircase
float g_PlayerYaw = 0.0f;
float g_PlayerVelY = 0.0f;
bool g_IsGrounded = true;

float3 g_LightPos = { 1.0f, 3.0f, 1.0f };
float g_LightOrbitAngle = 0.0f;
const float LIGHT_ORBIT_SPEED = 0.8f;

float g_CamYaw = 0.0f;
float g_CamPitch = 0.3f;
float g_CamDistance = 8.0f;

const float MIN_CAM_DISTANCE = 2.0f;
const float MAX_CAM_DISTANCE = 30.0f;
const float ZOOM_SENSITIVITY = 0.005f;

const float MOVE_SPEED = 4.5f;
const float JUMP_FORCE = 7.0f;
const float GRAVITY    = -18.0f;
const float MOUSE_SENSITIVITY = 0.005f;

// -----------------------------------------------------------------------------
// Simple 5x7 Pixel Font Engine
// -----------------------------------------------------------------------------
static uint8_t g_Font5x7[128][7] = { 0 };

void InitFont() {
    auto setChar = [](char c, std::initializer_list<uint8_t> rows) {
        int i = 0;
        for (uint8_t r : rows) {
            if (i < 7) g_Font5x7[(uint8_t)c][i++] = r;
        }
    };

    setChar('0', { 0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E });
    setChar('1', { 0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E });
    setChar('2', { 0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F });
    setChar('3', { 0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E });
    setChar('4', { 0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02 });
    setChar('5', { 0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E });
    setChar('6', { 0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E });
    setChar('7', { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08 });
    setChar('8', { 0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E });
    setChar('9', { 0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C });
    setChar('F', { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10 });
    setChar('P', { 0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10 });
    setChar('S', { 0x0E, 0x11, 0x10, 0x0E, 0x01, 0x11, 0x0E });
    setChar('C', { 0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E });
    setChar('A', { 0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 });
    setChar('U', { 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E });
    setChar('N', { 0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11 });
    setChar('E', { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F });
    setChar('D', { 0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C });
    setChar(':', { 0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00 });
    setChar(' ', { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 });
    setChar('[', { 0x0E, 0x08, 0x08, 0x08, 0x08, 0x08, 0x0E });
    setChar(']', { 0x0E, 0x02, 0x02, 0x02, 0x02, 0x02, 0x0E });
}

void DrawTextOverlay(int x, int y, const char* text, uint32_t color, int scale = 2) {
    int curX = x;
    while (*text) {
        char c = *text;
        if (c >= 0 && c < 128) {
            for (int row = 0; row < 7; ++row) {
                uint8_t rowBits = g_Font5x7[(uint8_t)c][row];
                for (int col = 0; col < 5; ++col) {
                    if (rowBits & (1 << (4 - col))) {
                        for (int sy = 0; sy < scale; ++sy) {
                            for (int sx = 0; sx < scale; ++sx) {
                                int px = curX + col * scale + sx;
                                int py = y + row * scale + sy;
                                if (px >= 0 && px < SCREEN_WIDTH && py >= 0 && py < SCREEN_HEIGHT) {
                                    g_PixelBuffer[py * SCREEN_WIDTH + px] = color;
                                }
                            }
                        }
                    }
                }
            }
        }
        curX += 6 * scale;
        text++;
    }
}

void InitStaircase() {
    int totalSteps = 18;
    float radius = 3.5f;
    float currentAngle = 0.0f;
    float heightStep = 0.45f;
    float currentY = 0.225f; // Platform half-heightoffset

    for (int i = 0; i < totalSteps; ++i) {
        Platform p;
        p.pos = {
            radius * cosf(currentAngle),
            currentY,
            radius * sinf(currentAngle)
        };
        p.scale = { 1.2f, 0.45f, 1.2f };
        
        // Color gradient up the staircase
        uint8_t r = (uint8_t)(200 - i * 8);
        uint8_t g = (uint8_t)(100 + i * 8);
        uint8_t b = (uint8_t)(220 - i * 5);
        p.color = (0xFF << 24) | (r << 16) | (g << 8) | b;

        g_StaircasePlatforms.push_back(p);

        currentAngle += 0.45f;
        currentY += heightStep;
    }
}

LRESULT CALLBACK WindowProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    switch (uMsg) {
        case WM_LBUTTONDOWN: {
            g_IsDraggingLeft = true;
            g_LastMousePos.x = GET_X_LPARAM(lParam);
            g_LastMousePos.y = GET_Y_LPARAM(lParam);
            SetCapture(hwnd);
            return 0;
        }
        case WM_LBUTTONUP: {
            if (g_IsDraggingLeft) {
                g_IsDraggingLeft = false;
                if (!g_IsDraggingRight) ReleaseCapture();
            }
            return 0;
        }
        case WM_RBUTTONDOWN: {
            g_IsDraggingRight = true;
            g_LastMousePos.x = GET_X_LPARAM(lParam);
            g_LastMousePos.y = GET_Y_LPARAM(lParam);
            SetCapture(hwnd);
            return 0;
        }
        case WM_RBUTTONUP: {
            if (g_IsDraggingRight) {
                g_IsDraggingRight = false;
                if (!g_IsDraggingLeft) ReleaseCapture();
            }
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (g_IsDraggingLeft || g_IsDraggingRight) {
                int currentX = GET_X_LPARAM(lParam);
                int currentY = GET_Y_LPARAM(lParam);
                
                float dx = (currentX - g_LastMousePos.x) * MOUSE_SENSITIVITY;
                float dy = (currentY - g_LastMousePos.y) * MOUSE_SENSITIVITY;

                g_CamYaw   += dx;
                g_CamPitch += dy;

                if (g_CamPitch > 1.4f)  g_CamPitch = 1.4f;
                if (g_CamPitch < 0.05f) g_CamPitch = 0.05f;

                if (g_IsDraggingRight) {
                    g_PlayerYaw = g_CamYaw;
                }

                g_LastMousePos.x = currentX;
                g_LastMousePos.y = currentY;
            }
            return 0;
        }
        case WM_MOUSEWHEEL: {
            short delta = GET_WHEEL_DELTA_WPARAM(wParam);
            g_CamDistance -= (float)delta * ZOOM_SENSITIVITY;
            if (g_CamDistance < MIN_CAM_DISTANCE) g_CamDistance = MIN_CAM_DISTANCE;
            if (g_CamDistance > MAX_CAM_DISTANCE) g_CamDistance = MAX_CAM_DISTANCE;
            return 0;
        }
        case WM_CLOSE: case WM_DESTROY: { g_Running = false; PostQuitMessage(0); return 0; }
    }
    return DefWindowProcA(hwnd, uMsg, wParam, lParam);
}

void ClearBuffers(uint32_t color) {
    int totalPixels = SCREEN_WIDTH * SCREEN_HEIGHT;
    std::fill_n(g_PixelBuffer, totalPixels, color);
    std::fill_n(g_ZBuffer, totalPixels, FLT_MAX);
    std::fill_n(g_ShadowMask, totalPixels, false);
}

inline float EdgeFunction(float2 a, float2 b, float2 c) {
    return (c.x - a.x) * (b.y - a.y) - (c.y - a.y) * (b.x - a.x);
}

float3 TransformLocalToWorld(float3 v, float3 pos, float yaw, float3 scale = {1.0f, 1.0f, 1.0f}) {
    v.x *= scale.x;
    v.y *= scale.y;
    v.z *= scale.z;

    float s = sinf(yaw);
    float c = cosf(yaw);
    return {
        v.x * c - v.z * s + pos.x,
        v.y + pos.y,
        v.x * s + v.z * c + pos.z
    };
}

float3 WorldToCamera(float3 p, float3 camPos, float sY, float cY, float sP, float cP) {
    float x = p.x - camPos.x;
    float y = p.y - camPos.y;
    float z = p.z - camPos.z;

    float x1 = x * cY - z * sY;
    float z1 = x * sY + z * cY;
    float y2 = y * cP - z1 * sP;
    float z2 = y * sP + z1 * cP;

    return { x1, y2, z2 };
}

float2 ProjectPoint(float3 camPt) {
    float focalLength = 350.0f;
    float invZ = 1.0f / camPt.z;
    return {
        camPt.x * focalLength * invZ + SCREEN_CX,
       -camPt.y * focalLength * invZ + SCREEN_CY
    };
}

std::vector<float3> ClipPolygonNearZ(const std::vector<float3>& poly, float nearZ) {
    std::vector<float3> out;
    size_t n = poly.size();
    if (n == 0) return out;
    for (size_t i = 0; i < n; ++i) {
        const float3& curr = poly[i];
        const float3& prev = poly[(i + n - 1) % n];
        bool currIn = curr.z >= nearZ;
        bool prevIn = prev.z >= nearZ;

        if (currIn != prevIn) {
            float t = (nearZ - prev.z) / (curr.z - prev.z);
            out.push_back({ prev.x + t * (curr.x - prev.x),
                             prev.y + t * (curr.y - prev.y),
                             nearZ });
        }
        if (currIn) out.push_back(curr);
    }
    return out;
}

void DrawTriangleInternal(float3 v0, float3 v1, float3 v2, 
                          float2 p0, float2 p1, float2 p2, 
                          uint32_t color) {
    int minX = (int)fminf(p0.x, fminf(p1.x, p2.x));
    int maxX = (int)fmaxf(p0.x, fmaxf(p1.x, p2.x));
    int minY = (int)fminf(p0.y, fminf(p1.y, p2.y));
    int maxY = (int)fmaxf(p0.y, fmaxf(p1.y, p2.y));

    minX = max(0, minX); maxX = min(SCREEN_WIDTH - 1, maxX);
    minY = max(0, minY); maxY = min(SCREEN_HEIGHT - 1, maxY);

    float area = EdgeFunction(p0, p1, p2);
    if (area == 0.0f) return;

    if (area < 0.0f) {
        std::swap(v1, v2);
        std::swap(p1, p2);
        area = -area;
    }

    float invArea = 1.0f / area;

    for (int y = minY; y <= maxY; y++) {
        for (int x = minX; x <= maxX; x++) {
            float2 p = { (float)x + 0.5f, (float)y + 0.5f };

            float w0 = EdgeFunction(p1, p2, p);
            float w1 = EdgeFunction(p2, p0, p);
            float w2 = EdgeFunction(p0, p1, p);

            if (w0 >= 0 && w1 >= 0 && w2 >= 0) {
                float alpha = w0 * invArea;
                float beta  = w1 * invArea;
                float gamma = w2 * invArea;

                float interpolatedZ = alpha * v0.z + beta * v1.z + gamma * v2.z;
                int pixelIndex = y * SCREEN_WIDTH + x;

                if (interpolatedZ < g_ZBuffer[pixelIndex]) {
                    g_ZBuffer[pixelIndex] = interpolatedZ;
                    g_PixelBuffer[pixelIndex] = color;
                }
            }
        }
    }
}

void DrawClippedTriangle(float3 v0, float3 v1, float3 v2, uint32_t color) {
    std::vector<float3> poly = { v0, v1, v2 };
    poly = ClipPolygonNearZ(poly, 0.1f);
    if (poly.size() < 3) return;

    std::vector<float2> proj;
    proj.reserve(poly.size());
    for (const auto& cv : poly) {
        proj.push_back(ProjectPoint(cv));
    }

    for (size_t i = 1; i < proj.size() - 1; ++i) {
        DrawTriangleInternal(poly[0], poly[i], poly[i+1],
                             proj[0], proj[i], proj[i+1], color);
    }
}

void DrawShadowPolygon(const std::vector<float3>& worldVerts, float3 camPos, 
                       float sY, float cY, float sP, float cP) {
    if (worldVerts.size() < 3) return;

    std::vector<float3> camVerts;
    camVerts.reserve(worldVerts.size());
    for (const auto& wv : worldVerts) {
        camVerts.push_back(WorldToCamera(wv, camPos, sY, cY, sP, cP));
    }

    camVerts = ClipPolygonNearZ(camVerts, 0.1f);
    if (camVerts.size() < 3) return;

    std::vector<float2> screenVerts;
    screenVerts.reserve(camVerts.size());
    for (const auto& cv : camVerts) {
        screenVerts.push_back(ProjectPoint(cv));
    }

    for (size_t i = 1; i < screenVerts.size() - 1; ++i) {
        int minX = (int)fminf(screenVerts[0].x, fminf(screenVerts[i].x, screenVerts[i+1].x));
        int maxX = (int)fmaxf(screenVerts[0].x, fmaxf(screenVerts[i].x, screenVerts[i+1].x));
        int minY = (int)fminf(screenVerts[0].y, fminf(screenVerts[i].y, screenVerts[i+1].y));
        int maxY = (int)fmaxf(screenVerts[0].y, fmaxf(screenVerts[i].y, screenVerts[i+1].y));

        minX = max(0, minX); maxX = min(SCREEN_WIDTH - 1, maxX);
        minY = max(0, minY); maxY = min(SCREEN_HEIGHT - 1, maxY);

        float2 p0 = screenVerts[0], p1 = screenVerts[i], p2 = screenVerts[i+1];
        float area = EdgeFunction(p0, p1, p2);
        if (area == 0.0f) continue;
        if (area < 0.0f) {
            std::swap(p1, p2);
            area = -area;
        }

        for (int y = minY; y <= maxY; ++y) {
            for (int x = minX; x <= maxX; ++x) {
                float2 p = { (float)x + 0.5f, (float)y + 0.5f };
                float w0 = EdgeFunction(p1, p2, p);
                float w1 = EdgeFunction(p2, p0, p);
                float w2 = EdgeFunction(p0, p1, p);
                if (w0 >= 0 && w1 >= 0 && w2 >= 0) {
                    int idx = y * SCREEN_WIDTH + x;
                    if (g_ZBuffer[idx] < FLT_MAX && !g_ShadowMask[idx]) {
                        g_ShadowMask[idx] = true;
                        uint32_t existing = g_PixelBuffer[idx];
                        uint8_t r = (uint8_t)(((existing >> 16) & 0xFF) * 0.45f);
                        uint8_t g = (uint8_t)(((existing >> 8) & 0xFF) * 0.45f);
                        uint8_t b = (uint8_t)((existing & 0xFF) * 0.45f);
                        g_PixelBuffer[idx] = (0xFF << 24) | (r << 16) | (g << 8) | b;
                    }
                }
            }
        }
    }
}

float3 ProjectPointOntoGround(float3 point, float3 lightPos) {
    float t = (0.0f - lightPos.y) / (point.y - lightPos.y);
    return {
        lightPos.x + t * (point.x - lightPos.x),
        0.0f,
        lightPos.z + t * (point.z - lightPos.z)
    };
}

std::vector<float3> ConvexHullXZ(const std::vector<float3>& points) {
    if (points.size() <= 1) return points;

    std::vector<float3> sorted = points;
    std::sort(sorted.begin(), sorted.end(), [](const float3& a, const float3& b) {
        if (a.x != b.x) return a.x < b.x;
        return a.z < b.z;
    });

    std::vector<float3> hull;
    for (const auto& p : sorted) {
        while (hull.size() >= 2) {
            float3 a = hull[hull.size()-2];
            float3 b = hull[hull.size()-1];
            float cross = (b.x - a.x)*(p.z - a.z) - (b.z - a.z)*(p.x - a.x);
            if (cross <= 0) hull.pop_back();
            else break;
        }
        hull.push_back(p);
    }
    size_t lower_size = hull.size();
    for (int i = (int)sorted.size() - 2; i >= 0; --i) {
        const float3& p = sorted[i];
        while (hull.size() > lower_size) {
            float3 a = hull[hull.size()-2];
            float3 b = hull[hull.size()-1];
            float cross = (b.x - a.x)*(p.z - a.z) - (b.z - a.z)*(p.x - a.x);
            if (cross <= 0) hull.pop_back();
            else break;
        }
        hull.push_back(p);
    }
    hull.pop_back();
    if (hull.size() < 3) return std::vector<float3>();
    return hull;
}

void RenderCubeShadow(float3 cubePos, float yaw, float3 lightPos, float3 camPos,
                      float sY, float cY, float sP, float cP, float3 scale = {1.0f, 1.0f, 1.0f}) {
    std::vector<float3> projected;
    for (int i = 0; i < 8; ++i) {
        float3 worldPt = TransformLocalToWorld(g_CubeVertices[i], cubePos, yaw, scale);
        if (worldPt.y > 0.001f && worldPt.y < lightPos.y) {
            projected.push_back(ProjectPointOntoGround(worldPt, lightPos));
        } else {
            projected.push_back({ worldPt.x, 0.0f, worldPt.z });
        }
    }

    std::vector<float3> hull = ConvexHullXZ(projected);
    if (hull.empty()) return;

    DrawShadowPolygon(hull, camPos, sY, cY, sP, cP);
}

uint32_t ApplyLighting(uint32_t baseColor, float3 norm, float3 faceCenter, float3 lightPos) {
    float3 lightDir = {
        lightPos.x - faceCenter.x,
        lightPos.y - faceCenter.y,
        lightPos.z - faceCenter.z
    };
    float len = sqrtf(lightDir.x * lightDir.x + lightDir.y * lightDir.y + lightDir.z * lightDir.z);
    if (len > 0.0001f) {
        lightDir.x /= len; lightDir.y /= len; lightDir.z /= len;
    }

    float dot = norm.x * lightDir.x + norm.y * lightDir.y + norm.z * lightDir.z;
    float intensity = fmaxf(0.25f, fminf(1.0f, dot));

    uint8_t r = (uint8_t)(((baseColor >> 16) & 0xFF) * intensity);
    uint8_t g = (uint8_t)(((baseColor >> 8) & 0xFF) * intensity);
    uint8_t b = (uint8_t)((baseColor & 0xFF) * intensity);

    return (0xFF << 24) | (r << 16) | (g << 8) | b;
}

void RenderCube(float3 position, float yaw, float3 lightPos, float3 camPos, float sY, float cY, float sP, float cP, float3 scale = {1.0f, 1.0f, 1.0f}, uint32_t overrideColor = 0) {
    float3 camVerts[8];
    for (int i = 0; i < 8; i++) {
        float3 worldPt = TransformLocalToWorld(g_CubeVertices[i], position, yaw, scale);
        camVerts[i] = WorldToCamera(worldPt, camPos, sY, cY, sP, cP);
    }

    float3 baseNormals[6] = {
        { 0.0f,  0.0f, -1.0f}, // Back
        { 0.0f,  0.0f,  1.0f}, // Front
        {-1.0f,  0.0f,  0.0f}, // Left
        { 1.0f,  0.0f,  0.0f}, // Right
        { 0.0f, -1.0f,  0.0f}, // Bottom
        { 0.0f,  1.0f,  0.0f}  // Top
    };

    float s = sinf(yaw);
    float c = cosf(yaw);

    for (int i = 0; i < 6; i++) {
        Face f = g_CubeFaces[i];
        uint32_t faceBaseColor = (overrideColor != 0) ? overrideColor : f.color;

        float3 norm = {
            baseNormals[i].x * c - baseNormals[i].z * s,
            baseNormals[i].y,
            baseNormals[i].x * s + baseNormals[i].z * c
        };

        float3 faceCenter = {
            position.x + norm.x * 0.5f * scale.x,
            position.y + norm.y * 0.5f * scale.y,
            position.z + norm.z * 0.5f * scale.z
        };

        uint32_t shadedColor = ApplyLighting(faceBaseColor, norm, faceCenter, lightPos);

        DrawClippedTriangle(camVerts[f.v[0]], camVerts[f.v[1]], camVerts[f.v[2]], shadedColor);
        DrawClippedTriangle(camVerts[f.v[0]], camVerts[f.v[2]], camVerts[f.v[3]], shadedColor);
    }
}

void RenderGroundPlane(float3 camPos, float sY, float cY, float sP, float cP) {
    for (int z = 0; z < 32; z++) {
        for (int x = 0; x < 32; x++) {
            uint32_t color = ((x + z) % 2 == 0) ? 0xFF27AE60 : 0xFF2ECC71;

            float3 v0 = g_GroundVerts[z][x];
            float3 v1 = g_GroundVerts[z][x+1];
            float3 v2 = g_GroundVerts[z+1][x+1];
            float3 v3 = g_GroundVerts[z+1][x];

            float3 c0 = WorldToCamera(v0, camPos, sY, cY, sP, cP);
            float3 c1 = WorldToCamera(v1, camPos, sY, cY, sP, cP);
            float3 c2 = WorldToCamera(v2, camPos, sY, cY, sP, cP);
            float3 c3 = WorldToCamera(v3, camPos, sY, cY, sP, cP);

            DrawClippedTriangle(c0, c1, c2, color);
            DrawClippedTriangle(c0, c2, c3, color);
        }
    }
}

void RenderLight(float3 lightPos, float3 camPos, float sY, float cY, float sP, float cP) {
    float scale = 0.25f;
    float3 camVerts[8];
    for (int i = 0; i < 8; ++i) {
        float3 worldPt = {
            g_CubeVertices[i].x * scale + lightPos.x,
            g_CubeVertices[i].y * scale + lightPos.y,
            g_CubeVertices[i].z * scale + lightPos.z
        };
        camVerts[i] = WorldToCamera(worldPt, camPos, sY, cY, sP, cP);
    }

    uint32_t lightColor = 0xFFFFFF00;
    for (int i = 0; i < 6; ++i) {
        Face f = g_CubeFaces[i];
        DrawClippedTriangle(camVerts[f.v[0]], camVerts[f.v[1]], camVerts[f.v[2]], lightColor);
        DrawClippedTriangle(camVerts[f.v[0]], camVerts[f.v[2]], camVerts[f.v[3]], lightColor);
    }
}

void ResolvePlatformCollisions() {
    const float pSize = 1.0f; // Player dimensions

    float pMinX = g_PlayerPos.x - pSize * 0.5f;
    float pMaxX = g_PlayerPos.x + pSize * 0.5f;
    float pMinY = g_PlayerPos.y - pSize * 0.5f;
    float pMaxY = g_PlayerPos.y + pSize * 0.5f;
    float pMinZ = g_PlayerPos.z - pSize * 0.5f;
    float pMaxZ = g_PlayerPos.z + pSize * 0.5f;

    for (const auto& plat : g_StaircasePlatforms) {
        float sMinX = plat.pos.x - plat.scale.x * 0.5f;
        float sMaxX = plat.pos.x + plat.scale.x * 0.5f;
        float sMinY = plat.pos.y - plat.scale.y * 0.5f;
        float sMaxY = plat.pos.y + plat.scale.y * 0.5f;
        float sMinZ = plat.pos.z - plat.scale.z * 0.5f;
        float sMaxZ = plat.pos.z + plat.scale.z * 0.5f;

        bool overlapX = pMaxX > sMinX && pMinX < sMaxX;
        bool overlapY = pMaxY > sMinY && pMinY < sMaxY;
        bool overlapZ = pMaxZ > sMinZ && pMinZ < sMaxZ;

        if (overlapX && overlapY && overlapZ) {
            float overlapX_dist = (g_PlayerPos.x > plat.pos.x) ? (sMaxX - pMinX) : (pMaxX - sMinX);
            float overlapY_dist = (g_PlayerPos.y > plat.pos.y) ? (sMaxY - pMinY) : (pMaxY - sMinY);
            float overlapZ_dist = (g_PlayerPos.z > plat.pos.z) ? (sMaxZ - pMinZ) : (pMaxZ - sMinZ);

            if (overlapY_dist < overlapX_dist && overlapY_dist < overlapZ_dist) {
                if (g_PlayerPos.y > plat.pos.y && g_PlayerVelY <= 0.0f) {
                    g_PlayerPos.y = sMaxY + pSize * 0.5f;
                    g_PlayerVelY = 0.0f;
                    g_IsGrounded = true;
                } else if (g_PlayerPos.y < plat.pos.y && g_PlayerVelY > 0.0f) {
                    g_PlayerPos.y = sMinY - pSize * 0.5f;
                    g_PlayerVelY = 0.0f;
                }
            } else if (overlapX_dist < overlapZ_dist) {
                if (g_PlayerPos.x > plat.pos.x) g_PlayerPos.x = sMaxX + pSize * 0.5f;
                else g_PlayerPos.x = sMinX - pSize * 0.5f;
            } else {
                if (g_PlayerPos.z > plat.pos.z) g_PlayerPos.z = sMaxZ + pSize * 0.5f;
                else g_PlayerPos.z = sMinZ - pSize * 0.5f;
            }

            // Update bounding dimensions after push-out to handle multiple step intersections
            pMinX = g_PlayerPos.x - pSize * 0.5f;
            pMaxX = g_PlayerPos.x + pSize * 0.5f;
            pMinY = g_PlayerPos.y - pSize * 0.5f;
            pMaxY = g_PlayerPos.y + pSize * 0.5f;
            pMinZ = g_PlayerPos.z - pSize * 0.5f;
            pMaxZ = g_PlayerPos.z + pSize * 0.5f;
        }
    }
}

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow) {
    InitFont();
    InitStaircase();

    WNDCLASSA wc = { 0 };
    wc.lpfnWndProc = WindowProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = "Smooth3DWorldClass";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    RegisterClassA(&wc);

    RECT wr = { 0, 0, SCREEN_WIDTH, SCREEN_HEIGHT };
    AdjustWindowRect(&wr, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, FALSE);

    HWND hwnd = CreateWindowExA(0, wc.lpszClassName, "Spiral Staircase Platformer Engine",
                               WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
                               CW_USEDEFAULT, CW_USEDEFAULT, wr.right - wr.left, wr.bottom - wr.top,
                               NULL, NULL, hInstance, NULL);

    HDC hdc = GetDC(hwnd);

    g_PixelBuffer = (uint32_t*)VirtualAlloc(NULL, SCREEN_WIDTH * SCREEN_HEIGHT * sizeof(uint32_t), MEM_COMMIT, PAGE_READWRITE);
    g_ZBuffer     = (float*)VirtualAlloc(NULL, SCREEN_WIDTH * SCREEN_HEIGHT * sizeof(float), MEM_COMMIT, PAGE_READWRITE);
    g_ShadowMask  = (bool*)VirtualAlloc(NULL, SCREEN_WIDTH * SCREEN_HEIGHT * sizeof(bool), MEM_COMMIT, PAGE_READWRITE);

    g_BitmapInfo.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    g_BitmapInfo.bmiHeader.biWidth       = SCREEN_WIDTH;
    g_BitmapInfo.bmiHeader.biHeight      = -SCREEN_HEIGHT;
    g_BitmapInfo.bmiHeader.biPlanes      = 1;
    g_BitmapInfo.bmiHeader.biBitCount    = 32;

    for (int z = 0; z <= 32; z++) {
        for (int x = 0; x <= 32; x++) {
            g_GroundVerts[z][x] = { (float)x - 16.0f, 0.0f, (float)z - 16.0f };
        }
    }

    LARGE_INTEGER frequency, t1, t2;
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&t1);

    // Dynamic FPS Calculations
    float frameTimes[10] = { 0 };
    int frameTimeIndex = 0;

    MSG msg = { 0 };
    while (g_Running) {
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) g_Running = false;
            TranslateMessage(&msg); DispatchMessageA(&msg);
        }

        QueryPerformanceCounter(&t2);
        float dt = (float)(t2.QuadPart - t1.QuadPart) / (float)frequency.QuadPart;
        t1 = t2;

        if (dt > 0.1f) dt = 0.1f;

        // Smooth FPS calculation
        frameTimes[frameTimeIndex] = dt;
        frameTimeIndex = (frameTimeIndex + 1) % 10;
        float avgDt = 0.0f;
        for (int i = 0; i < 10; ++i) avgDt += frameTimes[i];
        avgDt /= 10.0f;
        int currentFPS = (avgDt > 0.00001f) ? (int)(1.0f / avgDt) : 0;

        // Toggle Cap/Uncap FPS Key Check ('T')
        bool tIsDown = (GetAsyncKeyState('T') & 0x8000) != 0;
        if (tIsDown && !g_TPressedLastFrame) {
            g_CapFPS = !g_CapFPS;
        }
        g_TPressedLastFrame = tIsDown;

        // Orbit light around center axis
        g_LightOrbitAngle += LIGHT_ORBIT_SPEED * dt;
        g_LightPos.x = 2.0f * cosf(g_LightOrbitAngle);
        g_LightPos.z = 2.0f * sinf(g_LightOrbitAngle);
        g_LightPos.y = 3.5f + 0.5f * sinf(g_LightOrbitAngle * 0.7f);

        float sY = sinf(-g_CamYaw);
        float cY = cosf(-g_CamYaw);
        float sP = sinf(-g_CamPitch);
        float cP = cosf(-g_CamPitch);

        float3 camPos = {
            g_PlayerPos.x + g_CamDistance * sinf(g_CamYaw) * cosf(g_CamPitch),
            g_PlayerPos.y + g_CamDistance * sinf(g_CamPitch),
            g_PlayerPos.z - g_CamDistance * cosf(g_CamYaw) * cosf(g_CamPitch)
        };

        float fwdX = -sinf(g_PlayerYaw);
        float fwdZ =  cosf(g_PlayerYaw);
        float rightX =  cosf(g_PlayerYaw);
        float rightZ =  sinf(g_PlayerYaw);

        // Movement
        if (GetAsyncKeyState('W') & 0x8000) {
            g_PlayerPos.x += fwdX * MOVE_SPEED * dt;
            g_PlayerPos.z += fwdZ * MOVE_SPEED * dt;
        }
        if (GetAsyncKeyState('S') & 0x8000) {
            g_PlayerPos.x -= fwdX * MOVE_SPEED * dt;
            g_PlayerPos.z -= fwdZ * MOVE_SPEED * dt;
        }
        if (GetAsyncKeyState('A') & 0x8000) {
            g_PlayerPos.x -= rightX * MOVE_SPEED * dt;
            g_PlayerPos.z -= rightZ * MOVE_SPEED * dt;
        }
        if (GetAsyncKeyState('D') & 0x8000) {
            g_PlayerPos.x += rightX * MOVE_SPEED * dt;
            g_PlayerPos.z += rightZ * MOVE_SPEED * dt;
        }

        // Jump
        if ((GetAsyncKeyState(VK_SPACE) & 0x8000) && g_IsGrounded) {
            g_PlayerVelY = JUMP_FORCE;
            g_IsGrounded = false;
        }

        // Gravity
        g_PlayerVelY += GRAVITY * dt;
        g_PlayerPos.y += g_PlayerVelY * dt;

        g_IsGrounded = false;

        // Ground floor check
        if (g_PlayerPos.y <= 0.5f) {
            g_PlayerPos.y = 0.5f;
            g_PlayerVelY = 0.0f;
            g_IsGrounded = true;
        }

        ResolvePlatformCollisions();

        ClearBuffers(0xFF87CEEB);

        // Render Scene
        RenderGroundPlane(camPos, sY, cY, sP, cP);
        
        // Render Shadows for player & platforms
        RenderCubeShadow(g_PlayerPos, g_PlayerYaw, g_LightPos, camPos, sY, cY, sP, cP);
        for (const auto& plat : g_StaircasePlatforms) {
            RenderCubeShadow(plat.pos, 0.0f, g_LightPos, camPos, sY, cY, sP, cP, plat.scale);
        }

        // Render Cubes/Platforms
        RenderCube(g_PlayerPos, g_PlayerYaw, g_LightPos, camPos, sY, cY, sP, cP);
        for (const auto& plat : g_StaircasePlatforms) {
            RenderCube(plat.pos, 0.0f, g_LightPos, camPos, sY, cY, sP, cP, plat.scale, plat.color);
        }

        RenderLight(g_LightPos, camPos, sY, cY, sP, cP);

        // Draw HUD Overlay
        char fpsString[64];
        snprintf(fpsString, sizeof(fpsString), "FPS: %d %s", currentFPS, g_CapFPS ? "[CAP]" : "[UNCAPPED]");
        DrawTextOverlay(SCREEN_WIDTH - 260, 15, fpsString, 0xFF00FF00, 2);

        StretchDIBits(hdc, 0, 0, SCREEN_WIDTH, SCREEN_HEIGHT,
                      0, 0, SCREEN_WIDTH, SCREEN_HEIGHT,
                      g_PixelBuffer, &g_BitmapInfo, DIB_RGB_COLORS, SRCCOPY);

        // Cap/Uncap execution control
        if (g_CapFPS) {
            Sleep(16);
        } else {
            Sleep(0);
        }
    }

    ReleaseDC(hwnd, hdc);
    VirtualFree(g_PixelBuffer, 0, MEM_RELEASE);
    VirtualFree(g_ZBuffer, 0, MEM_RELEASE);
    VirtualFree(g_ShadowMask, 0, MEM_RELEASE);
    return 0;
}